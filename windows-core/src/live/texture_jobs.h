// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "smooth_load.h"
#include "tex1.h"
#include <condition_variable>
#include <deque>
#include <functional>
#include <future>
#include <mutex>
#include <thread>
#include <vector>

namespace core::live {
// The render thread owns submission/draining; workers only touch owned snapshots and reserved upload bytes.
class TextureDecodeJobs {
    using Task=std::packaged_task<double()>;
    const uint32_t flags_;
    std::vector<Task> staged_;
    std::vector<std::future<double>> results_;
    std::deque<Task> queued_;
    std::vector<std::thread> workers_;
    std::mutex mutex_;
    std::condition_variable work_;
    bool stopping_{};
    Tex1Work counts_;
    // B10: frames are being animated whenever these run, so they follow the same rule as the compile lanes.
    const AnimPolicy anim_=anim_policy();
    void dispatch();
    void stop();
public:
    static constexpr size_t threshold=4,worker_count=3;
    struct Result {Tex1Work work;double decode_ms{};};
    explicit TextureDecodeJobs(uint32_t flags):flags_(flags){}
    ~TextureDecodeJobs();
    bool enabled() const {return flags_&(tex1_parallel|tex1_early);}
    void enqueue(std::function<void()>);
    Result finish();
};
}
