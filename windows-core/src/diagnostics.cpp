// SPDX-License-Identifier: GPL-3.0-or-later
#include "diagnostics.h"
#include "host_scheduler.h"
#include <windows.h>
#include <chrono>
#include <cstdarg>
#include <cstdlib>
#include <cstdio>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace core {
static std::mutex log_mutex, output_mutex;
static std::vector<std::string> pending;
void diagnostic_log(const char* format, ...) {
    // A low-priority drain keeps stderr live for harnesses and stall watchers, off the game threads.
    [[maybe_unused]] static const bool registered=[] {
        std::atexit(flush_diagnostics);
        std::thread([] {
            SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_BELOW_NORMAL);
            for (;;) { std::this_thread::sleep_for(std::chrono::milliseconds(250)); flush_diagnostics(); }
        }).detach();
        return true;
    }();
    va_list args; va_start(args,format);
    va_list copy; va_copy(copy,args);
    const int size=std::vsnprintf(nullptr,0,format,copy);
    va_end(copy);
    if (size<0) { va_end(args); throw std::runtime_error("diagnostic formatting failed"); }
    std::string line(size_t(size)+1,'\0');
    std::vsnprintf(line.data(),line.size(),format,args); va_end(args);
    line.resize(size_t(size));
    std::lock_guard lock(log_mutex);
    pending.push_back(std::move(line));
}
void flush_diagnostics() {
    std::lock_guard output(output_mutex);
    std::vector<std::string> lines;
    { std::lock_guard lock(log_mutex); lines.swap(pending); }
    // One write per flush: line-by-line writes to the unbuffered stderr file kept the stream lock for 0.2-0.3 ms per
    // line, and any thread that used stderr waited for the whole backlog (hundreds of ms during course loading).
    std::string text;
    size_t size=0;for (const auto& line:lines) size+=line.size();
    text.reserve(size);
    for (const auto& line:lines) text+=line;
    if (!text.empty()) std::fwrite(text.data(),1,text.size(),stderr);
    std::fflush(stderr);
}
void flush_periodic_diagnostics() {
    if (!scheduler_options().defer_logs) flush_diagnostics();
}
}
