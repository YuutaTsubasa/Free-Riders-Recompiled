// pipeline_preparation_lanes.h: how many threads prepare the startup
// pipelines, and that every recipe is prepared exactly once among them.
#include "pipeline_preparation_lanes.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <set>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {
std::atomic<int> failures{0};
void check(bool condition, const char* what) {
    if (!condition) {
        std::fprintf(stderr, "FAIL %s\n", what);
        ++failures;
    }
}
}  // namespace

int main() {
    using sfr::pipeline_preparation_lanes;
    using sfr::run_in_lanes;

    // Defaults: half the hardware threads, one to eight; D3D11 keeps one.
    check(pipeline_preparation_lanes(0, 32, nullptr) == 8, "32 threads: 8 lanes");
    check(pipeline_preparation_lanes(1, 8, nullptr) == 4, "8 threads (a phone): 4 lanes");
    check(pipeline_preparation_lanes(0, 1, nullptr) == 1, "one thread: one lane");
    check(pipeline_preparation_lanes(1, 0, nullptr) == 1, "unknown thread count: one lane");
    check(pipeline_preparation_lanes(2, 32, nullptr) == 1, "D3D11: one lane");
    // The developer override, within 1..16; anything else is the default.
    check(pipeline_preparation_lanes(0, 32, "1") == 1, "override 1");
    check(pipeline_preparation_lanes(2, 32, "3") == 3, "override applies to D3D11 too");
    check(pipeline_preparation_lanes(0, 32, "16") == 16, "override 16");
    check(pipeline_preparation_lanes(0, 32, "17") == 8, "override above 16 ignored");
    check(pipeline_preparation_lanes(0, 32, "0") == 8, "override 0 ignored");
    check(pipeline_preparation_lanes(0, 32, "4x") == 8, "override with junk ignored");
    check(pipeline_preparation_lanes(0, 32, "") == 8, "empty override ignored");

    // Every index once, on several threads, the caller's thread among them.
    for (const unsigned lanes : {1u, 3u, 8u}) {
        std::atomic<bool> cancel{false};
        std::vector<std::atomic<int>> seen(500);
        std::mutex threads_mutex;
        std::set<std::thread::id> threads;
        std::set<unsigned> lane_numbers;
        run_in_lanes(lanes, seen.size(), cancel, [&](unsigned lane, size_t index) {
            seen[index].fetch_add(1);
            std::lock_guard lock(threads_mutex);
            threads.insert(std::this_thread::get_id());
            lane_numbers.insert(lane);
            check(lane < lanes, "lane number below the lane count");
            if (lanes > 1 && index < lanes) std::this_thread::sleep_for(std::chrono::milliseconds(20));
        });
        bool once = true;
        for (const auto& count : seen) once = once && count.load() == 1;
        check(once, "every index exactly once");
        check(lanes == 1 ? threads.size() == 1 : threads.size() > 1, "several lanes use several threads");
        check(lanes == 1 ? *threads.begin() == std::this_thread::get_id() : threads.count(std::this_thread::get_id()) == 1,
              "the caller's thread is a lane");
        check(lane_numbers.count(0) == 1, "lane 0 works");
    }

    // Fewer jobs than lanes, and none at all.
    {
        std::atomic<bool> cancel{false};
        std::atomic<int> runs{0};
        run_in_lanes(8, 2, cancel, [&](unsigned, size_t) { runs.fetch_add(1); });
        check(runs.load() == 2, "two jobs on eight lanes");
        run_in_lanes(8, 0, cancel, [&](unsigned, size_t) { runs.fetch_add(1); });
        check(runs.load() == 2, "no jobs: nothing runs");
    }

    // Cancelled: no index starts after the flag; work under way finishes.
    {
        std::atomic<bool> cancel{false};
        std::atomic<int> runs{0};
        run_in_lanes(4, 1000, cancel, [&](unsigned, size_t index) {
            runs.fetch_add(1);
            if (index == 10) cancel.store(true);
        });
        check(runs.load() < 1000, "cancel stops further indices");
        check(runs.load() >= 11, "indices before the cancel ran");
    }

    // The first exception is rethrown after every lane has stopped.
    {
        std::atomic<bool> cancel{false};
        std::atomic<int> running{0}, runs{0};
        bool thrown = false;
        try {
            run_in_lanes(4, 1000, cancel, [&](unsigned, size_t index) {
                running.fetch_add(1);
                runs.fetch_add(1);
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                running.fetch_sub(1);
                if (index == 20) throw std::runtime_error("driver refused");
            });
        } catch (const std::runtime_error&) {
            thrown = true;
        }
        check(thrown, "a lane's exception reaches the caller");
        check(running.load() == 0, "no lane still running when it does");
        check(cancel.load(), "an exception cancels the other lanes");
        check(runs.load() < 1000, "no further indices after the exception");
    }

    if (failures.load()) return 1;
    std::printf("pipeline_preparation_lanes: ok\n");
    return 0;
}
