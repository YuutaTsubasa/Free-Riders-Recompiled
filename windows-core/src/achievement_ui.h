// SPDX-License-Identifier: GPL-3.0-or-later
// ACH2: achievement unlock notification and achievement menu (presentation modelled on Unleashed Recompiled;
// semantics only, no code or assets taken). Host-only: the controller feeds the live renderer's overlay layer
// (src/live/overlay.h) and filters live pad input; rasterisation (DirectWrite/Direct2D/WIC) is in
// achievement_canvas.cpp and runs on a worker thread so the render thread only uploads finished images.
#pragma once
#include "achievement_hooks.h"
#include "achievements.h"
#include "input_script.h"
#include "live/overlay.h"
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace core::live { struct Image; }

namespace core::ach_ui {
// XDBF / XGetLanguage ids; 8 = Traditional Chinese (not in this title's XDBF: names fall back to English).
constexpr uint32_t lang_english = 1, lang_japanese = 2, lang_german = 3, lang_french = 4, lang_spanish = 5,
                   lang_italian = 6, lang_tchinese = 8;

enum class MenuMode { off, pause, hotkey };
struct Config {
    bool notifications = true;        // achievement_notifications: hides only the popup; unlocks are still saved
    MenuMode menu = MenuMode::pause;  // pause = My Data entry; hotkey also allows Back (Tab by default) outside race pause
    uint32_t language = lang_english; // achievement_language: auto follows the game's console language
    bool sound = true;                // achievement_sound: game UI sound on popup / open / close
    // Packed guest 8222FA18 (bank, cue) requests: bank 16 cue 1 = the dialog confirm sound, cue 8 = its cancel sound.
    uint32_t sound_unlock = ach_hooks::pack_sound(ach_hooks::sound_bank_ui, ach_hooks::sound_cue_confirm);
    uint32_t sound_open = ach_hooks::pack_sound(ach_hooks::sound_bank_ui, ach_hooks::sound_cue_confirm);
    uint32_t sound_close = ach_hooks::pack_sound(ach_hooks::sound_bank_ui, ach_hooks::sound_cue_cancel);
};
// "auto" (game language), a number 1..8 or en/ja/de/fr/es/it/zh-tw.
std::optional<uint32_t> parse_language(std::string_view value, uint32_t game_language);
// From settings.ini / environment (CORE_ACH_NOTIFICATIONS, CORE_ACH_MENU, CORE_ACH_LANGUAGE, CORE_ACH_SOUND).
Config read_config(uint32_t game_language);

struct Catalog {
    ach::AchievementTable table;
    std::vector<uint8_t> xdbf;  // keeps the icon PNGs (namespace 2)
    std::span<const uint8_t> icon(uint32_t image_id) const;
};

struct UiText {
    const char* unlocked;     // notification header
    const char* title;        // menu title
    const char* back;         // button guide
    const char* secret;       // locked description of a secret achievement
};
const UiText& ui_text(uint32_t language);
// "YYYY/MM/DD HH:MM" (local time unless utc).
std::string format_unlock_time(uint64_t filetime, bool utc = false);
// Unlocked first, newest first (ties by table order), then locked in table order. Indices into table.items.
std::vector<size_t> menu_order(const ach::AchievementTable& table, const std::map<uint32_t, uint64_t>& unlocked);
enum class Trophy { bronze, silver, gold };
Trophy trophy_for(size_t unlocked, size_t total);  // < 50 % bronze, >= 50 % silver, all gold

// Layout in 1280x720 design units (scaled by the output height, centred in the 16:9 area).
namespace layout {
constexpr float toast_top = 52, toast_height = 96, toast_min_width = 340, toast_max_width = 960;
constexpr float panel_x = 170, panel_y = 64, panel_width = 940, panel_height = 592;
constexpr float list_top = 148, row_height = 76, row_x = 186, row_width = 900, row_inner = 72;
constexpr size_t visible_rows = 6;
constexpr float scroll_x = 1094, scroll_width = 4;
constexpr float hint_right = 1256, hint_bottom = 696, hint_height = 34;
}

// Notification timing: expand + fade in, hold, fade out (seconds since it started).
struct ToastFrame { float opacity = 0, reveal = 0; bool done = false; };
constexpr double toast_in = 0.25, toast_hold = 2.6, toast_out = 0.35;
ToastFrame toast_frame(double t);

// Menu list scroll window: first visible row keeping the selection visible.
size_t scroll_first(size_t selection, size_t first, size_t count, size_t visible = layout::visible_rows);

// What the rasteriser draws (UTF-8 text, PNG icon bytes). Implemented by achievement_canvas.cpp.
struct ToastContent { std::string header, name; std::span<const uint8_t> icon; uint32_t language; };
struct RowContent {
    std::string name, description, date;  // date empty when locked
    std::span<const uint8_t> icon;
    bool unlocked;
    uint32_t language;
    bool photo=false;
    double slider=-1;
};
struct PanelContent { std::string title, count, back; Trophy trophy; uint32_t language; bool photo=false; };
struct HintContent { std::string text; uint32_t language; std::string key="BACK"; };
// BOOT2 progress panel background and text (the bar is drawn as solid overlay sprites on top).
struct BootPanelContent { std::string text; uint32_t language; bool complete; float width, height; };
class Painter {
public:
    virtual ~Painter() = default;
    // Each returns a premultiplied BGRA image of round(size * pixels_per_unit) pixels.
    virtual std::shared_ptr<live::Image> toast(const ToastContent&, float pixels_per_unit) = 0;
    virtual std::shared_ptr<live::Image> row(const RowContent&, float pixels_per_unit) = 0;
    virtual std::shared_ptr<live::Image> panel(const PanelContent&, float pixels_per_unit) = 0;
    virtual std::shared_ptr<live::Image> highlight(float pixels_per_unit) = 0;
    virtual std::shared_ptr<live::Image> hint(const HintContent&, float pixels_per_unit) = 0;
    virtual std::shared_ptr<live::Image> boot_panel(const BootPanelContent&, float) { return nullptr; }
};
// DirectWrite / Direct2D (WIC bitmap target) / WIC PNG decode. Use from one thread at a time.
std::unique_ptr<Painter> make_painter();

class Controller final : public live::OverlaySource {
public:
    using Clock = std::function<double()>;  // seconds
    struct Options {
        Config config;
        bool asynchronous = true;           // false: rasterise inline (tests)
        Clock clock;                        // default: steady clock
        std::function<bool()> pause_active; // default: ach_hooks::pause_menu_active
        std::function<std::unique_ptr<Painter>()> painter;  // default: make_painter (created on the worker)
    };
    Controller(std::shared_ptr<const Catalog> catalog, std::map<uint32_t, uint64_t> unlocked, Options options);
    ~Controller() override;
    Controller(const Controller&) = delete;
    Controller& operator=(const Controller&) = delete;

