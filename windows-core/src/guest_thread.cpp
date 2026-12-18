// SPDX-License-Identifier: GPL-3.0-or-later
#include "diagnostics.h"
#include "guest_thread.h"
#include <Windows.h>
#include <cstdio>
#include <stdexcept>

namespace core {
struct ThreadCpu {
    HANDLE handle=nullptr;
    void* source=nullptr;
    DWORD id=GetCurrentThreadId();
    FILETIME created{},exited{},kernel{},user{};
    ~ThreadCpu() { if (handle) CloseHandle(handle); }
};
static std::mutex cpu_mutex;
static std::vector<std::unique_ptr<ThreadCpu>> cpu_threads;
void retain_guest_thread_handle(void* native) {
    auto sample=std::make_unique<ThreadCpu>();
    sample->source=native;
    sample->id=GetThreadId(native);
    if (!sample->id || !DuplicateHandle(GetCurrentProcess(),native,GetCurrentProcess(),&sample->handle,
                         THREAD_QUERY_INFORMATION,FALSE,0))
        throw std::runtime_error("cannot retain guest CPU accounting handle");
    std::lock_guard lock(cpu_mutex);
    cpu_threads.push_back(std::move(sample));
}
void retain_guest_thread() { retain_guest_thread_handle(GetCurrentThread()); }
void release_guest_thread_handle(void* native) {
    std::lock_guard lock(cpu_mutex);
    for (const auto& sample:cpu_threads) if (sample->handle && sample->source==native) {
        if (!GetThreadTimes(sample->handle,&sample->created,&sample->exited,&sample->kernel,&sample->user))
            throw std::runtime_error("guest thread CPU accounting failed");
        CloseHandle(sample->handle); sample->handle=nullptr;
        return;
    }
}
size_t report_guest_threads() {
    std::lock_guard lock(cpu_mutex);
    for (const auto& sample:cpu_threads) {
        if (sample->handle && !GetThreadTimes(sample->handle,&sample->created,&sample->exited,&sample->kernel,&sample->user))
            throw std::runtime_error("guest thread CPU accounting failed");
        core::diagnostic_log("THREAD_CPU tid=%lu exited=%u kernel_100ns=%llu user_100ns=%llu\n",sample->id,
            unsigned(sample->exited.dwHighDateTime || sample->exited.dwLowDateTime),
            (uint64_t(sample->kernel.dwHighDateTime)<<32)|sample->kernel.dwLowDateTime,
            (uint64_t(sample->user.dwHighDateTime)<<32)|sample->user.dwLowDateTime);
    }
    return cpu_threads.size();
}
}
