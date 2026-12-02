// SPDX-License-Identifier: GPL-3.0-or-later
#include "diagnostics.h"
#include "logic_rate.h"
#include "graphics_backend.h"
#include "guest_threads.h"
#include <Windows.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <stdexcept>
#include <string>
#ifdef CORE_IMPORT_METRICS
#include "guest_thread.h"
#include "guest_audio.h"
#include "race_observer.h"
#include <TlHelp32.h>
#include <DbgHelp.h>
#pragma comment(lib, "dbghelp.lib")
#endif

namespace core {
#ifdef CORE_IMPORT_METRICS
extern std::atomic<uint64_t> analysis_title;
void report_imports();
uint64_t time_base();
static void report_boundary(const char* boundary, uint64_t frame, int64_t qpc, const GraphicsBackend& backend) {
    core::diagnostic_log("%s_COUNTERS boundary=%s frame=%llu qpc=%lld wall_s=%.9f draws=%llu shaders=%llu textures=%llu\n",
        race_measurement_mode() ? "RACE" : "STATE10",boundary,frame,qpc,double(time_base())/49875000,backend.draws.load(),backend.shaders.load(),backend.textures.load());
    report_guest_threads(); report_imports(); report_audio();
    report_worker_timeouts(boundary);
    const auto ticks=[](FILETIME time) { return (uint64_t(time.dwHighDateTime)<<32)|time.dwLowDateTime; };
    FILETIME created{},exited{},kernel{},user{};
    if (!GetProcessTimes(GetCurrentProcess(),&created,&exited,&kernel,&user))
        throw std::runtime_error("cannot sample process CPU time");
    core::diagnostic_log("PROCESS_CPU kernel_100ns=%llu user_100ns=%llu\n",ticks(kernel),ticks(user));
    const auto snapshot=CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD,0);
    if (snapshot==INVALID_HANDLE_VALUE) throw std::runtime_error("cannot snapshot host threads");
    THREADENTRY32 entry{}; entry.dwSize=sizeof(entry);
    for (BOOL found=Thread32First(snapshot,&entry);found;found=Thread32Next(snapshot,&entry)) {
        if (entry.th32OwnerProcessID!=GetCurrentProcessId()) continue;
        const auto handle=OpenThread(THREAD_QUERY_LIMITED_INFORMATION,FALSE,entry.th32ThreadID);
        if (!handle) continue; // A native worker may exit between snapshot and open; guest handles are retained above.
        if (GetThreadTimes(handle,&created,&exited,&kernel,&user))
            core::diagnostic_log("HOST_THREAD_CPU tid=%lu kernel_100ns=%llu user_100ns=%llu\n",
                entry.th32ThreadID,ticks(kernel),ticks(user));
        CloseHandle(handle);
    }
    CloseHandle(snapshot);
    core::diagnostic_log("%s_COUNTERS boundary=%s-done\n",race_measurement_mode() ? "RACE" : "STATE10",boundary);
}
// Stall watchdog (metrics builds): after the first present, CORE_STALL_SECONDS
// (default 10, 0 disables) without a present writes one minidump with every
// thread's stack and two per-thread CPU snapshots one second apart, so a hung
// run (i5, unpaced title loop, 2026-10-29) leaves evidence of who waits on what.
static std::atomic<int64_t> last_present_ms{0};
static int64_t steady_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
static void log_thread_cpu(const char* tag) {
    const auto ticks=[](FILETIME time) { return (uint64_t(time.dwHighDateTime)<<32)|time.dwLowDateTime; };
    const auto snapshot=CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD,0);
    if (snapshot==INVALID_HANDLE_VALUE) return;
    THREADENTRY32 entry{}; entry.dwSize=sizeof(entry);
    for (BOOL found=Thread32First(snapshot,&entry);found;found=Thread32Next(snapshot,&entry)) {
        if (entry.th32OwnerProcessID!=GetCurrentProcessId()) continue;
        const auto handle=OpenThread(THREAD_QUERY_LIMITED_INFORMATION,FALSE,entry.th32ThreadID);
        if (!handle) continue;
        FILETIME created{},exited{},kernel{},user{};
        if (GetThreadTimes(handle,&created,&exited,&kernel,&user))
            core::diagnostic_log("STALL_THREAD_CPU %s tid=%lu kernel_100ns=%llu user_100ns=%llu\n",
                tag,entry.th32ThreadID,ticks(kernel),ticks(user));
        CloseHandle(handle);
    }
    CloseHandle(snapshot);
}
static void write_stall_dump(int64_t stalled_ms) {
    std::string dir=".";
    if (const char* value=std::getenv("CORE_DUMP_DIR"); value && *value) dir=value;
    const std::string path=dir+"\\core-stall-"+std::to_string(GetCurrentProcessId())+".dmp";
    core::diagnostic_log("STALL detected no_present_ms=%lld\n",stalled_ms);
    report_worker_trace("present-stall");
    log_thread_cpu("t0");
    Sleep(1000);
    log_thread_cpu("t1");
    flush_diagnostics();
    const HANDLE file=CreateFileA(path.c_str(),GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    if (file==INVALID_HANDLE_VALUE) { core::diagnostic_log("STALL_DUMP failed open %s\n",path.c_str()); return; }
    const auto type=MINIDUMP_TYPE(MiniDumpWithThreadInfo|MiniDumpWithFullMemoryInfo|MiniDumpWithIndirectlyReferencedMemory|
                                  MiniDumpWithUnloadedModules|MiniDumpWithHandleData);
    const BOOL ok=MiniDumpWriteDump(GetCurrentProcess(),GetCurrentProcessId(),file,type,nullptr,nullptr,nullptr);
    CloseHandle(file);
    core::diagnostic_log("STALL_DUMP %s path=%s\n",ok ? "written" : "failed",path.c_str());
    flush_diagnostics();
}
static void start_stall_watchdog() {
    unsigned seconds=10;
    if (const char* value=std::getenv("CORE_STALL_SECONDS")) {
        char* end=nullptr; const auto result=std::strtoul(value,&end,10);
        if (!*value || *end || result>3600) throw std::runtime_error("invalid CORE_STALL_SECONDS");
        seconds=unsigned(result);
    }
    if (!seconds) return;
    std::thread([seconds] {
        for (;;) {
            Sleep(1000);
            const int64_t last=last_present_ms.load(std::memory_order_relaxed);
            if (!last) continue;
            const int64_t stalled=steady_ms()-last;
            if (stalled>=int64_t(seconds)*1000) { write_stall_dump(stalled); return; }
        }
    }).detach();
}
#endif
#ifdef CORE_ANALYSIS_30HZ
static constexpr unsigned refresh_hz=30;
#else
static constexpr unsigned refresh_hz=60;
#endif
NullBackend::~NullBackend() { if (timer_) CloseHandle(timer_); }
void NullBackend::create(uint32_t, uint32_t) {
    (void)requested_logic_rate();
    LARGE_INTEGER frequency{};
    QueryPerformanceFrequency(&frequency);
    frequency_ = frequency.QuadPart;
    deadline_ = std::chrono::steady_clock::now();
    // sleep_until rounds to the default 15.6 ms timer resolution: 54.9 FPS on the i5.
    if (!timer_) timer_=CreateWaitableTimerExW(nullptr,nullptr,CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,TIMER_ALL_ACCESS);
    if (!timer_) throw std::runtime_error("cannot create the pacing timer");
    pacing_hz_ = refresh_hz;
    if (const char* value=std::getenv("CORE_PACING_HZ")) {
        char* end=nullptr;
        const unsigned long hz=std::strtoul(value,&end,10);
        if (!*value || *end || hz>1000) throw std::runtime_error("invalid CORE_PACING_HZ");
        pacing_hz_=unsigned(hz);
    }
#ifdef CORE_IMPORT_METRICS
    start_stall_watchdog();
#endif
}
#ifdef CORE_IMPORT_METRICS
// B10: CORE_FRAME_LOG_WHOLE=1 keeps every frame in CORE_FRAME_LOG, also those before and between the measurement windows
// (bench/boot_smooth.py looks at boot, movie and menus). Unset: a new window restarts the log, as the bench scripts expect.
static bool frame_log_whole() {
    static const bool value = [] { const char* text = std::getenv("CORE_FRAME_LOG_WHOLE"); return text && std::string(text) == "1"; }();
    return value;
}
#endif
void NullBackend::present() {
    if (frozen_.load()) return;
#ifdef CORE_IMPORT_METRICS
    bool window_started=false;
    uint64_t first_frame=0;
    int64_t begin_qpc=0;
#endif
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
#ifdef CORE_IMPORT_METRICS
    last_present_ms.store(steady_ms(),std::memory_order_relaxed);
#endif
#ifdef CORE_IMPORT_METRICS
    const auto cpu_time=[] {
        FILETIME created{}, exited{}, kernel{}, user{};
        if (!GetThreadTimes(GetCurrentThread(),&created,&exited,&kernel,&user))
            throw std::runtime_error("cannot sample present thread CPU time");
        return ((uint64_t(kernel.dwHighDateTime)<<32)|kernel.dwLowDateTime)+
               ((uint64_t(user.dwHighDateTime)<<32)|user.dwLowDateTime);
    };
    const auto cpu=cpu_time();
#endif
    {
        std::lock_guard lock(stats_mutex_);
        if (frozen_.load()) return;
#ifdef CORE_IMPORT_METRICS
        const bool title=race_measurement_mode() ? analysis_race.load() : (analysis_title.load(std::memory_order_relaxed)>>32)==10;
        if (!title) window_begin_=0;
        if (title && !window_begin_) {
            if (!frame_log_whole()) {
                frame_ms_.clear(); cpu_ms_.clear(); frame_begin_=0;
                frame_end_qpc_.clear(); frame_draws_.clear();
            }
            window_begin_=now.QuadPart; window_first_frame_=frames.load()+1;
            window_started=true; first_frame=window_first_frame_; begin_qpc=window_begin_;
        }
        if (title) { window_end_=now.QuadPart; window_last_frame_=frames.load()+1; }
#endif
        if (frame_begin_) frame_ms_.push_back(double(now.QuadPart-frame_begin_)*1000/frequency_);
#ifdef CORE_IMPORT_METRICS
        if (present_thread_ && present_thread_!=GetCurrentThreadId())
            throw std::runtime_error("present thread changed during CPU measurement");
        present_thread_=GetCurrentThreadId();
        if (frame_begin_) {
            if (cpu<cpu_begin_) throw std::runtime_error("present CPU time decreased");
            cpu_ms_.push_back(double(cpu-cpu_begin_)/10000);
            frame_end_qpc_.push_back(now.QuadPart);
            frame_draws_.push_back(draws.load(std::memory_order_relaxed)-draws_begin_);
            core::diagnostic_log("PRODUCER_FRAME frame=%llu qpc_ms=%.9f cpu_ms=%.9f\n",frames.load()+1,double(now.QuadPart-frame_begin_)*1000/frequency_,double(cpu-cpu_begin_)/10000);
        }
#endif
        ++frames;
        ++resolves;
    }
#ifdef CORE_IMPORT_METRICS
    if (window_started) report_boundary("begin",first_frame,begin_qpc,*this);
#endif
    flush_periodic_diagnostics();
    unsigned hz=pacing_hz_;
#ifdef CORE_IMPORT_METRICS
    // Unpaced loading faults (guest read at 0x00821B32 near frame 595), so an
    // unpaced measurement keeps 60 Hz until the title loop (state 10).
    if (race_measurement_mode()) {
        // The course has loaded by then: the scenes before the start line are uncapped too.
        if (!analysis_race.load() && !race_load_done.load()) hz=60;
        static unsigned previous=~0u;
        static bool previous_steady=false;
        const bool steady=analysis_race.load();
        if (previous!=hz || previous_steady!=steady) {
            core::diagnostic_log("RACE_PACING hz=%u steady=%u\n",hz,unsigned(steady)); previous=hz; previous_steady=steady;
        }
    } else if (!hz && (analysis_title.load(std::memory_order_relaxed)>>32)!=10) hz=refresh_hz;
#endif
    if(const unsigned rate=logic_rate();rate>1)hz=60*rate;
    if (hz) {
        deadline_ += std::chrono::nanoseconds(1000000000/hz);
        const auto current = std::chrono::steady_clock::now();
        if (race_wait_ms_ >= 0) deadline_ = current + std::chrono::nanoseconds(int64_t(race_wait_ms_*1e6));
        if (deadline_ <= current) deadline_ = current;
        else {
            LARGE_INTEGER due{};
            const auto ns=std::chrono::duration_cast<std::chrono::nanoseconds>(deadline_-current).count();
            due.QuadPart=-std::max<int64_t>(1,(ns+99)/100);
            if (!SetWaitableTimer(timer_,&due,0,nullptr,nullptr,FALSE) || WaitForSingleObject(timer_,INFINITE)!=WAIT_OBJECT_0)
                throw std::runtime_error("null backend pacing wait failed");
        }
    }
    QueryPerformanceCounter(&now);
    std::lock_guard lock(stats_mutex_);
    if (frozen_.load()) return;
    frame_begin_ = now.QuadPart;
#ifdef CORE_IMPORT_METRICS
    cpu_begin_=cpu_time();
    draws_begin_=draws.load(std::memory_order_relaxed);
#endif
}
void NullBackend::freeze_statistics() {
    frozen_.store(true);
    // Wait for an in-progress present to finish publishing its sample, without doing any I/O.
    std::lock_guard lock(stats_mutex_);
}
void NullBackend::report() const {
    std::unique_lock lock(stats_mutex_);
    const auto frame_ms=frame_ms_, cpu_ms=cpu_ms_;
    const auto frame_count=frames.load(), shader_count=shaders.load(), draw_count=draws.load(),
        resolve_count=resolves.load(), texture_count=textures.load();
    const auto present_thread=present_thread_;
#ifdef CORE_IMPORT_METRICS
    const auto window_begin=window_begin_, window_end=window_end_;
    const auto window_first_frame=window_first_frame_, window_last_frame=window_last_frame_;
    const auto frame_end_qpc=frame_end_qpc_;
    const auto frame_draws=frame_draws_;
#endif
    lock.unlock();
#ifdef CORE_IMPORT_METRICS
    if (window_begin && window_end>window_begin) {
        const double elapsed=double(window_end-window_begin)/frequency_;
        const auto count=window_last_frame-window_first_frame;
        if (!frame_log_whole() && frame_ms.size()!=count) throw std::runtime_error("state-10 frame sample count mismatch");
        core::diagnostic_log("%s_WINDOW first_frame=%llu last_frame=%llu qpc_begin=%lld qpc_end=%lld qpc_frequency=%lld elapsed_s=%.9f frames=%llu fps=%.6f\n",
            race_measurement_mode() ? "RACE" : "STATE10",window_first_frame,window_last_frame,window_begin,window_end,frequency_,elapsed,count,count/elapsed);
        report_boundary("end",window_last_frame,window_end,*this);
    }
    if (const char* path=std::getenv("CORE_FRAME_LOG"); path && *path && !frame_ms.empty()) {
        if (FILE* file=std::fopen(path,"w")) {
            std::fprintf(file,"frame,end_qpc,qpc_frequency,frame_ms,cpu_ms,draws");
            frame_log_header(file); std::fputc('\n',file);
            for (size_t i=0;i<frame_ms.size();++i) {
                std::fprintf(file,"%zu,%lld,%lld,%.6f,%.6f,%llu",i,frame_end_qpc.size()>i ? frame_end_qpc[i] : 0,frequency_,
                    frame_ms[i],cpu_ms.size()>i ? cpu_ms[i] : 0.0,frame_draws.size()>i ? frame_draws[i] : 0ull);
                frame_log_row(file,(window_first_frame && !frame_log_whole() ? window_first_frame : 1)+i+1);
                std::fputc('\n',file);
            }
            std::fclose(file);
            core::diagnostic_log("FRAME_LOG path=%s frames=%zu\n",path,frame_ms.size());
            if (frame_log_whole()) core::diagnostic_log("FRAME_LOG_WHOLE first_frame=2\n");
        } else core::diagnostic_log("FRAME_LOG failed path=%s\n",path);
    }
#endif
    const auto summarize=[](const std::vector<double>& values, const char* name) {
        std::string result;
        if (values.empty()) return result;
        auto sorted = values;
        std::sort(sorted.begin(),sorted.end());
        const size_t n=sorted.size();
        const double median=n%2 ? sorted[n/2] : (sorted[n/2-1]+sorted[n/2])/2;
        char text[192]{};
        std::snprintf(text,sizeof(text)," guest_frame_%s_ms_median=%.6f guest_frame_%s_ms_p99=%.6f",name,median,name,sorted[(99*n+99)/100-1]);
        return std::string(text);
    };
    const auto metrics=summarize(frame_ms,"qpc")+summarize(cpu_ms,"cpu");
    core::diagnostic_log("HEADLESS pacing_hz=%u frames=%llu shaders=%llu draws=%llu resolves=%llu textures=%llu frame_samples=%zu cpu_thread=%u%s\n",
        pacing_hz_,frame_count,shader_count,draw_count,resolve_count,texture_count,frame_ms.size(),present_thread,metrics.c_str());
}
}
