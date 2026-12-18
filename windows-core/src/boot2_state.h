// SPDX-License-Identifier: GPL-3.0-or-later
// BOOT2 shared state and pure logic (header-only, no D3D): background compilation progress published by the live
// renderer, the first-launch opening-movie skip hold, the top-right progress panel timeline and its texts.
#pragma once
#include "settings.h"
#include <Windows.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace core::boot2 {
// CORE_LIVE_BOOT2: all (default), none/off, or a list of necessary,movie_hold.
//   necessary:  boot waits only for the necessary set (keys first used before the first race, by first use);
//               the rest of the boot subset goes to the F4 warm queue ahead of the course phases.
//   movie_hold: with CORE_BOOT2_HEAD=<n> (B10: unset by default, boot then waits for the whole set) boot waits only for
//               the first n; the tail compiles while the opening movie plays, and skipping it is held until it is ready.
enum Flags : uint32_t { necessary = 1, movie_hold = 2, all = 3 };
inline uint32_t parse_flags(std::string_view text) {
    if (text == "all") return all;
    if (text == "none" || text == "off") return 0;
    uint32_t flags = 0;
    for (;;) {
        const auto comma = text.find(',');
        const auto name = text.substr(0, comma);
        if (name == "necessary") flags |= necessary;
        else if (name == "movie_hold") flags |= movie_hold;
        else throw std::runtime_error("CORE_LIVE_BOOT2 requires all, none, off, or necessary,movie_hold");
        if (comma == text.npos) break;
        text.remove_prefix(comma + 1);
    }
    return flags;
}
inline uint32_t config() {
    static const uint32_t value = [] {
        const char* text = std::getenv("CORE_LIVE_BOOT2");
        try { return parse_flags(text ? text : "all"); }
        catch (const std::exception& e) { std::fprintf(stderr, "BOOT2 warning: %s; using all\n", e.what()); return uint32_t(all); }
    }();
    return value;
}

// Published by the live renderer (render thread), read by the overlay (render thread) and the guest input thread.
struct Progress {
    std::atomic<uint32_t> total{0}, done{0};                       // boot wait + background work (necessary tail + warm)
    std::atomic<bool> compiling{false};                            // a PSO missed the library and is really being compiled
    std::atomic<uint32_t> necessary_total{0}, necessary_done{0};   // the necessary tail only
    std::atomic<bool> armed{false};           // a necessary tail was queued after boot (the movie hold may apply)
    std::atomic<bool> necessary_ready{false};
};
inline Progress& progress() { static Progress value; return value; }
// What the panel shows: nothing while everything comes from the PSO library (a warm launch), the work once a PSO compiles.
inline std::pair<uint32_t, uint32_t> panel_progress(const Progress& p) {
    if (!p.compiling.load()) return {0, 0};
    return {p.total.load(), p.done.load()};
}

