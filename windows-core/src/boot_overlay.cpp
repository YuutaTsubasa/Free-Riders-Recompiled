// SPDX-License-Identifier: GPL-3.0-or-later
#include "boot_overlay.h"
#include "diagnostics.h"
#include "live/device.h"
#include <Windows.h>
#include <array>
#include <chrono>
#include <cstdio>

namespace core::boot_ui {
namespace {
constexpr std::array<float, 4> accent{0.40f, 0.72f, 1.0f, 1};  // #66B8FF, the launcher's blue (achievement_canvas.cpp launcher_blue)
std::string ppu_key(const std::string& text, float ppu) { return text + "@" + std::to_string(int(ppu * 1000 + 0.5f)); }
}  // namespace

uint32_t painter_language(boot2::Language language) {
    switch (language) {
    case boot2::Language::ja: return ach_ui::lang_japanese;
    case boot2::Language::zh_tw: return ach_ui::lang_tchinese;
    default: return ach_ui::lang_english;
    }
}

BootOverlay::BootOverlay(Options options) : options_(std::move(options)) {
    if (!options_.clock) {
        const auto start = std::chrono::steady_clock::now();
        options_.clock = [start] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(); };
    }
    if (!options_.progress) options_.progress = [] {
        return boot2::panel_progress(boot2::progress());
    };
    if (!options_.painter) options_.painter = [] { return ach_ui::make_painter(); };
    if (options_.asynchronous) thread_ = std::thread([this] { worker(); });
    else {
        try { inline_painter_ = options_.painter(); }
        catch (const std::exception& error) { core::diagnostic_log( "BOOT2 panel painter failed: %s\n", error.what()); }
    }
}
BootOverlay::~BootOverlay() {
    { std::lock_guard lock(mutex_); stopping_ = true; }
    work_ready_.notify_all();
    if (thread_.joinable()) thread_.join();
}
void BootOverlay::worker() {
    SetThreadDescription(GetCurrentThread(), L"Core boot progress panel");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    std::unique_ptr<ach_ui::Painter> painter;
    try { painter = options_.painter(); }
    catch (const std::exception& error) { core::diagnostic_log( "BOOT2 panel painter failed: %s\n", error.what()); }
    std::unique_lock lock(mutex_);
    for (;;) {
        work_ready_.wait(lock, [&] { return stopping_ || job_.has_value(); });
        if (stopping_) return;
        auto job = std::move(*job_); job_.reset(); running_ = true;
        lock.unlock();
        std::shared_ptr<live::Image> image;
        try { if (painter) image = job.second(*painter); }
        catch (const std::exception& error) { core::diagnostic_log( "BOOT2 panel raster failed: %s\n", error.what()); }
        lock.lock();
        running_ = false;
        if (pending_ == job.first) pending_.clear();
        if (image) {
            if (images_.size() >= 4) images_.erase(images_.begin());
            images_[job.first] = std::move(image);
        }
        work_done_.notify_all();
    }
}
void BootOverlay::wait_idle() {
    std::unique_lock lock(mutex_);
    work_done_.wait(lock, [&] { return !running_ && !job_.has_value(); });
}
std::shared_ptr<const live::Image> BootOverlay::image_locked(const std::string& text, bool complete, float ppu) {
    const auto key = ppu_key(text, ppu);
    if (auto it = images_.find(key); it != images_.end()) return it->second;
    const ach_ui::BootPanelContent content{text, painter_language(options_.language), complete, boot2::layout::panel_width,
                                           boot2::layout::panel_height};
    auto job = [content, ppu](ach_ui::Painter& p) { return p.boot_panel(content, ppu); };
    if (!options_.asynchronous) {
        std::shared_ptr<live::Image> image;
        try { if (inline_painter_) image = job(*inline_painter_); }
        catch (const std::exception& error) { core::diagnostic_log( "BOOT2 panel raster failed: %s\n", error.what()); }
        if (!image) return nullptr;
        return images_[key] = std::move(image);
    }
    if (pending_ != key) {  // only the newest text matters: replace a queued older request
        pending_ = key;
        job_.emplace(key, std::move(job));
        work_ready_.notify_one();
    }
    return nullptr;
}
void BootOverlay::frame(float ppu, std::vector<live::OverlaySprite>& out, float) {
    const double now = options_.clock();
    const auto [total, done] = options_.progress();
    std::lock_guard lock(mutex_);
    view_ = timeline_.update(now, total, done);
    if (!view_.visible) {
        if (timeline_.finished()) { images_.clear(); shown_.reset(); }
        return;
    }
    text_ = boot2::panel_text(options_.language, view_);
    if (auto image = image_locked(text_, view_.complete, ppu)) shown_ = image;
    if (!shown_) return;  // first rasterisation still running
    using namespace boot2::layout;
    live::OverlaySprite panel;
    panel.image = shown_; panel.x = panel_x; panel.y = panel_y; panel.width = panel_width; panel.height = panel_height;
    panel.tint = {1, 1, 1, view_.opacity}; panel.native = true;
    out.push_back(panel);
    live::OverlaySprite track;
    track.x = bar_x; track.y = bar_y; track.width = bar_width; track.height = bar_height;
    track.tint = {1, 1, 1, 0.16f * view_.opacity};
    out.push_back(track);
    live::OverlaySprite fill = track;
    fill.width = bar_width * float(view_.percent) / 100;
    fill.tint = {accent[0], accent[1], accent[2], view_.opacity};
    if (fill.width > 0) out.push_back(fill);
}
boot2::PanelView BootOverlay::last_view() const { std::lock_guard lock(mutex_); return view_; }
std::string BootOverlay::last_text() const { std::lock_guard lock(mutex_); return text_; }

std::shared_ptr<BootOverlay> install() {
    if (!boot2::overlay_enabled()) { core::diagnostic_log( "BOOT2 panel off (boot_progress_overlay=0)\n"); return nullptr; }
    try {
        BootOverlay::Options options;
        options.language = boot2::ui_language();
        const auto language = options.language;
        auto overlay = std::make_shared<BootOverlay>(std::move(options));
        live::add_overlay_source(overlay);
        core::diagnostic_log( "BOOT2 panel ready language=%s\n",
                     language == boot2::Language::zh_tw ? "zh-tw" : language == boot2::Language::ja ? "ja" : "en");
        return overlay;
    } catch (const std::exception& error) {
        core::diagnostic_log( "BOOT2 panel disabled: %s\n", error.what());
        return nullptr;
    }
}
}  // namespace core::boot_ui
