#pragma once
// The menu cursor's response to a mouse or touch and to a body (camera or
// Kinect): knuckleslee's mouse and Kinect cursor smoothing (PR #467,
// CORE_MOUSE_SMOOTHING, CORE_KINECT_SMOOTHING and CORE_KINECT_FILTER), as
// pure functions the cursor update hook (nui_hooks.cpp, 82455EB8) uses.
// His filter at 100 is the title's own cursor and at 0 the joints' point that
// his smoothing then eases; both trade lag for steadiness, so here one
// setting a source does it: unset is the title's own, a number the joints'
// point (the title's own, before its easing) eased by that much.
//
// Left alone, the title eases its cursor toward the point the hand gives by
// 0.065 a frame (82196FCC, docs/kinect-sensor.md); a pointed mouse moves the
// emulated hand (Issue #217), so that easing is the mouse's lag too. These
// let the cursor be put where the pointer or the joints say instead.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <optional>
#include <string_view>

namespace sfr::menu_cursor {

// SFR_MOUSE_CURSOR_SMOOTHING and SFR_BODY_CURSOR_SMOOTHING: unset, empty or
// "game" leaves the title's own easing (as before); 0..100 puts the cursor at
// the pointer (or the joints' point) and eases its drawn point after it by
// that much (0 none; 100 moves 3% of the way an input update). The mouse's
// buttons answer the pointer at once; a body's, the drawn point.
inline std::optional<float> parse_smoothing(const char* text) {
    if (!text || !*text || std::string_view(text) == "game") return std::nullopt;
    char* end = nullptr;
    const double value = std::strtod(text, &end);
    if (end == text || !std::isfinite(value)) return std::nullopt;
    return float(std::clamp(value, 0.0, 100.0));
}

// The share of the remaining way the drawn cursor moves in one input update.
inline float smoothing_step(float smoothing) { return std::pow(0.03f, std::clamp(smoothing, 0.0f, 100.0f) / 100.0f); }

}
