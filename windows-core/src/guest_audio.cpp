// SPDX-License-Identifier: GPL-3.0-or-later
#include "diagnostics.h"
// Callback ABI and hardware cadence from Free-Riders-Recompiled fcf9b77
// diagnostic_main.cpp and native_audio.h (GPL-3.0).
#include "guest_audio.h"
#include "guest_threads.h"
#include "runtime.h"
#include "audio_output.h"
#include "input_script.h"
#include <Windows.h>
#include <xaudio2.h>
#include <atomic>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <thread>

namespace core {
namespace {
constexpr uint32_t driver=0x41550000, samples=audio_samples, channels=audio_channels, rate=audio_rate;
constexpr auto period=std::chrono::nanoseconds(16'000'000/3);
struct Output final : IXAudio2VoiceCallback {
    AudioRing ring;
    HANDLE ready=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    std::atomic<bool> active{false}, stopping{false};
    std::atomic<HRESULT> failure{S_OK};
    struct Buffer { AudioFrame samples{}; std::atomic<bool> queued{false}; };
    std::array<Buffer,3> buffers;
    std::thread thread;
    explicit Output(float volume) {
        if (!ready) throw std::runtime_error("cannot create audio output event");
        active.store(true);
        try { thread=std::thread([this,volume] { run(volume); }); }
        catch (...) { CloseHandle(ready); throw; }
    }
    ~Output() {
        stopping.store(true); SetEvent(ready);
        if (thread.joinable()) thread.join();
        CloseHandle(ready);
    }
    void submit(const uint8_t* bytes) {
        if (!active.load()) return;
        ring.push(downmix_audio(bytes)); SetEvent(ready);
    }
    void STDMETHODCALLTYPE OnVoiceProcessingPassStart(UINT32) noexcept override {}
    void STDMETHODCALLTYPE OnVoiceProcessingPassEnd() noexcept override {}
    void STDMETHODCALLTYPE OnStreamEnd() noexcept override {}
    void STDMETHODCALLTYPE OnBufferStart(void*) noexcept override {}
    void STDMETHODCALLTYPE OnBufferEnd(void* context) noexcept override {
        static_cast<Buffer*>(context)->queued.store(false); SetEvent(ready);
    }
    void STDMETHODCALLTYPE OnLoopEnd(void*) noexcept override {}
    void STDMETHODCALLTYPE OnVoiceError(void*,HRESULT status) noexcept override { failure.store(status); SetEvent(ready); }
    void run(float volume) {
        const bool com=SUCCEEDED(CoInitializeEx(nullptr,COINIT_MULTITHREADED));
        // shortcut: output opens once; add device-change recovery when hotplug playback is required.
        HMODULE module=LoadLibraryExW(L"xaudio2_9.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        IXAudio2* engine=nullptr;
        IXAudio2MasteringVoice* master=nullptr;
        IXAudio2SourceVoice* voice=nullptr;
        using Create=HRESULT(WINAPI*)(IXAudio2**,UINT32,XAUDIO2_PROCESSOR);
        auto create=module ? reinterpret_cast<Create>(GetProcAddress(module,"XAudio2Create")) : nullptr;
        HRESULT status=create ? create(&engine,0,XAUDIO2_DEFAULT_PROCESSOR) : HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND);
        if (SUCCEEDED(status)) status=engine->CreateMasteringVoice(&master);
        if (SUCCEEDED(status)) status=master->SetVolume(volume);
        // shortcut: stereo on every device; preserve six channels when surround output is required.
        WAVEFORMATEX format{};
        format.wFormatTag=WAVE_FORMAT_IEEE_FLOAT; format.nChannels=2; format.nSamplesPerSec=audio_rate;
        format.wBitsPerSample=32; format.nBlockAlign=8; format.nAvgBytesPerSec=audio_rate*8;
        if (SUCCEEDED(status)) status=engine->CreateSourceVoice(&voice,&format,0,XAUDIO2_DEFAULT_FREQ_RATIO,this);
        if (SUCCEEDED(status)) {
            core::diagnostic_log("AUDIO_OUTPUT backend=xaudio2 channels=2 cushion_ms=32 queue_limit_ms=80 volume=%.2f\n",volume);
            bool playing=false;
            while (!stopping.load() && SUCCEEDED(status)) {
                if (!playing && ring.available()<AudioRing::cushion) {
                    if (WaitForSingleObject(ready,INFINITE)!=WAIT_OBJECT_0) status=HRESULT_FROM_WIN32(GetLastError());
                    continue;
                }
                for (auto& buffer:buffers) {
                    if (buffer.queued.load()) continue;
                    ring.pop(buffer.samples); // Empty queue submits silence, keeping the device clock running.
                    XAUDIO2_BUFFER submission{};
                    submission.AudioBytes=UINT32(sizeof(buffer.samples));
                    submission.pAudioData=reinterpret_cast<const BYTE*>(buffer.samples.data());
                    submission.pContext=&buffer;
                    buffer.queued.store(true);
                    status=voice->SubmitSourceBuffer(&submission);
                    if (FAILED(status)) break;
                }
                if (!playing && SUCCEEDED(status)) { status=voice->Start(); playing=SUCCEEDED(status); }
                if (SUCCEEDED(status)) {
                    if (WaitForSingleObject(ready,INFINITE)!=WAIT_OBJECT_0) status=HRESULT_FROM_WIN32(GetLastError());
                    else status=failure.load();
                }
            }
        }
        active.store(false);
        if (FAILED(status)) core::diagnostic_log("AUDIO_OUTPUT backend=null reason=xaudio2-error hresult=0x%08X\n",unsigned(status));
        if (voice) voice->DestroyVoice();
        if (master) master->DestroyVoice();
        if (engine) engine->Release();
        if (module) FreeLibrary(module);
        if (com) CoUninitialize();
    }
};
std::unique_ptr<Output> output;
bool output_initialized=false;
std::mutex audio_mutex;
HANDLE wake=nullptr;
HANDLE first_request=nullptr;
uint32_t routine=0,context=0,pump_handle=0;
bool stopping=false;
std::atomic<uint64_t> requested{0},submitted{0};
std::chrono::steady_clock::time_point started{};
void checked(uint32_t address, uint32_t bytes) {
    if (!address || !guest_thread->memory->is_committed(address,bytes)) throw std::runtime_error("invalid audio guest buffer");
}
void pump(PPCContext& ctx) {
    using clock=std::chrono::steady_clock;
    const uint32_t stack=ctx.r1.u32,pcr=ctx.r13.u32,wrapped=stack+0xf8;
    struct Timer {
        HANDLE value=CreateWaitableTimerExW(nullptr,nullptr,CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,TIMER_ALL_ACCESS);
        ~Timer() { if (value) CloseHandle(value); }
    } timer;
    if (!timer.value) throw std::runtime_error("cannot create high-resolution null audio timer");
    auto next=clock::now();
    for (;;) {
        bool active;
        {
            std::lock_guard lock(audio_mutex);
            if (stopping) return;
            active=routine!=0;
        }
        if (!active) {
            if (WaitForSingleObject(wake,INFINITE)!=WAIT_OBJECT_0) throw std::runtime_error("null audio activation wait failed");
            next=clock::now(); continue;
        }
        const auto now=clock::now();
        if (next>now) {
            LARGE_INTEGER due{};
            const auto ns=std::chrono::duration_cast<std::chrono::nanoseconds>(next-now).count();
            due.QuadPart=-std::max<int64_t>(1,(ns+99)/100);
            if (!SetWaitableTimer(timer.value,&due,0,nullptr,nullptr,FALSE)) throw std::runtime_error("null audio timer arm failed");
            const HANDLE waits[]{wake,timer.value};
            if (WaitForMultipleObjects(2,waits,FALSE,INFINITE)>=WAIT_OBJECT_0+2)
                throw std::runtime_error("null audio deadline wait failed");
            continue;
        }
        const auto due=now-next;
        const auto frames=due<clock::duration::zero() ? 1 : std::min<int64_t>(due/period+1,32);
        for (int64_t i=0;i<frames;++i,next+=period) {
            uint32_t callback,argument;
            {
                std::lock_guard lock(audio_mutex);
                if (stopping) return;
                callback=routine; argument=context;
                if (!callback) break;
                if (started==clock::time_point{}) started=clock::now();
            }
            store(wrapped,argument,4);
            ctx.r1.u64=stack; ctx.r13.u64=pcr; ctx.r3.u64=wrapped;
            if (requested.fetch_add(1,std::memory_order_relaxed)==0 && !SetEvent(first_request))
                throw std::runtime_error("null audio first-request signal failed");
            call_indirect(ctx,guest_thread->memory->base(),callback);
        }
        const auto finished=clock::now();
        if (next+std::chrono::milliseconds(500)<finished) next=finished;
    }
}
}
void audio_register(PPCContext& ctx) {
    const uint32_t callback=ctx.r3.u32,driver_output=ctx.r4.u32;
    checked(callback,8); checked(driver_output,4);
    const uint32_t target=uint32_t(load(callback,4)),argument=uint32_t(load(callback+4,4));
    if (!valid_function(target)) throw std::runtime_error("invalid audio callback target");
    std::lock_guard lock(audio_mutex);
    if (stopping) throw std::runtime_error("audio service was shut down");
    if (!output_initialized) {
        const auto options=audio_options(input_window.load()!=nullptr || (input_script() && input_script()->live()),
            std::getenv("CORE_AUDIO"),std::getenv("CORE_RACE_MODE"),std::getenv("CORE_AUDIO_VOLUME"));
        if (options.enabled) output=std::make_unique<Output>(options.volume);
        output_initialized=true;
    }
    if (!wake) { wake=CreateEventW(nullptr,FALSE,FALSE,nullptr); if (!wake) throw std::runtime_error("null audio wake event creation failed"); }
    if (!first_request) { first_request=CreateEventW(nullptr,TRUE,FALSE,nullptr); if (!first_request) throw std::runtime_error("null audio ready event creation failed"); }
    // Upstream maps these XMA register words as ordinary zeroed RAM, with no decoder/provider.
    if (!pump_handle) guest_thread->memory->commit(0x7fea0000,0x2000);
    routine=target; context=argument; store(driver_output,driver,4);
    if (!pump_handle) pump_handle=start_guest_system_thread(ctx,pump);
    if (!SetEvent(wake)) throw std::runtime_error("null audio activation failed");
    ctx.r3.u64=0;
    core::diagnostic_log("AUDIO_REGISTER routine=0x%08X context=0x%08X driver=0x%08X rate_hz=%u samples=%u backend=%s xma_decoder=absent\n",
        target,argument,driver,rate,samples,output ? "xaudio2" : "null");
}
void audio_unregister(PPCContext& ctx) {
    if (ctx.r3.u32!=driver) throw std::runtime_error("unknown null audio driver");
    std::lock_guard lock(audio_mutex);
    routine=context=0;
    if (wake && !SetEvent(wake)) throw std::runtime_error("null audio unregister wake failed");
    ctx.r3.u64=0;
}
void audio_submit(PPCContext& ctx) {
    if (ctx.r3.u32!=driver) throw std::runtime_error("unknown null audio driver");
    checked(ctx.r4.u32,samples*channels*4);
    if (output) output->submit(guest_thread->memory->base()+ctx.r4.u32);
    submitted.fetch_add(1,std::memory_order_relaxed); ctx.r3.u64=0;
}
AudioCounts audio_counts() { return {requested.load(std::memory_order_relaxed),submitted.load(std::memory_order_relaxed)}; }
bool wait_audio_started(uint32_t milliseconds) {
    HANDLE ready;
    { std::lock_guard lock(audio_mutex); ready=first_request; }
    if (!ready) return false;
    const auto status=WaitForSingleObject(ready,milliseconds);
    if (status==WAIT_FAILED) throw std::runtime_error("null audio readiness wait failed");
    return status==WAIT_OBJECT_0;
}
void report_audio() {
    std::lock_guard lock(audio_mutex);
    const auto counts=audio_counts();
    const double elapsed=started==std::chrono::steady_clock::time_point{} ? 0 :
        std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count();
    core::diagnostic_log("AUDIO backend=%s rate_hz=%u samples=%u channels=%u requested=%llu submitted=%llu consumed_samples=%llu elapsed_s=%.6f audio_underruns=%llu audio_overruns=%llu audio_frames_submitted=%llu\n",
        output && output->active.load() ? "xaudio2" : "null",rate,samples,channels,counts.requested,counts.submitted,counts.submitted*samples,elapsed,
        output ? output->ring.underruns() : 0,output ? output->ring.overruns() : 0,counts.submitted);
}
void shutdown_audio() {
    uint32_t handle;
    { std::lock_guard lock(audio_mutex); stopping=true; routine=0; handle=pump_handle;
      if (wake && !SetEvent(wake)) throw std::runtime_error("null audio shutdown wake failed"); }
    if (handle) {
        const auto native=retain_native_thread(handle);
        if (!native || GetThreadId(native.get())==GetCurrentThreadId() || WaitForSingleObject(native.get(),INFINITE)!=WAIT_OBJECT_0)
            throw std::runtime_error("null audio shutdown failed");
    }
    // Keep the counters available for the final report after joining the output.
    if (output && output->thread.joinable()) {
        output->stopping.store(true); SetEvent(output->ready); output->thread.join();
    }
}
}
