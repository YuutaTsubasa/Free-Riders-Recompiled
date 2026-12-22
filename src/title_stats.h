#pragma once
#include <cstdint>
#include <string>

namespace sfr {
// What the game window's title reports (window_title.cpp), counted
// where it happens and taken every half second: how long the frames took,
// and how often a body arrived.

// A frame presented (guest_graphics_hooks.cpp): its time since the last one.
void note_frame_presented();
// A new Kinect skeleton frame the game read (nui_hooks.cpp).
void note_kinect_frame();
// A webcam picture the pose model read, and how long it took (camera_player.cpp).
void note_pose_estimate(double milliseconds);

// The game's own window (native_presentation.cpp), for its title: the
// window handle on Windows, null until it is made.
void set_game_window(void* window);
void* game_window();

struct TitleStats {
    uint32_t frames = 0;         // frames presented since the last take
    double worst_frame_ms = 0;  // the longest frame since the last take
    uint32_t kinect_frames = 0;
    uint32_t pose_estimates = 0;
    double pose_ms = 0;          // their total time
};
// What was counted since the last take, and starts counting again.
TitleStats take_title_stats();

// Which body drives the game, from the launcher's SFR_CAMERA: 'k' a Kinect,
// 'w' a webcam, 0 none (a pad).
char title_body_source(const char* camera);
// What the title adds after the window's own name, e.g.
// "  [FPS 59.8 | 16.7/41.0 ms]  [Kinect 30]  [Vulkan 100% | 1920x1080]": the
// frame rate, the average and the longest frame (where a stutter shows), how
// often the body arrives (and the webcam's pose time), the graphics, and the
// window's size in pixels (left out while it is 0).
std::string title_stats_text(double fps, double worst_ms, char body, double body_rate, double pose_ms,
                             const std::string& graphics, uint32_t width = 0, uint32_t height = 0);
}
