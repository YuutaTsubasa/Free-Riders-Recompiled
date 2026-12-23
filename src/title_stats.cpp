#include "title_stats.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>

namespace sfr {
namespace {
using clock = std::chrono::steady_clock;
std::atomic<int64_t> last_frame{0};        // clock ticks of the last present
std::atomic<int64_t> worst_frame_us{0};
std::atomic<uint32_t> frames{0}, kinect_frames{0}, pose_estimates{0};
std::atomic<int64_t> pose_us{0};
std::atomic<void*> window{nullptr};
}

void set_game_window(void* made) { window.store(made, std::memory_order_relaxed); }
void* game_window() { return window.load(std::memory_order_relaxed); }

void note_frame_presented() {
    frames.fetch_add(1, std::memory_order_relaxed);
    const int64_t now = clock::now().time_since_epoch().count();
    const int64_t before = last_frame.exchange(now, std::memory_order_relaxed);
    if (!before) return;
    const int64_t us = std::chrono::duration_cast<std::chrono::microseconds>(clock::duration(now - before)).count();
    int64_t worst = worst_frame_us.load(std::memory_order_relaxed);
    while (us > worst && !worst_frame_us.compare_exchange_weak(worst, us, std::memory_order_relaxed)) {}
}

void note_kinect_frame() { kinect_frames.fetch_add(1, std::memory_order_relaxed); }

void note_pose_estimate(double milliseconds) {
    pose_us.fetch_add(int64_t(milliseconds * 1000), std::memory_order_relaxed);
    pose_estimates.fetch_add(1, std::memory_order_relaxed);
}

TitleStats take_title_stats() {
    TitleStats stats;
    stats.frames = frames.exchange(0, std::memory_order_relaxed);
    stats.worst_frame_ms = worst_frame_us.exchange(0, std::memory_order_relaxed) / 1000.0;
    stats.kinect_frames = kinect_frames.exchange(0, std::memory_order_relaxed);
    stats.pose_estimates = pose_estimates.exchange(0, std::memory_order_relaxed);
    stats.pose_ms = pose_us.exchange(0, std::memory_order_relaxed) / 1000.0;
    return stats;
}

char title_body_source(const char* camera) {
    if (camera && std::strcmp(camera, "kinect") == 0) return 'k';
    if (camera && std::strcmp(camera, "motion") == 0) return 'w';
    return 0;
}

std::string title_stats_text(double fps, double worst_ms, char body, double body_rate, double pose_ms,
                             const std::string& graphics, uint32_t width, uint32_t height) {
    char part[96];
    std::snprintf(part, sizeof part, "  [FPS %.1f | %.1f/%.1f ms]", fps, fps > 0 ? 1000.0 / fps : 0.0, worst_ms);
    std::string title = part;
    if (body == 'k') {
        std::snprintf(part, sizeof part, "  [Kinect %.0f]", body_rate);
        title += part;
    } else if (body == 'w') {
        std::snprintf(part, sizeof part, "  [Webcam %.0f | %.0f ms]", body_rate, pose_ms);
        title += part;
    }
    title += "  [" + graphics;
    if (width && height) {
        std::snprintf(part, sizeof part, " | %ux%u", unsigned(width), unsigned(height));
        title += part;
    }
    return title + "]";
}
}
