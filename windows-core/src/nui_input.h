// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "input_script.h"
#include <algorithm>
#include <array>
#include <atomic>
namespace core {
constexpr uint32_t skeleton_size=2736, race_body_size=4788;
// menu_hand: where the right stick has moved the menu hand (MenuHand), or null for the parked hand.
std::array<uint8_t,skeleton_size> skeleton_frame(const PadState&, uint32_t frame, uint64_t timestamp_ms, uint32_t enrollment, bool racing, bool scene_cursor=false, const std::array<float,3>* menu_hand=nullptr, const std::array<std::array<float,3>,2>* race_hands=nullptr, uint32_t tracking_id=1);
// The second skeleton: slot 1, tracking id 2, the same body as the first.
void skeleton_second_slot(std::array<uint8_t,skeleton_size>&, const PadState&, uint32_t enrollment, bool racing, const std::array<float,3>* menu_hand=nullptr, const std::array<std::array<float,3>,2>* race_hands=nullptr);
// The right stick moves the menu's hand cursor. The first push brings the parked hand to the screen centre; X doubles
// the speed; BACK parks it again. Speeds are upstream's (nui_skeleton.cpp move): about 900 px/s on both axes.
class MenuHand {
public:
    const std::array<float,3>* update(const PadState&, uint64_t timestamp_ms, bool racing);
    // The mouse put the hand at (x, y) (z 2.25): the stick goes on from there. park() gives the hand back to its rest.
    void point(float x, float y) { active_=true; hand_={std::clamp(x,-0.4f,0.7f),std::clamp(y,-0.3f,0.7f),2.25f}; }
    void park() { active_=false; }
    bool active() const { return active_; }
private:
    std::array<float,3> hand_{};
    uint64_t last_ms_=0;
    bool active_=false;
};
// Race hands, following the right stick continuously and smoothly (the arms on screen; gestures read the stick).
class RaceHands {
public:
    const std::array<std::array<float,3>,2>& update(const PadState&, uint64_t ms);
private:
    std::array<std::array<float,3>,2> hands_{};
    uint64_t last_ms_=0;
    bool started_=false;
};
// Whether the right stick is out of its dead zone.
bool right_stick_moved(const PadState&);
class RaceInput {
public:
    void update(const PadState&, float seconds, unsigned rate=1);
    void write(std::array<uint8_t,race_body_size>&) const;
    uint32_t reach_flags() const;
    uint32_t detect(uint32_t address, std::array<uint8_t,96>& detector,
                    std::array<uint8_t,84>& result, std::array<uint8_t,108>& source, std::array<uint8_t,8>& shared) const;
    bool holds_hands() const { return pad_.connected && pad_.lt>30; }
private:
    PadState pad_{};
    uint16_t pressed_=0, released_=0;
    float held_seconds_=0;
    uint32_t crouch_ticks_=0, trigger_ticks_=0;
    unsigned rate_=1;
    mutable std::array<int,2> wipe_remainder_{}, wipe_position_{}, wipe_delta_{};
    mutable std::array<unsigned,2> wipe_steps_{};
};
// D-pad Up in a race hides the HUD with the game's own call, 82408998(root, 1, 0), the one pause makes (823FB03C), and
// shows it again. The game's calls go on underneath: while hidden its shows are dropped and remembered. update runs on
// the input update, game_call and sync on the HUD's; the race ending (or restart, the HUD starting) forgets everything.
class HudToggle {
public:
    bool update(uint16_t pressed, int16_t ly, uint32_t race, bool menu); // True when this press toggled.
    void restart();
    bool game_call(uint32_t mode); // True when the game's 82408998(mode) must be dropped.
    int sync(); // The mode to apply now on a HUD update, or -1.
    bool hidden() const { return wanted_.load(std::memory_order_relaxed); }
private:
    void forget();
    std::atomic<bool> wanted_{false}, restart_{false};
    uint32_t race_=0;
    bool applied_=false, shown_=true;
};
// Holding X or Start in a story scene fills the scene's own skip gauge (823DC2D0). A button already down when the scene
// starts counts only after a release; X with the right stick out is the hand cursor's speed, not a hold.
class SceneSkipHold {
public:
    bool update(const PadState&, bool racing, uint64_t input_update);
private:
    uint64_t last_=0;
    bool armed_=false;
};
// Relay Race with one pad (team mode 3, upstream docs/relay-race.md). The game waits for the racer to leave the sensor and
// somebody new to step in: A or BACK at a swap point is that swap, no skeleton for 45 frames, then the same slot under a
// new tracking id (3, 4, ...), not yet identified, so the title runs NuiIdentityIdentify (82437E48). update runs on the
// input update, frame on the sensor's. Racer state ([83E53160]+0x1C4): 5 racing, 3 at the gate, 4 the next one coming in;
// the gate takes one swap per arrival, as the state reads 3 again for a moment after a swap.
class RelaySwap {
public:
    enum class Event { none, gate, swap, left };
    struct Frame { bool present=true; uint32_t tracking_id=1; bool forget=false; };
    Event update(uint16_t pressed, bool relay, bool racing, uint32_t racer_state, bool menu_asks);
    Frame frame();
private:
    std::atomic<uint32_t> out_{0}, tracking_{1};
    uint32_t last_state_=~0u;
    bool armed_=false;
};
// A race is a two-player race when the second pad had joined before it started, and stays one until it ends even if the
// pad is lost (its controls go neutral, never to the first pad; upstream docs/two-players.md). A pad joining during a race
// waits for the next, and a relay never has a second person (upstream nui_hooks.cpp:900-904).
class TwoPlayerRace {
public:
    // Call only when second || active(); otherwise idle(), which reads no guest state.
    void update(bool second, bool racing, bool relay);
    void idle() { armed_=false; }
    bool active() const { return active_.load(std::memory_order_relaxed); }
private:
    std::atomic<bool> active_{false};
    bool armed_=false;
};
// Tag Race holding hands: the answer to 822C8D88, 1 when both of the team's first two racers can (racer +108 at 0 or 3)
// and both players hold LT, otherwise 2.
inline uint32_t tag_hands(bool first_ready, bool second_ready, const RaceInput& first, const RaceInput& second) {
    return first_ready && second_ready && first.holds_hands() && second.holds_hands() ? 1 : 2;
}
class MenuPad {
public:
    uint16_t update(const PadState&, bool menu, unsigned rate=1);
private:
    uint16_t previous_=0;
    std::array<unsigned,4> held_{};
    unsigned rate_=1;
};
struct MenuAction {
    uint32_t type=0, elapsed=0, command=0;
    bool operator==(const MenuAction&) const = default;
};
class MenuProgress {
public:
    bool update(uint32_t manager, MenuAction before, MenuAction after, bool serviced, unsigned rate=1);
private:
    uint32_t manager_=0;
    MenuAction previous_{};
    unsigned stalled_=0, rate_=1;
};
int ring_step(uint16_t pressed);
uint32_t menu_shortcut_command(uint32_t type);
const char* pad_speech(uint16_t pressed, bool racing);
int dialog_choice(uint16_t pressed, uint32_t layout, bool live=false);
}
