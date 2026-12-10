// SPDX-License-Identifier: GPL-3.0-or-later
#include "worker_completion.h"
#include "host_scheduler.h"
#include "diagnostics.h"
#include <cstdio>
#include <io.h>
#include <string>
#include <condition_variable>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <atomic>
#include <chrono>
#define CHECK(x) do { if (!(x)) throw std::runtime_error(#x); } while (0)

int main() {
    core::initialize_host_scheduler();
    core::initialize_host_scheduler();
    core::shutdown_host_scheduler();
    core::shutdown_host_scheduler();
    core::flush_diagnostics();
    FILE* trace=std::tmpfile(); CHECK(trace);
    const int saved=_dup(_fileno(stderr)); CHECK(saved>=0);
    CHECK(_dup2(_fileno(trace),_fileno(stderr))==0);
    core::diagnostic_log("RACE_SAMPLE run=%u game_ms=%.9f\n",7u,16.0);
    CHECK(std::ftell(trace)==0);
    core::flush_diagnostics();
    CHECK(_dup2(saved,_fileno(stderr))==0); _close(saved);
    std::rewind(trace); char text[128]{};
    const auto size=std::fread(text,1,sizeof(text),trace); std::fclose(trace);
    CHECK(std::string(text,size)=="RACE_SAMPLE run=7 game_ms=16.000000000\n");
    core::WorkerCompletion worker;
    // An idle startup cycle cannot finish a dispatch that arrived after its empty-queue check.
    worker.begin_cycle();
    worker.dispatched=1;
    CHECK(worker.needs_cycle());
    worker.begin_signal(); worker.end_signal();
    CHECK(!worker.finished(1));
    worker.begin_cycle(); CHECK(!worker.needs_cycle());
    worker.begin_signal();
    // Dispatch 2 lands between the old done hook and NtSetEvent returning.
    worker.dispatched=2;
    worker.end_signal();
    CHECK(worker.finished(1) && !worker.finished(2));
    std::mutex mutex;
    std::condition_variable completed;
    std::atomic<bool> waiting=false, released=false;
    std::thread waiter([&] {
        std::unique_lock lock(mutex);
        waiting=true;
        CHECK(completed.wait_for(lock,std::chrono::seconds(2),[&] { return worker.finished(2); }));
        released=true;
    });
    while (!waiting) std::this_thread::yield();
    {
        std::lock_guard lock(mutex);
        CHECK(!released);
        worker.begin_cycle();
        worker.begin_signal(); worker.end_signal();
    }
    completed.notify_all(); waiter.join();
    CHECK(released && worker.finished(2));
    {
        std::unique_lock lock(mutex);
        worker.dispatched=3;
        CHECK(!completed.wait_for(lock,std::chrono::milliseconds(1),[&] { return worker.finished(3); }));
    }
    const struct { int increment, legacy, capped; } priorities[]={
        {-35,-2,-2},{-34,-1,-1},{-18,-1,-1},{-17,0,0},{0,0,0},
        {17,0,0},{18,1,0},{34,1,0},{35,2,0}
    };
    for (const auto& p:priorities) {
        CHECK(core::worker_host_priority(p.increment)==(core::scheduler_options().priorities ? p.capped : p.legacy));
    }
}
