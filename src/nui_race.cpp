#include "nui_race.h"
#include "guest_memory.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <string_view>

namespace sfr {
float race_axis(int16_t value, int16_t dead_zone) {
    const float v = float(value);
    if (std::fabs(v) <= dead_zone) return 0.0f;
    const float span = 32767.0f - dead_zone;
    return std::clamp((v - std::copysign(float(dead_zone), v)) / span, -1.0f, 1.0f);
}

uint32_t race_reach_bits(const RaceBody& b) {
    if (b.right_x < -0.3f) return 0xA0000000u;
    if (b.right_x > 0.3f) return 0xC0000000u;
    return 0;
}

RaceSwimStyle race_swim_style(const char* text) {
    return text && std::string_view(text) == "original" ? RaceSwimStyle::original : RaceSwimStyle::no_kinect_patch;
}

bool RaceSwim::update(bool held, float held_seconds, float frames) {
    if (!held) {
        meter_ = 1.0f;
        return false;
    }
    // Every original frame (a short step that has not finished one yet
    // strokes on the step that does).
    if (style_ == RaceSwimStyle::original) return frames > 0;
    if (meter_ <= 0.5f) meter_ += held_seconds * 0.01f * frames;
    if (meter_ <= 0.5f) return false;
    meter_ = 0.0f;
    return true;
}

uint8_t race_bike_trick_hand(float turn) {
    // 822BFC58's own start threshold: 50 times pi (82B3BCE4) / 180 (82196B5C).
    constexpr float start = 50.0f * 3.14159265f / 180.0f;
    if (turn > start) return 1;
    if (turn < -start) return 2;
    return 0;
}

void RaceInput::update(const GamepadState& pad, float seconds) {
    namespace button = gamepad_button;
    const uint16_t held = pad.buttons, pressed = held & ~previous_, released = previous_ & ~held;
    previous_ = held;
    RaceBody& b = body_;
    b.left_x = race_axis(pad.thumb_lx, 7849);
    b.left_y = race_axis(pad.thumb_ly, 7849);
    b.stick_x = b.left_x;
    b.stick_y = b.left_y;
    // A spin: the stick swept 270 degrees or more one way without stopping.
    // Steering from one side to the other through the top sweeps at most
    // 180. The spin ends once the stick has been still (or centred) for a
    // fifth of a second.
    constexpr float spin_degrees = 270.0f, still_end = 0.2f, still_rate = 60.0f;  // degrees a second
    const bool deflected = b.left_x * b.left_x + b.left_y * b.left_y >= 0.25f;
    float delta = 0;
    if (deflected) {
        const float angle = std::atan2(b.left_y, b.left_x) * 57.29578f;
        if (had_angle_) {
            delta = angle - last_angle_;
            if (delta > 180.0f) delta -= 360.0f;
            else if (delta < -180.0f) delta += 360.0f;
        }
        last_angle_ = angle;
    }
    had_angle_ = deflected;
    if (seconds > 0 && std::fabs(delta) >= still_rate * seconds) {
        still_seconds_ = 0;
        sweep_ = (sweep_ != 0 && (sweep_ > 0) != (delta > 0)) ? delta : sweep_ + delta;
        if (std::fabs(sweep_) >= spin_degrees) b.spinning = true;
    } else {
        still_seconds_ += seconds;
        if (still_seconds_ >= still_end) { b.spinning = false; sweep_ = 0; }
    }
    b.right_x = race_axis(pad.thumb_rx, 8689);
    b.right_y = race_axis(pad.thumb_ry, 8689);
    // 0 - x rather than -x: negating a neutral stick gives negative zero,
    // whose sign bit reads as a lean to one side.
    b.lean = 0.0f - b.left_x;
    // The title accepts a ratio-minus-one lean up to 3.5. A default of 1
    // reached only part of that steering range even with the stick fully held.
    // Keep the other axes normalized for tricks and gesture detectors.
    static const float lean_scale = [] {
        const char* text = std::getenv("SFR_RACE_LEAN_SCALE");
        const float value = text && *text ? std::strtof(text, nullptr) : 3.5f;
        return std::clamp(value, 0.1f, 3.5f);
    }();
    b.lean_right = 1.0f + lean_scale * std::max(b.left_x, 0.0f);
    b.lean_left = 1.0f + lean_scale * std::max(-b.left_x, 0.0f);
    b.x_held_seconds = (held & button::x) ? b.x_held_seconds + seconds : 0.0f;
    b.a_held = (held & button::a) ? 1.0f : 0.0f;
    b.a_released = (released & button::a) ? 1.0f : 0.0f;
    b.x_pressed = (pressed & button::x) ? 1.0f : 0.0f;
    b.x_released = (released & button::x) ? 1.0f : 0.0f;
    b.y_pressed = (pressed & button::y) ? 1.0f : 0.0f;
    b.right_trigger = pad.right_trigger > 30 ? 1.0f : 0.0f;
    b.left_trigger = pad.left_trigger > 30 ? 1 : 0;
    b.lb_pressed = (pressed & button::left_shoulder) ? 1 : 0;
    b.rb_pressed = (pressed & button::right_shoulder) ? 1 : 0;
    b.b_held = (held & button::b) ? 1 : 0;
    b.b_held_seconds = b.b_held ? b.b_held_seconds + seconds : 0.0f;
    // Hands count as tracked while they are used (crouching, braking) or
    // pulled back with the stick down.
    b.hands = (b.left_y <= -0.75f || b.a_held != 0 || b.b_held) ? 2 : 0;
}

void RaceInput::write(GuestMemory& memory, uint32_t record) const {
    const RaceBody& b = body_;
    auto f = [&](uint32_t offset, float value) {
        memory.store<uint32_t>(uint64_t(record) + offset, std::bit_cast<uint32_t>(value));
    };
    auto u = [&](uint32_t offset, uint32_t value) { memory.store<uint32_t>(uint64_t(record) + offset, value); };
    f(0, b.x_held_seconds);
    f(4, b.a_released);
    f(8, b.a_held);
    f(16, b.right_x);
    f(32, b.lean);
    f(36, b.a_released);
    f(40, b.left_y);
    f(48, b.x_pressed);
    f(52, b.x_released);
    f(72, b.y_pressed);
    f(88, b.left_x);
    f(92, b.right_trigger);
    f(96, b.right_y);
    u(256, b.left_trigger);
    u(260, b.lb_pressed);
    u(264, b.rb_pressed);
    u(268, b.b_held);
    u(272, b.b_held);
    f(640, b.lean_right);
    f(644, b.lean_left);
    u(740, b.hands);
    u(756, b.hands);
}
}
