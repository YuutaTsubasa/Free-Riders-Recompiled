// SPDX-License-Identifier: GPL-3.0-or-later
#include "host_scheduler.h"
#include <Windows.h>
#include <mmsystem.h>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <string_view>
#include <bit>
#include <vector>

namespace core {
uintptr_t host_processor_mask(uint32_t cpu) {
    static const auto order=[] {
        DWORD_PTR allowed=0, system=0;
        if (!GetProcessAffinityMask(GetCurrentProcess(),&allowed,&system) || !allowed)
            throw std::runtime_error("cannot query allowed host processors");
        DWORD bytes=0;
        GetLogicalProcessorInformation(nullptr,&bytes);
        if (!bytes || bytes%sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION)) throw std::runtime_error("invalid host processor topology");
        std::vector<SYSTEM_LOGICAL_PROCESSOR_INFORMATION> topology(bytes/sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION));
        if (!GetLogicalProcessorInformation(topology.data(),&bytes)) throw std::runtime_error("cannot query host processor topology");
        std::vector<DWORD_PTR> result;
        DWORD_PTR selected=0;
        for (const auto& core:topology) if (core.Relationship==RelationProcessorCore) {
            const auto mask=core.ProcessorMask&allowed;
            if (mask) { const DWORD_PTR first=DWORD_PTR(1)<<std::countr_zero(mask); result.push_back(first); selected|=first; }
        }
        for (auto rest=allowed&~selected;rest;rest&=rest-1) result.push_back(DWORD_PTR(1)<<std::countr_zero(rest));
        if (result.empty()) throw std::runtime_error("no allowed host processor");
        return result;
    }();
    return order[cpu%order.size()];
}
const SchedulerOptions& scheduler_options() {
    static const auto options=[] {
        const auto enabled=[](const char* name) {
            const char* value=std::getenv(name);
            if (!value) return true;
            if (std::string_view(value)=="0") return false;
            if (std::string_view(value)=="1") return true;
            throw std::runtime_error(std::string("invalid ")+name);
        };
        return SchedulerOptions{enabled("CORE_SCHED_WAKE_CREDIT"),enabled("CORE_SCHED_COMPLETION"),
            enabled("CORE_SCHED_SOFT_AFFINITY"),enabled("CORE_SCHED_PRIORITIES"),
            enabled("CORE_SCHED_TIMER_1MS"),enabled("CORE_SCHED_DEFER_LOGS")};
    }();
    return options;
}
int worker_host_priority(int32_t increment) {
    const int mapped=increment>34 ? 2 : increment>17 ? 1 : increment< -34 ? -2 : increment< -17 ? -1 : 0;
    // Main is +2; cap workers at 0 and disable dynamic boosts so they stay below it.
    return scheduler_options().priorities && mapped>0 ? 0 : mapped;
}
static bool timer_requested=false;
void initialize_host_scheduler() {
    if (scheduler_options().timer_resolution && !timer_requested) {
        if (timeBeginPeriod(1)!=TIMERR_NOERROR) throw std::runtime_error("cannot request 1 ms timer resolution");
        timer_requested=true;
        std::atexit(shutdown_host_scheduler);
    }
}
void shutdown_host_scheduler() {
    if (timer_requested) { timeEndPeriod(1); timer_requested=false; }
}
}
