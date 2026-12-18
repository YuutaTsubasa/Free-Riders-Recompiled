// SPDX-License-Identifier: GPL-3.0-or-later
#include "guest_audio.h"
#include "guest_threads.h"
#include "runtime.h"
#include <Windows.h>
#include <chrono>
#define CHECK(x) do { if (!(x)) throw std::runtime_error(#x); } while (0)
void test_guest_audio(GuestMemory& memory) {
    _putenv_s("CORE_AUDIO","0");
    struct Cleanup { ~Cleanup() { core::shutdown_audio(); } } cleanup;
    PPCContext ctx{}; ctx.r1.u64=0x7000; ctx.r13.u64=0x70000000;
    core::store(0x1940,0,8); core::store(0x1930,0x12345678,4);
    ctx.r3.u64=0x1940; ctx.r4.u64=0x1930;
    bool rejected=false;
    try { __imp__XAudioRegisterRenderDriverClient(ctx,memory.base()); } catch (const std::runtime_error&) { rejected=true; }
    CHECK(rejected && core::load(0x1930,4)==0x12345678);
    core::store(0x1940,0x824B11A0,4); core::store(0x1944,0x12345678,4);
    ctx.r3.u64=0x1940; __imp__XAudioRegisterRenderDriverClient(ctx,memory.base());
    CHECK(ctx.r3.u32==0 && core::load(0x1930,4)==0x41550000);
    CHECK(memory.is_committed(0x7fea0000,0x2000) && core::load(0x7fea1804,4)==0);
    const auto thread=uint32_t(core::load(0x6f00,4));
    CHECK(core::guest_native_thread(thread));
    CHECK(core::wait_audio_started(5000));
    const auto baseline=core::audio_counts().requested;
    const auto began=std::chrono::steady_clock::now();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    const auto elapsed=std::chrono::duration<double>(std::chrono::steady_clock::now()-began).count();
    const auto counts=core::audio_counts(); core::report_audio();
    CHECK(counts.requested>=baseline && counts.requested-baseline<=uint64_t(elapsed*48000/256)+33 && !counts.submitted);
    ctx.r3.u64=0x41550000; ctx.r4.u64=0x5000; __imp__XAudioSubmitRenderDriverFrame(ctx,memory.base());
    CHECK(ctx.r3.u32==0 && core::audio_counts().submitted==1);
    ctx.r3.u64=0x41550000; ctx.r4.u64=0xfffff000; rejected=false;
    try { __imp__XAudioSubmitRenderDriverFrame(ctx,memory.base()); } catch (const std::runtime_error&) { rejected=true; }
    CHECK(rejected && core::audio_counts().submitted==1);
    ctx.r3.u64=0x41550000; __imp__XAudioUnregisterRenderDriverClient(ctx,memory.base()); CHECK(ctx.r3.u32==0);
    core::shutdown_audio();
    CHECK(WaitForSingleObject(core::guest_native_thread(thread),0)==WAIT_OBJECT_0);
    core::report_audio();
}
