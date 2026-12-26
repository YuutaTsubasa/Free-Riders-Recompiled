// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "input_bindings.h"
#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <istream>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace core {
// Published by the render window; null in headless runs.
inline std::atomic<void*> input_window{nullptr};
struct PadState {
    bool connected=false;
    uint16_t buttons=0;
    uint8_t lt=0, rt=0;
    int16_t lx=0, ly=0, rx=0, ry=0;
    bool operator==(const PadState&) const = default;
};
struct PadSnapshot { PadState state; uint32_t packet=0; };
// The second real pad counts once it has pressed A or Start, and until it is lost: a pad merely lying connected is nobody.
class SecondPadJoin {
public:
    PadState update(const PadState& raw);
private:
    bool joined_=false;
};
PadState keyboard_pad(const std::array<bool,256>& keys, bool foreground,bool photo=false,const KeyboardBindings& bindings=player1_keys());
PadState combine_pads(PadState pad,const PadState& keyboard);
enum class InputAnchor { menu_ready, race_begin };
struct InputEvent {
    uint64_t tick=0;
    unsigned line=0, player=0;
    PadState pad;
    std::string word;
};
struct InputScript { std::array<std::vector<InputEvent>,2> sections; };
InputScript parse_input_script(std::istream&);

class InputSampler {
public:
    explicit InputSampler(InputScript script, bool live=false);
    bool anchor(InputAnchor, uint64_t tick);
    // One call before each input update. Polling never advances this clock.
    std::string sample(uint64_t tick);
    PadSnapshot poll(unsigned player) const;
    // CORE_INPUT_AS_LIVE=1: a script drives the hooks a live pad uses, so tests reach the pad-only race paths.
    bool live() const { return live_ || as_live_; }
    void set_as_live(bool on) { as_live_=on; }
    // Whether player 1's pad is connected; one load, so a lone first player pays only its branch.
    bool second_present() const { return second_present_.load(std::memory_order_relaxed); }
private:
    InputScript script_;
    bool live_=false, as_live_=false;
    std::array<std::optional<uint64_t>,2> origins_;
    std::array<size_t,2> next_{};
    std::array<PadSnapshot,4> pads_{};
    std::array<PadState,4> raw_{};
    std::optional<uint64_t> previous_;
    std::atomic<bool> second_present_{false};
    mutable std::mutex mutex_;
};
// Live and scripted pads pass through each filter in registration order before any guest poll.
// Register before the guest starts; a filter sees all players so closing a host menu swallows the whole sample.
using PadFilter=std::function<void(std::array<PadState,4>&)>;
void add_pad_filter(PadFilter filter);
void initialize_input_script();
InputSampler* input_script();
}
