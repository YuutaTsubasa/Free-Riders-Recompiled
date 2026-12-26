// SPDX-License-Identifier: GPL-3.0-or-later
// Header-only signals between the guest hooks (runtime.cpp race observer, nui_hooks.cpp input update) and the
// achievement UI, so targets that compile the hooks need no extra library.
#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>

namespace core::ach_hooks {
// Hold the My Data page until the overlay closes and every pad has returned to neutral.
inline std::atomic<bool> mydata_active{false};
// Race pause screen: published by race_updated (controller +2088 pause owner, byte +123) on every race update.
inline std::atomic<bool> race_paused{false};
inline std::atomic<int64_t> race_seen_ms{0};
inline int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
inline void observe_race_pause(bool paused) {
    race_paused.store(paused, std::memory_order_relaxed);
    race_seen_ms.store(now_ms(), std::memory_order_relaxed);
}
// True while a race update reported the pause owner as paused within the last 250 ms.
inline bool pause_menu_active() {
    return race_paused.load(std::memory_order_relaxed) && now_ms() - race_seen_ms.load(std::memory_order_relaxed) < 250;
}
// Game UI sound request, consumed on the guest input update. The guest call is 8222FA18(*(0x83E52E18), bank, cue):
// bank selects the player's sound object at +(bank+5)*4, cue is played on it (-1 = none). Values read from the
// guest: dialog 823EF348 plays bank 16 cue 1 (confirm, slots 0/2) and bank 16 cue 8
// (slot 1, cancel); the race pause object 82272020/82272358 plays bank 16 cue 9 (open/back) and bank 18 cue 1
// (select). A request is packed as bank << 16 | cue (never 0 for a non-zero bank; 0 = none).
constexpr uint32_t sound_bank_ui = 16, sound_cue_confirm = 1, sound_cue_cancel = 8;
constexpr uint32_t pack_sound(uint32_t bank, uint32_t cue) { return bank << 16 | (cue & 0xFFFF); }
constexpr uint32_t sound_bank(uint32_t packed) { return packed >> 16; }
constexpr uint32_t sound_cue(uint32_t packed) { return packed & 0xFFFF; }
inline std::atomic<uint32_t> pending_sound{0};
inline void request_sound(uint32_t packed) { if (packed) pending_sound.store(packed, std::memory_order_relaxed); }
inline uint32_t take_sound() { return pending_sound.exchange(0, std::memory_order_relaxed); }
}  // namespace core::ach_hooks
