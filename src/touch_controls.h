#pragma once
#include "native_input.h"
#include "touch_layout.h"
#include "touch_options.h"
#include <array>
#include <cstdint>
#include <optional>
#include <span>

namespace sfr {
// On-screen controls for touch screens (Android, iOS): a floating stick on the
// left, A/B/X/Y, RT, a small right stick and the shoulder buttons around
// the game's HUD, drawn over the game by the presentation blit. Coordinates
// are relative to the game image (0..1 across it, y down); radii are
// fractions of its height.
//
// The layout is drawn for a 16:9 image. An image of another shape (Aspect
// Ratio Auto on a 20:9 phone fills the whole display, Issue #443) keeps every
// control round and its size: each control keeps its distance, in image
// heights, from the nearer side edge (touch_anchor_x), so the two thumbs'
// groups stay at the sides and the extra width is in the middle. Before,
// the 16:9 layout was stretched across the image: ovals about a fifth wider
// on a 19.5:9 phone, and touches read the same stretched shapes.
//
//   stick   anywhere in the left 40% in a race, on its own circle elsewhere:
//           the base appears under the finger and the knob follows it. In a
//           race it is the left stick (leaning); in the menus the D-pad once
//           past half-way, one step per push (the left stick would move the
//           emulated Kinect hand there)
//   A       bottom of the diamond  (green)     hold to crouch, release to jump
//   B       right of the diamond   (red)       back; brake / grab
//   X       left of the diamond    (blue)      kick dash
//   Y       top of the diamond     (yellow)    stance
//   RT      left of X              (grey)      use / shake an item
//   START   top centre             (white)     start; pause in a race
//   LB, RB  left / right edge, between the HUD's corners (orange, with an
//           arrow): the power skill, a punch to that side (Issue #177)
//   RS      up and left of the diamond (cyan): the right stick, a fixed base
//           whose knob follows the finger that started on it. In a race it
//           stretches the hands: sideways reaches for Rings beside the board
//           (further the further it is pushed), up raises both arms; held with
//           RT it wipes steam. In the menus it moves the hand cursor
//   LT      bottom, right of the stick (grey)  hold hands (Tag Race)
//
// In a race, tilting the device like a steering wheel also steers (left
// stick X), and with "Tilt to kick" a quick tip of its top edge away from
// the player is a kick dash (X; TiltKick below), stick held or not. Tilt
// steers whenever the stick is not held, so a player who only tilts can hide
// the stick (TouchOptions).
//
// Each control can be hidden, and each can lose its name (Issue #443,
// touch_options.h; set_options below). A hidden control is neither drawn nor
// read: a touch where it was is a touch on empty screen. In a race that is
// the floating stick on the left 40% (LB's and LT's places too, unless LS is
// hidden as well) and nothing elsewhere; the hand cursor in the menus, START
// on the title.
//
// Outside races the screen itself is the Kinect hand cursor (Issue #217): a
// finger that lands away from the controls is the pointer, and the hand
// cursor goes to it and follows it (the stick then starts only on its own
// circle). Selection stays the game's own: the cursor rests where the finger
// left it and the item under it fills and is chosen, as with a hand. On the
// title screen a touch away from the controls is START.
//
// The player may move and resize each control in the launcher's layout
// editor (Issue #443, touch_layout.h; set_layout below). Everything follows
// the placed circles: what is drawn, where a touch presses a button, the
// sticks' travel (their radius) and, in a race, the floating stick's side:
// the left 40% of the image while LS is on the left half (further in if LS
// was put beyond it), the right 40% once LS is put on the right half. The
// stick's resting circle is where LS was put. Overlapping controls are the
// player's choice; a touch then goes, in this order, to:
//   1. the buttons (A, B, X, Y, RT, START, LB, RB, LT): each whose circle or
//      the slack just outside it the touch is in, as a thumb across two
//      buttons of a pad (as before the editor); but a touch inside two or
//      more circles, at least one of them moved or resized by the player,
//      presses the one whose centre is nearest (in radii) alone;
//   2. the right stick;
//   3. the left stick (its circle in the menus, its side in a race);
//   4. the pointer (the menus) or START (the title).
//
// A movie or a story scene (Issue #274) needs no controls and they hid the
// picture, so none are drawn there: a touch anywhere is START for as long as
// the finger stays down, as START held on a pad. Held half a second it ends a
// movie; held in a story scene it keeps the hand on SKIP until that button's
// gauge fills (Issue #426: a brief touch skips neither). SFR_TOUCH_IN_SCENES=1
// keeps them as in the menus.
enum class TouchScene { menu, race, title, scene };

// The width / height the layout below is drawn for.
inline constexpr float touch_layout_aspect = 16.0f / 9.0f;
// An x of the 16:9 layout in an image aspect times as wide as it is tall:
// the same distance in image heights from the nearer side edge (the centre
// stays the centre).
float touch_anchor_x(float x, float aspect);
// The image's aspect from its size on screen (the blit's viewport), 16:9 when
// unknown.
float touch_image_aspect(float width, float height);

struct TouchPoint {
    int64_t id;
    float x, y;  // game-image coordinates; may lie outside 0..1 (black bars)
};

// What the blit draws: per circle (x, y, radius, state), state 0 hidden,
// 1 shown, 2 pressed; -1 and -2 the same without the control's name (and
// without LB's and RB's arrows; Issue #443). The circles are TouchControls::Button's; knob and
// right_knob are the knobs of the stick and the right stick.
struct TouchOverlay {
    static constexpr size_t circles = 11;
    std::array<std::array<float, 4>, circles> circle{};
    std::array<float, 2> knob{}, right_knob{};
    uint32_t readout = 0;  // the frame-rate readout's word (fps_readout.h), 0 hidden
};

// The blit's push constants are 32 words, the 128 bytes every Vulkan device
// offers: the sampled area (2 floats), then the overlay packed as pairs of
// half floats (src/shaders/blit.hlsl): the two knobs, then two words per
// circle, (x, y) and (radius, state). The last word is the frame-rate
// readout's (fps_readout.h).
constexpr size_t touch_constant_words = 30;
constexpr size_t touch_readout_word = touch_constant_words - 1;
static_assert(2 + TouchOverlay::circles * 2 <= touch_readout_word);
// The word after the circles holds, as a 32-bit float, the left edge of the
// part of the frame the blit samples (a window narrower than a wide frame
// shows its middle: aspect_settings.h visible_width). blit.hlsl reads it as
// g_Circles[5].z; pack_touch_overlay leaves it 0.
constexpr size_t blit_origin_word = 2 + TouchOverlay::circles * 2;
static_assert(blit_origin_word == 24 && blit_origin_word < touch_readout_word);
std::array<uint32_t, touch_constant_words> pack_touch_overlay(const TouchOverlay& overlay);
uint16_t float_to_half(float value);
float half_to_float(uint16_t half);

class TouchControls {
public:
    // Circle order is the blit's (blit.hlsl's colours): buttons a..lt.
    enum Button : size_t { stick = 0, a, b, x, y, trigger, start, lb, rb, lt, right_stick };
    // One frame of touches; tilt is the steering angle in -1..1 (0 when the
    // device is level or there is no sensor), kick a tilt kick dash (X, in a
    // race only; TiltKick); racing selects the stick's role.
    void update(std::span<const TouchPoint> touches, float tilt = 0.0f, bool racing = false) {
        update(touches, tilt, racing ? TouchScene::race : TouchScene::menu);
    }
    void update(std::span<const TouchPoint> touches, float tilt, TouchScene scene, bool kick = false);
    GamepadState state() const { return state_; }
    // The pointer finger in the menus, in game-image coordinates clamped to
    // 0..1; none when no finger is the pointer.
    std::optional<std::array<float, 2>> pointer() const { return pointer_; }
    TouchOverlay overlay() const;
    // The game image's width / height on screen (touch_image_aspect); the
    // layout, the touches and the overlay follow it from the next update.
    void set_aspect(float aspect) { aspect_ = aspect > 0.0f ? aspect : touch_layout_aspect; }
    float aspect() const { return aspect_; }
    // Which controls are hidden and which are drawn without their names
    // (touch_options.h); all shown and named until set.
    void set_options(const TouchOptions& options) { options_ = options; }
    const TouchOptions& options() const { return options_; }
    // Where the player put each control and how big it is (touch_layout.h);
    // the default layout until set.
    void set_layout(const TouchLayout& layout) { layout_ = layout; }
    const TouchLayout& custom_layout() const { return layout_; }
    // Default resting layout (circle centre and radius) of each control in an
    // image of that aspect.
    static std::array<float, 3> layout(Button button, float aspect = touch_layout_aspect);
    // The resting layout in use: the player's places in this aspect.
    std::array<float, 3> place(Button button) const { return touch_layout::resolve(button, layout_.places[button], aspect_); }

private:
    static std::array<float, 3> layout_16x9(Button button);
    // Whether a touch at x is on the floating stick's side in a race.
    bool in_race_stick_area(float x) const;
    float aspect_ = touch_layout_aspect;
    TouchOptions options_{};
    TouchLayout layout_{};
    GamepadState state_{};
    bool stick_active_ = false;
    int64_t stick_finger_ = -1;
    std::array<float, 2> stick_base_{}, stick_knob_{};
    int64_t right_finger_ = -1;
    std::array<float, 2> right_knob_{};
    int64_t pointer_finger_ = -1;  // the menus' hand cursor, or START's on the title
    std::optional<std::array<float, 2>> pointer_;
    std::array<bool, TouchOverlay::circles> pressed_{};
    bool hidden_ = false;  // a scene: nothing drawn
};

// The phone's pitch in degrees from an accelerometer reading (the sensor's
// portrait axes, any unit) in landscape: 0 with the screen upright facing the
// player, +90 lying face up, past 90 with its top edge lower than the bottom.
// side is 1 in landscape (the device's right edge up), -1 flipped. Turning
// it like a wheel (the steering) leaves the pitch alone.
float tilt_pitch_degrees(float x, float y, float z, float side);

// The phone's forward / back lean from its pitch, for "Tilt to kick" (Issue
// #247, TiltKick below; first shipped as "Tilt to lean" on the left stick's
// Y, which a race only uses for tricks, record +40 in nui_race.cpp). Tipping
// the top edge away from the player (the screen turning up to the sky) is
// forward, towards the player back. People hold phones at any angle, so there is no fixed zero: the pitch
// when a race starts (when a reading is first valid in a race) is neutral,
// and it follows the phone slowly: within the dead zone in about a second (a
// grip shifting), beyond it in about half a minute (so a lean held for a
// straight hardly fades, but a new way of holding the phone becomes neutral).
// 5 degrees from neutral does nothing, 25 is a full lean, as with steering.
//
// Air tricks start from the stick turning during the ~0.25 s takeoff after
// A is released (the trick detector reads the stick's angle). Steering alone
// keeps the stick on its X axis, where turning the phone does not change the
// angle; a lean as well would. So while A is held (crouching to jump) and for
// half a second after it is released the lean is 0, and only steering is
// left. A takeoff without A (rolling off a ramp) is not seen; there the lean
// could still turn the stick a little and start a small trick.
class TiltLean {
public:
    static constexpr float dead_zone = 5.0f, full = 25.0f, after_jump = 0.5f;
    // One reading: pitch in degrees (tilt_pitch_degrees), valid when there is
    // a landscape reading, racing in a race, jumping while A is held, seconds
    // since the last call. Returns the lean in -1..1.
    float update(float pitch, bool valid, bool racing, bool jumping, float seconds);
    bool calibrated() const { return calibrated_; }
    float neutral() const { return neutral_; }

private:
    bool calibrated_ = false;
    float neutral_ = 0.0f;
    float quiet_ = 0.0f;  // seconds the lean stays 0 after A
};

// "Tilt to kick" (Issue #247, the reporter's choice): tipping the phone
// forward past trigger of a full lean (TiltLean: about 17 degrees from
// neutral) presses X, the kick dash, for press seconds; the next kick waits
// until the phone is back within rearm (about 10 degrees), so holding it
// tipped kicks once. Tipping back does nothing.
class TiltKick {
public:
    static constexpr float trigger = 0.6f, rearm = 0.25f, press = 0.15f;
    // lean from TiltLean::update, seconds since the last call; true while X
    // is to be held.
    bool update(float lean, float seconds);

private:
    bool armed_ = true;
    float held_ = 0.0f;  // seconds of the press left
};

// Where the Kinect hand cursor should go (Issue #217): the pointer finger,
// or on a desktop the mouse moved over the game. Positions are game-image
// coordinates (0..1); each new position gets a new serial, so a resting
// pointer leaves the hand to the stick.
struct PointerTarget {
    float x = 0.0f, y = 0.0f;
    uint32_t serial = 0;  // 0 until the first one
    bool held = false;    // a finger is on it (the mouse never holds)
};
// landed: a finger that has just touched down (a new target even where the
// last one was).
void publish_pointer(float x, float y, bool landed = false, bool held = false);
// The finger left the screen.
void release_pointer();
PointerTarget pointer_target();
// The window-to-game-image mapping of the last presented frame (the blit's
// viewport in a window of out_width x out_height), for the mouse.
void set_pointer_view(float x, float y, float width, float height, float out_width, float out_height);
// A window position (0..1 across the window's width and height) as
// game-image coordinates; none outside the image.
std::optional<std::array<float, 2>> pointer_from_window(float x, float y);
// Whether the title screen waits for START (the Kinect hooks know); with
// touch_racing, the scene the touches are read for.
void set_touch_title(bool waiting);
// A movie frame was asked for (the movie player's hook, each frame it plays).
void note_touch_movie();
// Whether a story scene is on (the Kinect hooks know: no menu page, dialog
// or ring for a while, not racing; the same test START's skip uses).
void set_touch_story(bool on);
// The scene of the touches: a race first, then a movie, the title, a story
// scene, the menus. touch_scene_for is that choice for given states (movie
// and story as above, show_in_scenes SFR_TOUCH_IN_SCENES=1).
TouchScene touch_scene();
TouchScene touch_scene_for(bool racing, bool movie, bool title, bool story, bool show_in_scenes);
bool touch_in_scenes();

// The latest touch state, published by the thread that reads touches (the
// presentation's event pump) for the input and the blit.
void publish_touch_controls(const GamepadState& state, const TouchOverlay& overlay);
GamepadState touch_gamepad();
TouchOverlay touch_overlay();
// The controls at rest in an image of that aspect (a desktop has no touch
// reader: SFR_TOUCH_CONTROLS=1 shows them so).
TouchOverlay touch_overlay_at_rest(float aspect);
// Whether a race is running (the Kinect hooks know), for the stick's role.
void set_touch_racing(bool racing);
bool touch_racing();
// The Pause Gesture's gauge (pause_gesture.h), as the console showed
// it: 0 hides it, otherwise how far the hold has got (0..1). The blit draws
// it as a ring in the lower left, in the START button's slot.
void publish_pause_gauge(float progress);
float pause_gauge();
// SFR_TOUCH_CONTROLS: 1 on Android and iOS by default, 0 elsewhere.
bool touch_controls_enabled();
// A controller answered for player 1 (native_input). The on-screen buttons
// are drawn and read when none is connected, and also with one whenever the
// screen was touched after the controller's last input: a touch brings them
// back, the controller's next button or stick hides them. Android lists some
// keyboards and built-in keys as game controllers (Issue #177, a POCO X3 GT:
// the buttons vanished as the game started and never came back).
void note_controller(bool present);
void note_controller_input();
void note_touch();
bool touch_controls_active();

// Whether the buttons carry their names and LB/RB their arrows
// (touch_labels.h; SFR_TOUCH_LABELS=0 hides them, Issue #236). Hidden, the
// readout's word (fps_readout.h) has this bit set.
constexpr uint32_t touch_names_hidden_bit = 1u << 17;
bool touch_names_shown();

// The player's choice of controls (touch_options.h): SFR_TOUCH_HIDDEN and
// SFR_TOUCH_UNNAMED, lists of control names such as "ls,lt"; read once.
// touch_options_from is that reading for given values (null for unset).
TouchOptions touch_options_chosen();
TouchOptions touch_options_from(const char* hidden, const char* unnamed);
// The player's layout (touch_layout.h): SFR_TOUCH_LAYOUT, read once; the
// default layout when unset or empty.
TouchLayout touch_layout_chosen();
}
