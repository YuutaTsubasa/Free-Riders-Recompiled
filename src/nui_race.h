#pragma once
#include "native_input.h"
#include <cstdint>

namespace sfr {
class GuestMemory;

// Race controls from the pad. In a race the title reads the player's body
// state (a 4788-byte record at KinnectNuiBox+0x78 for P1, filled from the
// skeleton) and runs gesture detectors on it (vtables at 821A22xx, detect =
// vtable[1](detector, source, results)). Standing on a board in front of a
// sensor is replaced by the pad: the body record the detectors see is ours,
// filled below each frame, and the detectors that recognize whole-body
// motions answer from the pad instead (see nui_hooks.cpp).
//
//   left stick     lean (steer), tricks in the air, lever/handle gear
//   A hold/release crouch and charge / jump
//   X press/release kick dash (held X also swims: RaceSwim)
//   B hold         brake and grab
//   Y              switch stance (regular/goofy)
//   LB / RB        power skill (left / right)
//   RT             item and special-gear actions
//   right stick up arms up
struct RaceBody {
    float x_held_seconds = 0;   // +0
    float a_released = 0;       // +4 and +36 (1 on the frame A is released)
    float a_held = 0;           // +8
    float right_x = 0;          // +16
    float lean = 0;             // +32 (-left x)
    float left_y = 0;           // +40
    float x_pressed = 0;        // +48
    float x_released = 0;       // +52
    float y_pressed = 0;        // +72
    float left_x = 0;           // +88
    float right_trigger = 0;    // +92
    float right_y = 0;          // +96
    uint32_t left_trigger = 0;  // +256
    uint32_t lb_pressed = 0;    // +260
    uint32_t rb_pressed = 0;    // +264
    uint32_t b_held = 0;        // +268 and +272
    float b_held_seconds = 0;   // how long B (grab) has been held
    // +640 / +644: a pair the title compares for the lean (822C6200 and
    // others): 640 > 644 leans right by 640/644 - 1, 644 > 640 left by
    // 644/640 - 1, at most 3.5. Equal is upright; a zero +640 reads as a
    // full lean, which is why an untouched stick used to lean right.
    float lean_right = 1.0f;    // +640
    float lean_left = 1.0f;     // +644
    uint32_t hands = 0;         // +740 / +756 tracking state of both hands (2 = tracked)
    // The left stick as the player holds it, for the trick turn (822C9938),
    // and whether it is going round in circles (a spin: 270 degrees one way).
    // A spin still leans and steers as the stick does. v0.5.2 centred the
    // stick during a spin, thinking it carried side jumps (Rocky Ridge) off
    // the course; that was the realtime race clock (v0.5.3), and the centred
    // stick kept a spin in the air from raising a side jump's rating.
    float stick_x = 0, stick_y = 0;
    bool spinning = false;
};

constexpr uint32_t race_body_size = 4788;

// The reach bits the right stick adds to a detector group's final entry:
// 0xA0000000 to the left, 0xC0000000 to the right (past 0.3), whatever the
// stick's up or down; 0 otherwise.
uint32_t race_reach_bits(const RaceBody& body);

// A bike's air trick (Issue #489). While the rider takes off (~0.25 s) the
// title's air update (822BFC58, rider r3, its state at +1568) starts a
// board's or skates' trick from the turn the trick detector (822C9938)
// reported since take-off (+56 of the read entry less the angle it kept at
// +1596), once that is past 50 x pi/180 either way. A bike's trick
// ([[rider+1680]+3212]+364 == 1) ignores the turn: it comes only from a hand
// raised on one side (the arms-up detector 822C8650's +4 bit 0x80 or 0x40,
// kept at +1613 as 1 or 2), which counts as a turn of 110 x pi/180 that way
// and adds to the trick's rank (822BE610). A pad has no one hand to raise,
// so for a pad rider on a bike the left stick's turn since take-off raises
// it: the hand (1 or 2) for that turn, or 0 while it is not past the
// threshold that starts a board's trick.
uint8_t race_bike_trick_hand(float turn);

// Swimming for a pad rider (the swim detector 822CE118), as the No Kinect
// Patch swims: a stroke the moment X goes down, then strokes that come faster
// the longer X stays down. A meter fills by a hundredth of the seconds X has
// been held for every original frame (60 a second) and strokes when it passes
// a half, then starts again from 0; releasing X fills it, so the next press
// strokes at once. Held from the press, the strokes come at 0, 1.28, 1.83,
// 2.25, 2.6, 2.92 s and so on (about the square root of n / 0.6 s for the
// n-th after the first): six in the first three seconds.
//
// The launcher's "Pad swimming" setting (SFR_PAD_SWIMMING) keeps this
// project's earlier swimming instead: "original" strokes on every original
// frame X is held, so holding X swims at full speed from the press.
enum class RaceSwimStyle : uint8_t { no_kinect_patch, original };
// SFR_PAD_SWIMMING's value: "original", or anything else (unset too) for the
// No Kinect Patch's.
RaceSwimStyle race_swim_style(const char* text);
class RaceSwim {
public:
    explicit RaceSwim(RaceSwimStyle style = RaceSwimStyle::no_kinect_patch) : style_(style) {}
    // frames: original frames since the last call. True for a stroke.
    bool update(bool held, float held_seconds, float frames);
private:
    RaceSwimStyle style_;
    float meter_ = 1.0f;
};

// Stick axis in -1..1 with the XInput dead zones (left 7849, right 8689).
float race_axis(int16_t value, int16_t dead_zone);

class RaceInput {
public:
    // Advances one title frame of pad input (seconds since the last frame).
    void update(const GamepadState& pad, float seconds);
    const RaceBody& body() const { return body_; }
    // Writes the fields above into a zeroed body record.
    void write(GuestMemory& memory, uint32_t record) const;
private:
    RaceBody body_;
    uint16_t previous_ = 0;
    // Spin detection: the stick's last angle (valid when deflected), the
    // turn swept in one direction so far, and how long it has been still.
    float last_angle_ = 0, sweep_ = 0, still_seconds_ = 0;
    bool had_angle_ = false;
};
}
