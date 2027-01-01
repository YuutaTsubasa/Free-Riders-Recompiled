// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "commands.h"
#include "texture.h"
#include "scale.h"
#include "pso_phase.h"
#include "overlay.h"
#include "pacing_metrics.h"
#include "pacing_driver.h"
#include "screenshot.h"
#include "gfx_options.h"
#include <deque>
#include <filesystem>
#include <memory>
#include <optional>

namespace core::live {
struct Options {
    bool warp = false, window = true, borderless = false, vsync = true;
    Scale scale_x = 2, scale_y = 1;
    uint32_t width = 5120, height = 1440, resolution_scale = 0;
    uint32_t anisotropy = 0, shadow_scale = 0; // CORE_ANISOTROPY, CORE_SHADOW_SCALE (live/gfx_options.h)
    // CORE_MSAA: the request. The device fills in what the adapter supports (a mask of 2|4|8, for a menu) and the level
    // that runs (0 for one sample); msaa_limit masks levels off for tests.
    uint32_t msaa = 0, msaa_supported = 0, msaa_used = 0, msaa_limit = ~0u;
    uint32_t transparency_aa = 0; // CORE_TRANSPARENCY_AA: does nothing where a draw has one sample.
    bool percent_scale = false;
    // Guest logical back-buffer width (W1 widescreen): 1280, or wider for aspect_ratio=auto. Height stays 720.
    uint32_t guest_width = 1280;
    bool ui_center = false; // ui_align=center: race HUD in the centred 16:9 area (W3)
    TextureReader texture_reader;
    TextureWriter texture_writer;
    bool title_stats = false; // window-title FPS/frame statistics (core sets it from title_stats / CORE_TITLE_STATS)
    std::filesystem::path screenshot_directory = "screenshots";
    uint32_t screenshot_key = 0x2c;
    screenshot::Format screenshot_format = screenshot::Format::bmp;
    bool texture_diagnostics = false, deterministic = false;
    std::optional<uint32_t> debug;
    std::string tap;
    std::filesystem::path asset_root;
    std::optional<bool> pso_wait; // Test override; WARP and deterministic devices otherwise force wait.
    std::optional<bool> hold_partial; // Test override; otherwise CORE_LIVE_HOLD_PARTIAL, and never on deterministic devices.
    std::shared_ptr<Pso1Statistics> pso_statistics;
    std::shared_ptr<OverlaySource> overlay; // drawn on the output after the dump copy, before Present
    // S5B-P1: presented images per logic frame (0 = off, 2 = 120 Hz, 3 = 180 Hz); unset reads CORE_LIVE_INTERP.
    std::optional<uint32_t> interp;
    bool present_log = false; // keep PresentRecords for take_presents() (tap playback)
};
struct Image { uint32_t width{}, height{}; std::vector<uint8_t> bgra; };
// One presented image: kind 0 = real frame, k = blended image k (alpha k/n), 100+k = blend slot k repeating the real
// frame (fallback). time_ms is steady-clock milliseconds at Present return; render_ms is the CPU time of that image.
// ready_ms: when the image was ready to present; slot_ms: its pacing slot; arrival_ms: when its real frame's end_frame began.
// t: the blend ratio it was made with (k/n in a deterministic replay only by convention).
struct PresentRecord { uint64_t frame{}; uint32_t kind{}; double time_ms{}, render_ms{}; uint8_t reason{}; double ready_ms{}, slot_ms{}, arrival_ms{}, t{1}; };
// Dump ids of blended images (native dumps of frame F, slot k); file stem "frame-F-interpK".
constexpr uint64_t interp_dump_bit = 1ull << 62;
constexpr uint64_t interp_dump_id(uint64_t frame, uint32_t k) { return interp_dump_bit | (frame << 2) | k; }
std::string dump_stem(uint64_t id);
// All calls, construction and destruction belong to one render thread (also used by WARP fixtures).
class Device {
    struct Impl;
    std::unique_ptr<Impl> impl_;
public:
    explicit Device(const Options& options);
    ~Device();
    const Options& options() const;
    void prepare(const std::function<void(size_t,size_t,double)>& progress={});
    void pso_phase(uint32_t id,bool record_phase=true);
    void pso_record_phase(uint32_t id);
    // F4b: promote a course selection ahead of its archive (no phase, statistics or gate change).
    void pso_calib(uint32_t id);
    void pso_gpnext(uint32_t id);
    void pso_gate(const std::function<void(PsoGateStatus,double)>& progress={});
    std::optional<PsoGateStatus> pso_status();
    void pso_loadgate_end(double ms);
    void clear(const Clear& clear);
    void record(const RecordedBatch&,bool photo_paused=false);
    void record_stats(const Recording&);
    void resize(uint32_t guest_width, uint32_t guest_height);
    void output_size(uint32_t width,uint32_t height);
    void end_frame(uint64_t frame, uint32_t shown_width = 0, uint32_t shown_height = 0, bool dump = false);
    std::vector<Timing> poll();
    HANDLE completion_event();
    void drain();
    void messages();
    // Programmatic runtime switch for tests; the option takes its next value at the next frame boundary.
    void gfx_press(GfxOption);
    bool closed() const;
    bool can_repeat() const;
    Image readback(bool output);
    void readback_memory(uint32_t address,uint32_t length);
    std::vector<std::pair<uint64_t, Image>> take_dumps(bool native = false);
    // S5B-P1 interpolation controls (no-ops when interpolation is off).
    uint32_t interp_mode() const;
    void interp_enable(bool enabled); // tracking continues; blending and present pacing pause while disabled
    bool resubmitting() const;        // always false since S5B-P2 (blended images re-execute recorded GPU work)
    // S5B-P3: race bit of the frame about to end (call before end_frame). Blending needs two racing frames unless
    // CORE_LIVE_INTERP_MENUS=1; a device that is never told assumes racing (replay tools). running: the race proper
    // (live/race_state.h), the only frames adaptive interpolation measures; replay tools leave it off.
    void frame_racing(bool racing,bool running=false,bool paused=false);
    void photo_paused(bool);
    std::vector<PresentRecord> take_presents();
    // Merge these maxima even after poll() returned that frame: its real Present may have been deferred.
    std::deque<PacingFrame> take_pacing();
    // Issues a deferred (paced) real-frame Present when due; returns milliseconds until the next one (INFINITE: none).
    DWORD service();
    // What the display-time scheduler did so far (all zero without interpolation).
    PacingDriver::Counters pacing_counters() const;
    bool time_paced() const;
};
void write_png(const std::filesystem::path& path, const Image& image);
}
