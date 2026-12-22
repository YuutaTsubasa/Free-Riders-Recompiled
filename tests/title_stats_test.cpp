// title_stats.h: what the game window's title says (window_title.cpp on
// Windows, NativePresentation::Impl::update_window_title on other desktops).
#include "title_stats.h"

#include <cstdio>
#include <string>

namespace {
int failures = 0;
void check(bool condition, const char* what) {
    if (!condition) {
        std::fprintf(stderr, "FAIL %s\n", what);
        ++failures;
    }
}
void same(const std::string& got, const std::string& want, const char* what) {
    if (got != want) std::fprintf(stderr, "got  \"%s\"\nwant \"%s\"\n", got.c_str(), want.c_str());
    check(got == want, what);
}
}

int main() {
    using namespace sfr;
    // A pad: the frame rate, its average frame and the longest, the graphics.
    same(title_stats_text(59.8, 41.0, 0, 0, 0, "Vulkan 100%"), "  [FPS 59.8 | 16.7/41.0 ms]  [Vulkan 100%]",
         "pad, no size");
    same(title_stats_text(60, 16.9, 0, 0, 0, "D3D12 150%", 2560, 1080),
         "  [FPS 60.0 | 16.7/16.9 ms]  [D3D12 150% | 2560x1080]", "pad with the window's size");
    // No frames yet: no average to divide by zero for.
    same(title_stats_text(0, 0, 0, 0, 0, "D3D11 100%", 1280, 0), "  [FPS 0.0 | 0.0/0.0 ms]  [D3D11 100%]",
         "nothing presented, no height");
    // A Kinect: its skeletons a second; a webcam: its poses and their time.
    same(title_stats_text(30, 50, 'k', 29.6, 0, "Vulkan 100%"), "  [FPS 30.0 | 33.3/50.0 ms]  [Kinect 30]  [Vulkan 100%]",
         "Kinect");
    same(title_stats_text(60, 20, 'w', 20, 35.4, "Vulkan 100%", 1920, 1080),
         "  [FPS 60.0 | 16.7/20.0 ms]  [Webcam 20 | 35 ms]  [Vulkan 100% | 1920x1080]", "webcam");

    check(title_body_source(nullptr) == 0, "no camera");
    check(title_body_source("") == 0, "empty camera");
    check(title_body_source("kinect") == 'k', "kinect");
    check(title_body_source("motion") == 'w', "webcam");
    check(title_body_source("kinect2") == 0, "only the exact names");

    // Frames presented are counted between takes, and a take starts again.
    take_title_stats();
    for (int i = 0; i < 3; ++i) note_frame_presented();
    note_kinect_frame();
    note_pose_estimate(12.5);
    note_pose_estimate(7.5);
    TitleStats stats = take_title_stats();
    check(stats.frames == 3, "three frames");
    check(stats.kinect_frames == 1, "one skeleton");
    check(stats.pose_estimates == 2 && stats.pose_ms == 20.0, "two poses, 20 ms in all");
    check(stats.worst_frame_ms >= 0, "a frame time");
    stats = take_title_stats();
    check(stats.frames == 0 && stats.kinect_frames == 0 && stats.pose_estimates == 0 && stats.worst_frame_ms == 0,
          "each take starts again");

    if (failures) return 1;
    std::puts("title_stats ok");
    return 0;
}
