#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

namespace sfr {
class GuestMemory;

// XINPUT_GAMEPAD; Xbox 360 XAM and Windows XInput share the button bits.
struct GamepadState {
    uint16_t buttons = 0;
    uint8_t left_trigger = 0, right_trigger = 0;
    int16_t thumb_lx = 0, thumb_ly = 0, thumb_rx = 0, thumb_ry = 0;
    bool operator==(const GamepadState&) const = default;
};

namespace gamepad_button {
constexpr uint16_t dpad_up = 0x0001, dpad_down = 0x0002, dpad_left = 0x0004, dpad_right = 0x0008;
constexpr uint16_t start = 0x0010, back = 0x0020, left_thumb = 0x0040, right_thumb = 0x0080;
constexpr uint16_t left_shoulder = 0x0100, right_shoulder = 0x0200;
constexpr uint16_t a = 0x1000, b = 0x2000, x = 0x4000, y = 0x8000;
}

constexpr uint32_t xinput_success = 0, xinput_not_connected = 0x48F;
constexpr uint32_t xinput_state_size = 16;

// Keyboard fallback for user 0. down(virtual_key) reports a held Windows key.
// Arrows: D-pad and left stick; Enter: START; Tab: BACK; Z/Space: A;
// X/Backspace/Escape: B; C: X; V: Y; Q/E: shoulders; F/R: right/left
// trigger; I/J/K/L: right stick.
GamepadState keyboard_gamepad(const std::function<bool(int)>& down);
// Scripted presses for unattended runs (SFR_INPUT_SCRIPT): comma-separated
// "button@seconds[+duration]" entries, e.g. "start@95,a@110+0.5"; duration
// defaults to 0.25 s. Buttons: start back a b x y up down left right lb rb;
// stick directions: lup ldown lleft lright rup rdown rleft rright.
// Returns the buttons held at the given time since start; malformed scripts throw.
GamepadState scripted_gamepad(const std::string& script, double seconds);
// Buttons are OR-ed; each axis keeps the value farther from rest.
GamepadState merge_gamepads(const GamepadState& first, const GamepadState& second);
// Big-endian XINPUT_STATE: packet number, then XINPUT_GAMEPAD.
void write_xinput_state(GuestMemory& memory, uint32_t address, uint32_t packet, const GamepadState& state);

struct InputBindings;
enum class PlayerDevice : uint8_t;

// While held (the Kinect adjustment window is open), every connected
// controller and the keyboard read as at rest: the game waits behind the
// window as it did behind the console's system UI.
void set_input_held(bool held);
// The same while the plain race loading screen is up (Issue #365): it shows
// nothing the player's input would move. Kept apart from set_input_held so
// that neither lets go of the other's hold.
void set_loading_input_held(bool held);
// The same while photo mode is up, and until what left it is let go
// (photo_mode.h): its own, for the same reason.
void set_photo_input_held(bool held);
// Any hold.
bool input_held();

class NativeInput {
public:
    // pad(user) reads a host controller; keyboard() reads the fallback keys
    // (returns rest unless the game window has focus).
    NativeInput(std::function<std::optional<GamepadState>(uint32_t)> pad,
                std::function<GamepadState()> keyboard);
    // Returns xinput_success or xinput_not_connected; always writes all 16 bytes
    // when connected. User 0 is always connected because the keyboard backs it.
    // Safe to call from several guest threads at once: the title polls input
    // without the global execution permit (diagnostic_main.cpp's permit_free),
    // and the packet numbers it keeps are this object's own state.
    uint32_t get_state(GuestMemory& memory, uint32_t user, uint32_t output);
    // The merged state of user 0 (pad, keyboard, script) or a host pad; null
    // when that user has no controller.
    std::optional<GamepadState> current(uint32_t user) const;
    // Configured pad input with bindings applied. A second-player keyboard
    // supplies a connected player; optional scripts can synthesize a pad.
    // User 0's current() is always connected, which says nothing about whether
    // anybody is there.
    std::optional<GamepadState> controller(uint32_t user) const;
    // A host pad's own buttons with its bindings, whether or not the input is
    // held: the adjustment window closes on Back while the game reads none.
    std::optional<GamepadState> pad_through_hold(uint32_t user) const;
    // XamInputSetState: forward rumble motor speeds to a host pad when present.
    // User 0 is always connected (keyboard-backed), so it always succeeds.
    uint32_t set_vibration(uint32_t user, uint16_t left_motor, uint16_t right_motor);
    // A key (Windows virtual-key number) held while the game window has
    // focus, whether or not the input is held and whatever it is bound to
    // (the achievements page's own keys, achievement_overlay.h).
    bool key_down(int key) const { return key_down_ && key_down_(key); }
    // The first player's pad's Share / Capture button (SDL's misc button: an
    // Xbox Series pad's Share, a Switch pad's Capture, a PlayStation 5 pad's
    // microphone button), where the platform reads it: SDL builds only.
    // XInput has none (Windows' own Game Bar takes the Share button).
    bool share_down() const { return share_down_ && share_down_(); }
    // script_clock (optional) gives the SFR_INPUT_SCRIPT time in seconds,
    // negative before the script starts; by default time since creation.
    static NativeInput windows(std::function<void*()> focus_window, std::function<double()> script_clock = {});
    // SDL game controllers, and the keyboard while focus_window (an
    // SDL_Window) has keyboard focus. Events come from the presentation's pump.
    static NativeInput sdl(std::function<void*()> focus_window, std::function<double()> script_clock = {});
    // windows() on Windows, sdl() elsewhere.
    static NativeInput host(std::function<void*()> focus_window, std::function<double()> script_clock = {});
    // Configure each player's devices, bindings, and optional keyboard reader.
    void set_player(uint32_t user, PlayerDevice device, std::shared_ptr<const InputBindings> pad,
                    std::function<GamepadState()> keyboard = {});
    // Optional second scripted controller, using SFR_INPUT_SCRIPT_2.
    void attach_script(std::function<double()> script_clock);
private:
    std::function<std::optional<GamepadState>(uint32_t)> pad_;
    std::function<GamepadState()> keyboard_;
    struct Player {
        uint8_t device = 0;
        std::shared_ptr<const InputBindings> pad;
        std::function<GamepadState()> keyboard;
    };
    std::array<Player, 4> players_{};
    std::function<GamepadState()> script_ = [] { return GamepadState{}; };
    std::function<GamepadState()> second_script_;
    std::function<bool(int)> key_down_;
    std::function<bool()> share_down_;
    std::function<bool(uint32_t, uint16_t, uint16_t)> vibrate_ = [](uint32_t, uint16_t, uint16_t) { return false; };
    // Held only over last_ and packets_. Indirect because a NativeInput is
    // built by a factory and copied out of it, and a mutex is neither
    // copyable nor movable.
    std::shared_ptr<std::mutex> mutex_ = std::make_shared<std::mutex>();
    std::array<GamepadState, 4> last_{};
    std::array<uint32_t, 4> packets_{};
};
}
