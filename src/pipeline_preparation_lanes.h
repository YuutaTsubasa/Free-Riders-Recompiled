#pragma once
// Startup pipeline preparation on several threads (docs/pipeline-preparation.md).
//
// A first start compiles every recorded pipeline before the first game frame.
// The driver's compiler takes nearly all of that time (on a cold driver cache
// 7.4 s for the 465 D3D12 recipes on an RTX desktop, 0.34 s once the driver
// has cached them) and D3D12 and Vulkan allow pipelines to be created from
// several threads at once, so that wait is shared across "lanes".
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <mutex>
#include <thread>
#include <vector>

namespace sfr {

constexpr unsigned pipeline_preparation_max_lanes = 16;

// The number of threads that create pipelines. backend: 0 D3D12, 1 Vulkan,
// 2 D3D11. setting: SFR_PIPELINE_PREWARM_LANES, a developer override (1 is the
// former single thread); empty or invalid takes the default. D3D11 keeps one
// (its device compiles HLSL inside pipeline creation, which was neither
// reviewed nor measured on several threads). Otherwise half the hardware
// threads, at most 8, so that a phone's small cores and its memory are not
// all given to the driver at once.
inline unsigned pipeline_preparation_lanes(uint32_t backend, unsigned hardware_threads, const char* setting) {
    if (setting && *setting) {
        char* end = nullptr;
        const long chosen = std::strtol(setting, &end, 10);
        if (end && !*end && chosen >= 1 && chosen <= long(pipeline_preparation_max_lanes)) return unsigned(chosen);
    }
    if (backend == 2) return 1;
    return std::clamp(hardware_threads / 2, 1u, 8u);
}

// Calls work(lane, index) once for every index below count, on `lanes`
// threads: the calling thread is lane 0. Indices are taken in order, each by
// the next free lane. Once cancel is set no further index starts; work under
// way finishes. The first exception any lane throws sets cancel and is
// rethrown here after every lane has returned.
template <class Work>
void run_in_lanes(unsigned lanes, size_t count, std::atomic<bool>& cancel, Work&& work) {
    lanes = std::clamp(lanes, 1u, pipeline_preparation_max_lanes);
    if (count < lanes) lanes = unsigned(std::max<size_t>(count, 1));
    std::atomic<size_t> next{0};
    std::mutex failure_mutex;
    std::exception_ptr failure;
    const auto lane_loop = [&](unsigned lane) {
        try {
            for (;;) {
                if (cancel.load(std::memory_order_relaxed)) return;
                const size_t index = next.fetch_add(1, std::memory_order_relaxed);
                if (index >= count) return;
                work(lane, index);
            }
        } catch (...) {
            std::lock_guard lock(failure_mutex);
            if (!failure) failure = std::current_exception();
            cancel.store(true, std::memory_order_relaxed);
        }
    };
    std::vector<std::thread> others;
    others.reserve(lanes - 1);
    try {
        for (unsigned lane = 1; lane < lanes; ++lane) others.emplace_back(lane_loop, lane);
    } catch (...) {
        // A thread that cannot start leaves its share to the lanes that did.
    }
    lane_loop(0);
    for (auto& thread : others) thread.join();
    if (failure) std::rethrow_exception(failure);
}

}  // namespace sfr
