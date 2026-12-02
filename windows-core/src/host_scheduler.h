// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

namespace core {
struct SchedulerOptions {
    bool wake_credit, completion, soft_affinity, priorities, timer_resolution, defer_logs;
};
const SchedulerOptions& scheduler_options();
int worker_host_priority(int32_t increment);
void initialize_host_scheduler();
void shutdown_host_scheduler();
uintptr_t host_processor_mask(uint32_t cpu);
}