// Opening movie skip hold (first launch: the necessary tail is still compiling while the movie plays).
// Masked while held: A, B, X, Y, START, BACK. Buttons still held when the hold ends stay masked until released,
// so a press made during the hold does not skip the moment the set becomes ready.
constexpr uint16_t movie_skip_buttons = 0x1000 | 0x2000 | 0x4000 | 0x8000 | 0x0010 | 0x0020;
class MovieSkipGate {
public:
    static constexpr double active_window_s = 0.3;  // RenderNextFrame is called every frame while a movie plays
    static constexpr double max_hold_s = 90;        // never trap the player
    void movie_call(double now) { std::lock_guard lock(mutex_); last_call_ = now; }
    bool movie_active(double now) const { std::lock_guard lock(mutex_); return active_locked(now); }
    uint16_t filter(uint16_t buttons, double now, bool enabled, bool armed, bool ready) {
        std::lock_guard lock(mutex_);
        const bool expired = hold_start_ >= 0 && now - hold_start_ >= max_hold_s;
        if (enabled && armed && !ready && active_locked(now) && !expired) {
            if (hold_start_ < 0) hold_start_ = now;
            holding_ = true;
            if (buttons & movie_skip_buttons) ++blocked_;
            return uint16_t(buttons & ~movie_skip_buttons);
        }
        if (holding_) { holding_ = false; suppressed_ = uint16_t(buttons & movie_skip_buttons); released_ = true; timed_out_ = expired; }
        suppressed_ &= buttons;
        return uint16_t(buttons & ~suppressed_);
    }
    bool holding() const { std::lock_guard lock(mutex_); return holding_; }
    // One-shot: true once after the hold ended (for logging); expired tells whether the safety limit ended it.
    bool take_release(bool& expired) {
        std::lock_guard lock(mutex_);
        if (!released_) return false;
        released_ = false; expired = timed_out_; return true;
    }
    uint64_t blocked() const { std::lock_guard lock(mutex_); return blocked_; }

private:
    bool active_locked(double now) const { return last_call_ >= 0 && now - last_call_ <= active_window_s; }
    mutable std::mutex mutex_;
    double last_call_ = -1, hold_start_ = -1;
    bool holding_ = false, released_ = false, timed_out_ = false;
    uint16_t suppressed_ = 0;
    uint64_t blocked_ = 0;
};
inline MovieSkipGate& movie_gate() { static MovieSkipGate value; return value; }
inline double seconds_now() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
// Live pad hook (guest input thread).
inline uint16_t filter_live_buttons(uint16_t buttons) {
    auto& p = progress();
    const uint16_t out = movie_gate().filter(buttons, seconds_now(), (config() & movie_hold) != 0, p.armed.load(), p.necessary_ready.load());
    bool expired = false;
    if (movie_gate().take_release(expired))
        std::fprintf(stderr, "BOOT2 movie_hold released reason=%s blocked_samples=%llu\n", expired ? "timeout" : "ready",
                     static_cast<unsigned long long>(movie_gate().blocked()));
    return out;
}

// UI language: Windows display language (zh-TW / ja / en), override ui_language / CORE_UI_LANGUAGE.
enum class Language { en, ja, zh_tw };
inline Language language_from_langid(LANGID id) {
    const auto primary = PRIMARYLANGID(id), sub = SUBLANGID(id);
    if (primary == LANG_JAPANESE) return Language::ja;
    // Traditional Chinese: Taiwan, Hong Kong, Macao. Simplified Chinese has no text here and falls back to English.
    if (primary == LANG_CHINESE && (sub == SUBLANG_CHINESE_TRADITIONAL || sub == SUBLANG_CHINESE_HONGKONG || sub == SUBLANG_CHINESE_MACAU))
        return Language::zh_tw;
    return Language::en;
}
inline bool parse_language(std::string_view text, LANGID system, Language& out) {
    std::string value(text);
    for (auto& c : value) if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    if (value == "auto" || value.empty()) { out = language_from_langid(system); return true; }
    if (value == "en" || value == "english") { out = Language::en; return true; }
    if (value == "ja" || value == "japanese") { out = Language::ja; return true; }
    if (value == "zh-tw" || value == "zh_tw" || value == "tchinese") { out = Language::zh_tw; return true; }
    return false;
}
inline Language ui_language() {
    Language out = Language::en;
    const auto text = setting("CORE_UI_LANGUAGE", "ui_language", "auto");
    if (!parse_language(text, GetUserDefaultUILanguage(), out)) {
        std::fprintf(stderr, "BOOT2 warning: ui_language must be auto, en, ja or zh-tw; using auto\n");
        out = language_from_langid(GetUserDefaultUILanguage());
    }
    return out;
}
// boot_progress_overlay / CORE_BOOT_PROGRESS_OVERLAY: 1 (default) or 0.
inline bool overlay_enabled() {
    const auto value = setting("CORE_BOOT_PROGRESS_OVERLAY", "boot_progress_overlay", "1");
    if (value == "1") return true;
    if (value == "0") return false;
    std::fprintf(stderr, "BOOT2 warning: boot_progress_overlay must be 0 or 1; using 1\n");
    return true;
}

