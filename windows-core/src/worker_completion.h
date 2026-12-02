// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cstdint>

namespace core {
// Accessed under ThreadRuntime::mutex. Capture before SetEvent; publish after it returns.
struct WorkerCompletion {
    uint64_t dispatched=0, running=0, signaling=0, completed=0;
    void begin_cycle() { running=dispatched; }
    bool needs_cycle() const { return dispatched>running; }
    void begin_signal() { signaling=running; }
    void end_signal() { completed=std::max(completed,signaling); }
    bool finished(uint64_t generation) const { return completed>=generation; }
};
}
