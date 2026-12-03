// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <chrono>
#include <atomic>
#include <cstdint>
#include <vector>
#include <mutex>
#include <cstdio>
#include <memory>
#include <filesystem>
#include <string_view>
#include "live/commands.h"
#include "live/texture.h"
#include "live/load_gate.h"
#include "capture/commands.h"
#if CORE_CAPTURE_MODE >= 2 && defined(CORE_IMPORT_METRICS)
#include <utility>
#endif

namespace core {
class GraphicsBackend {
public:
    std::atomic<uint64_t> frames{0}, shaders{0}, draws{0}, resolves{0}, textures{0};
    virtual ~GraphicsBackend() = default;
    virtual void create(uint32_t width, uint32_t height) = 0;
    virtual void present() = 0;
    virtual bool renders() const { return false; }
    // Guest logical back-buffer width (W1 widescreen); 1280 keeps the title's own 16:9 buffer.
    virtual uint32_t logical_width() const { return 1280; }
    // ui_align=center (W3): the race HUD stays in the centred 16:9 area instead of the window edges.
    virtual bool ui_center() const { return false; }
    virtual void resize(uint32_t, uint32_t) {}
    virtual void clear(const live::Clear&) {}
    virtual void shown_area(uint32_t, uint32_t) {}
    virtual void record(std::span<const capture::Command>,std::span<const std::byte>) {}
    virtual void record(capture::Stream& filled) {record(filled.commands,filled.data);}
    virtual void record_stats(const live::Timing::Recording&) {}
    virtual void texture_reader(live::TextureReader) {}
    virtual void texture_writer(live::TextureWriter) {}
    virtual void readback(uint32_t,uint32_t) {}
    virtual void gpu_written(uint32_t,uint32_t) {}
    virtual void pso_archive(std::string_view) {}
    virtual bool pso_racing(bool) {return false;}
    virtual void frame_racing(bool,bool,bool paused=false) {} // Race presence, running and paused, sampled at every guest Present.
    virtual void photo_paused(bool) {} // Probe-only pause bit, sampled with the recorder batch; no guest writes.
    virtual bool race_skip_next() const {return false;} // after present(): the next guest update is not drawn (live/race_skip.h)
    virtual void pso_gate() {}
    virtual void pso_calib(uint32_t) {}
    virtual void pso_gpnext(uint32_t) {}
    virtual bool pso_loadgate_enabled() const {return false;}
    virtual void pso_loadgate_constructed(live::LoadGateGuest) {}
    virtual bool pso_loadgate(live::LoadGateGuest) {return false;}
};

class NullBackend : public GraphicsBackend {
public:
    void create(uint32_t width, uint32_t height) override;
    void present() override;
    virtual void report() const;
    virtual void freeze_statistics();
#if CORE_CAPTURE_MODE >= 2 && defined(CORE_IMPORT_METRICS)
    std::pair<uint64_t,uint64_t> capture_window() const {
        std::lock_guard lock(stats_mutex_);
        return window_end_>window_begin_ && window_begin_?std::pair{window_first_frame_,window_last_frame_}:std::pair<uint64_t,uint64_t>{};
    }
#endif
protected:
    virtual void frame_log_header(FILE*) const {}
    virtual void frame_log_row(FILE*, uint64_t) const {}
    double race_wait_ms_ = -1; // >=0: a race schedule (live/race_skip.h) replaces the cap for this present
private:
    std::atomic<bool> frozen_{false};
    mutable std::mutex stats_mutex_;
    std::chrono::steady_clock::time_point deadline_{};
    int64_t frame_begin_ = 0, frequency_ = 0;
    uint64_t cpu_begin_ = 0;
    uint32_t present_thread_ = 0;
    unsigned pacing_hz_ = 60; // 0: unpaced (CORE_PACING_HZ=0, measurement only)
    void* timer_ = nullptr; // high-resolution waitable timer for the pacing deadline
public:
    ~NullBackend() override;
    std::vector<double> frame_ms_;
    std::vector<double> cpu_ms_;
#ifdef CORE_IMPORT_METRICS
    int64_t window_begin_ = 0, window_end_ = 0;
    // CORE_FRAME_LOG: per-frame end QPC and draw count, written as CSV by report() (spike/ETW correlation).
    std::vector<int64_t> frame_end_qpc_;
    std::vector<uint64_t> frame_draws_;
    uint64_t draws_begin_ = 0;
    uint64_t window_first_frame_ = 0, window_last_frame_ = 0;
#endif
};
std::unique_ptr<NullBackend> make_graphics_backend(const char* selection = nullptr,const std::filesystem::path& asset_root = {});
}