    // Unlock callback (any thread): records the time and queues the notification.
    void unlocked(uint32_t id, uint64_t filetime);
    // Live pad filter (guest input thread): opens/navigates/closes the menu; returns what the game may see.
    PadState filter(const PadState& pad);
    void filter(std::array<PadState,4>& pads);
    void frame(float pixels_per_unit, std::vector<live::OverlaySprite>& out, float width = 1280) override;

    bool open_menu(bool from_mydata = false);
    void close_menu();
    // Test/diagnostic accessors.
    bool menu_open() const;
    size_t selection() const;
    size_t first_row() const;
    std::vector<uint32_t> menu_ids() const;
    std::optional<uint32_t> showing() const;
    size_t queued() const;
    void wait_idle();  // waits for pending rasterisation

private:
    double now() const;
    void open_locked(double t);
    void close_locked(double t);
    void move_locked(int delta);
    PadState filter_locked(const PadState& pad);
    std::shared_ptr<const live::Image> image_locked(const std::string& key, std::function<std::shared_ptr<live::Image>(Painter&)> job);
    void worker();
    void photo_frame(float ppu,std::vector<live::OverlaySprite>& out,float width);

    std::shared_ptr<const Catalog> catalog_;
    Options options_;
    mutable std::mutex mutex_;
    std::map<uint32_t, uint64_t> unlocked_;
    std::deque<uint32_t> queue_;
    std::optional<uint32_t> current_;
    double current_start_ = 0;
    bool current_started_ = false;
    // Menu.
    bool open_ = false;
    double open_time_ = 0;
    std::vector<size_t> order_;
    size_t selection_ = 0, first_ = 0;
    // Input.
    uint16_t previous_buttons_ = 0, suppressed_ = 0;
    bool suppress_sticks_ = false;
    bool from_mydata_ = false, wait_release_ = false;
    int held_direction_ = 0;
    double held_since_ = 0, repeat_at_ = 0;
    // Images.
    float ppu_ = 0;
    std::map<std::string, std::shared_ptr<const live::Image>> images_;
    std::set<std::string> pending_;
    std::deque<std::pair<std::string, std::function<std::shared_ptr<live::Image>(Painter&)>>> jobs_;
    std::condition_variable work_ready_, work_done_;
    size_t running_ = 0;
    bool stopping_ = false;
    std::unique_ptr<Painter> inline_painter_;
    std::thread thread_;
};

// Core wiring (main.cpp): parses the title XDBF from the loaded image header/bytes, loads the profile's unlock
// store read-only, registers the overlay source, the unlock callback and the live pad filter. Returns the
// controller or null when disabled (no profile, no live input, no XDBF, or achievement UI turned off).
std::shared_ptr<Controller> install(std::span<const uint8_t> xex_header, const ach::ImageRead& image_read,
                                    const std::filesystem::path& store_file, uint64_t xuid, uint32_t game_language);
}  // namespace core::ach_ui
