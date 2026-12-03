// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Mouse pointer for the menus' Kinect hand cursor. The window publishes where the mouse is, in the menus' 1280x720
// layout (their 2D is the centred 16:9 screen of the frame, ui_layout.h); the skeleton hook moves the emulated right
// hand so the title's own cursor lands there, and selection stays the game's: rest on a button until it fills.
// Semantics from upstream Issue #217 (docs/touch-cursor.md, the user's project); the cursor fit below is upstream's
// measurement on the main menu (38 points, 10 px mean error), re-derived here.
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace core::live::menu_pointer {
// The title's cursor for a raised right hand (camera space, our skeleton's right shoulder at (0.18, 0.38, 2.5), the
// hand at z 2.25): sideways the direction of the arm from the shoulder, up and down the hand's height alone.
inline constexpr float shoulder_x=0.18f,shoulder_y=0.38f,depth=-0.25f;
inline constexpr float centre_x=638.6f,span_x=865.4f,top_y=692.7f,span_y=1384.3f;
inline std::array<float,2> cursor_for_hand(float x,float y) {
    const float dx=x-shoulder_x,dy=y-shoulder_y;
    return {centre_x+span_x*dx/std::sqrt(dx*dx+dy*dy+depth*depth),top_y-span_y*y};
}
// The inverse: the hand (x, y; z 2.25) whose cursor is at (x, y) of the 1280x720 layout. The title keeps its cursor
// within 0..708 down the screen.
inline std::array<float,2> hand_for_cursor(float x,float y) {
    const float hand_y=(top_y-std::clamp(y,0.0f,706.0f))/span_y;
    const float direction=std::clamp((x-centre_x)/span_x,-0.95f,0.95f);
    const float dy=hand_y-shoulder_y,across=std::sqrt(dy*dy+depth*depth);
    return {shoulder_x+direction*across/std::sqrt(1-direction*direction),hand_y};
}
// The last mouse position (layout pixels) and a serial that changes with each new position; 0 = never moved.
struct State { uint32_t serial=0; float x=0,y=0; };
inline std::atomic<uint64_t> packed{0}; // serial (16 bits), x and y in 1/16 px (24 bits each)
inline void publish(float x,float y) {
    const auto fixed=[](float v,float most){return uint64_t(std::lround(std::clamp(v,0.0f,most)*16))&0xFFFFFF;};
    const uint64_t old=packed.load(std::memory_order_relaxed),position=(fixed(x,1280)<<24)|fixed(y,720);
    if(old && (old&0xFFFFFFFFFFFFull)==position)return; // resting: nothing new
    const uint64_t serial=((old>>48)%0xFFFF)+1;
    packed.store((serial<<48)|position,std::memory_order_relaxed);
}
inline State read() {
    const uint64_t v=packed.load(std::memory_order_relaxed);
    return {uint32_t(v>>48),float((v>>24)&0xFFFFFF)/16,float(v&0xFFFFFF)/16};
}
// The left mouse button is down (a press in the window, not in Photo Mode). Outside the menus the mouse does not move the
// hand: a scene's or the title's SKIP takes a press, the left button as START (the user, 2026-11-13).
inline std::atomic<bool> held{false};
// A window pixel to the layout: the centred 16:9 area of the shown frame (x0, y0, width, height in window pixels).
inline std::array<float,2> layout_point(float px,float py,float x0,float y0,float width,float height) {
    return {(px-x0)/width*1280,(py-y0)/height*720};
}
}