// Panel timeline: appears when work stays outstanding for appear_delay (panel_progress keeps it away from a warm launch), fades
// in, shows "Preparing NN%" (never 100 % before everything is done), then "complete" for complete_hold, fades out.
struct PanelView {
    bool visible = false;
    float opacity = 0;
    bool complete = false;
    uint32_t percent = 0;
};
class PanelTimeline {
    uint32_t shown_percent_ = 0;
public:
    static constexpr double appear_delay = 0.1, fade_in = 0.25, complete_hold = 1.5, fade_out = 0.4;
    PanelView update(double now, uint32_t total, uint32_t done) {
        PanelView v;
        switch (state_) {
        case State::idle:
            if (total == 0 || done >= total) return v;
            state_ = State::pending; start_ = now;
            [[fallthrough]];
        case State::pending:
            if (done >= total) { state_ = State::finished; return v; }
            if (now - start_ < appear_delay) return v;
            state_ = State::shown; shown_ = now;
            [[fallthrough]];
        case State::shown:
            if (done >= total) { state_ = State::complete; complete_ = now; return update(now, total, done); }
            v.visible = true; v.opacity = float(std::clamp((now - shown_) / fade_in, 0.0, 1.0));
            // The total grows as the title queues more shaders; what is shown never goes back.
            shown_percent_ = (std::max)(shown_percent_, percent(total, done));
            v.percent = shown_percent_;
            return v;
        case State::complete: {
            const double t = now - complete_;
            if (t >= complete_hold + fade_out) { state_ = State::finished; return v; }
            v.visible = true; v.complete = true; v.percent = 100;
            const double in = std::clamp((now - shown_) / fade_in, 0.0, 1.0);
            v.opacity = float(t <= complete_hold ? in : in * (1 - (t - complete_hold) / fade_out));
            return v;
        }
        case State::finished: return v;
        }
        return v;
    }
    bool finished() const { return state_ == State::finished; }
    static uint32_t percent(uint32_t total, uint32_t done) {
        if (!total) return 100;
        if (done >= total) return 100;
        return (std::min)(99u, uint32_t(uint64_t(done) * 100 / total));
    }

private:
    enum class State { idle, pending, shown, complete, finished } state_ = State::idle;
    double start_ = 0, shown_ = 0, complete_ = 0;
};
// UTF-8 panel text. No "can skip" hint (user decision).
inline std::string panel_text(Language language, const PanelView& view) {
    if (view.complete) {
        switch (language) {
        case Language::zh_tw: return "\xE7\xB7\xA8\xE8\xAD\xAF\xE5\xAE\x8C\xE6\x88\x90";  // 編譯完成
        case Language::ja: return "\xE3\x82\xB3\xE3\x83\xB3\xE3\x83\x91\xE3\x82\xA4\xE3\x83\xAB\xE5\xAE\x8C\xE4\xBA\x86";  // コンパイル完了
        default: return "Compilation complete";
        }
    }
    const auto number = std::to_string(view.percent) + "%";
    switch (language) {
    case Language::zh_tw:
    case Language::ja: return "\xE6\xBA\x96\xE5\x82\x99\xE4\xB8\xAD " + number;  // 準備中
    default: return "Preparing " + number;
    }
}
// Layout in 1280x720 design units: top right inside the 16:9 title-safe area (5 % margins).
namespace layout {
constexpr float panel_width = 248, panel_height = 46, right_margin = 64, top_margin = 36;
constexpr float panel_x = 1280 - right_margin - panel_width, panel_y = top_margin;
constexpr float bar_x = panel_x + 16, bar_y = panel_y + panel_height - 9, bar_width = panel_width - 32, bar_height = 3;
}
}  // namespace core::boot2
