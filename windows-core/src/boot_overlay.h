// SPDX-License-Identifier: GPL-3.0-or-later
// BOOT2: top-right background compilation panel ("準備中 63%" -> "編譯完成" ~1.5 s -> fade). A live overlay source
// next to the achievement UI: it reads core::boot2::progress() (published by the live renderer), rasterises the
// panel text with the achievement canvas (DirectWrite/WIC) on a worker thread and draws the bar as solid sprites.
// Setting boot_progress_overlay=1 (default; CORE_BOOT_PROGRESS_OVERLAY), language ui_language (CORE_UI_LANGUAGE).
#pragma once
#include "achievement_ui.h"
#include "boot2_state.h"
#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>

namespace core::boot_ui {
uint32_t painter_language(boot2::Language language);

class BootOverlay final : public live::OverlaySource {
public:
    struct Options {
        boot2::Language language = boot2::Language::en;
        bool asynchronous = true;                                      // false: rasterise inline (tests)
        std::function<double()> clock;                                 // seconds; default steady clock
        std::function<std::pair<uint32_t, uint32_t>()> progress;       // total, done; default boot2::progress()
        std::function<std::unique_ptr<ach_ui::Painter>()> painter;     // default ach_ui::make_painter
    };
    explicit BootOverlay(Options options);
    ~BootOverlay() override;
    BootOverlay(const BootOverlay&) = delete;
    BootOverlay& operator=(const BootOverlay&) = delete;
    void frame(float pixels_per_unit, std::vector<live::OverlaySprite>& out, float width = 1280) override;
    boot2::PanelView last_view() const;
    std::string last_text() const;
    void wait_idle();

private:
    std::shared_ptr<const live::Image> image_locked(const std::string& text, bool complete, float ppu);
    void worker();
    Options options_;
    mutable std::mutex mutex_;
    boot2::PanelTimeline timeline_;
    boot2::PanelView view_;
    std::string text_;
    std::map<std::string, std::shared_ptr<const live::Image>> images_;
    std::shared_ptr<const live::Image> shown_;  // last finished image, kept while the next text rasterises
    std::optional<std::pair<std::string, std::function<std::shared_ptr<live::Image>(ach_ui::Painter&)>>> job_;
    std::string pending_;
    bool running_ = false, stopping_ = false;
    std::condition_variable work_ready_, work_done_;
    std::unique_ptr<ach_ui::Painter> inline_painter_;
    std::thread thread_;
};
// Core wiring (main.cpp): registers the panel as an extra overlay source unless boot_progress_overlay=0.
std::shared_ptr<BootOverlay> install();
}  // namespace core::boot_ui
