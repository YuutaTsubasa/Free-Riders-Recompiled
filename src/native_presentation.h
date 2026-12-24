#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace plume {
struct RenderCommandList;
struct RenderRect;
struct RenderShader;
struct RenderTexture;
enum class RenderPrimitiveTopology;
struct RenderViewport;
}

namespace sfr {
namespace interp { struct LiveFrame; }
class NativeGraphics;
class NativeRasterState;
struct AvatarFrameTransform;
struct AvatarPose;

struct NativeClear {
    bool color = false;
    bool depth = false;
    bool stencil = false;
    std::array<float, 4> color_value{};
    float depth_value = 1.0f;
    uint8_t stencil_value = 0;
};

// The size in pixels of the primary display (the one a full-screen window
// covers), {0, 0} when it cannot be told. Used for its shape only.
std::pair<uint32_t, uint32_t> primary_display_size();

class NativePresentation {
public:
    NativePresentation(NativeGraphics& graphics, uint32_t width, uint32_t height);
    ~NativePresentation();

    NativePresentation(const NativePresentation&) = delete;
    NativePresentation& operator=(const NativePresentation&) = delete;

    [[nodiscard]] uint32_t width() const noexcept;
    [[nodiscard]] uint32_t height() const noexcept;
    // Guest coordinates stay at width()/height(); attachments and readback use
    // these physical dimensions. Window output size is independently chosen.
    [[nodiscard]] uint32_t render_width() const noexcept;
    [[nodiscard]] uint32_t render_height() const noexcept;
    [[nodiscard]] plume::RenderRect render_rectangle(const plume::RenderRect&) const;
    plume::RenderTexture& color();
    plume::RenderTexture& depth();
    void clear(const NativeClear& clear, std::span<const plume::RenderRect> rectangles = {});
    void set_raster_state(const plume::RenderViewport&, const plume::RenderRect&);
    const NativeRasterState& raster_state() const noexcept;
    // The geometry shader that flips z for draws of this topology under an
    // inverted viewport the device cannot invert (native_depth_flip.h), or
    // null where it can.
    [[nodiscard]] const plume::RenderShader* depth_flip_shader(plume::RenderPrimitiveTopology) const noexcept;
    // Where the following draws and clears go, as Unleashed and Marathon
    // Recompiled do it: key 0 is the framebuffer; any other key names one of
    // the title's own render surfaces (surface_width x surface_height guest
    // pixels), which gets a colour and depth texture of its own at the render
    // scale, made the first time it is named. The raster state and clear
    // rectangles are in a logical_width x logical_height space mapped onto the
    // whole target. The list switches to the target only when a draw or clear
    // reaches it, in the order they were asked for.
    void set_target(uint64_t key, uint32_t surface_width, uint32_t surface_height,
                    uint32_t logical_width, uint32_t logical_height);
    // The logical size the current target maps (width() x height() for the framebuffer).
    [[nodiscard]] std::pair<uint32_t, uint32_t> target_logical_size() const noexcept;
    [[nodiscard]] bool target_is_surface() const noexcept;
    // The current target's colour texture and its size in pixels.
    plume::RenderTexture& target_color();
    // Its depth texture (NativeGraphics::depth_format, also for the framebuffer).
    plume::RenderTexture& target_depth();
    // The current render surface, as an identity (null for the framebuffer).
    [[nodiscard]] const void* target_identity() const noexcept;
    // The bound surface's logical/pixel ratio when it is not the frame's (a
    // shadow map at the launcher's Shadow resolution); none otherwise.
    [[nodiscard]] std::optional<std::array<float, 2>> target_own_scale() const noexcept;
    // SFR_SHADOW_SCALE: 1, 2 or 4 times the shadow map's own size; 0 (unset)
    // follows Render Size, as before.
    static uint32_t shadow_scale();
    // Aliased resolves (Marathon Recompiled's): a resolve out of a render
    // surface leaves the surface sampled where it is instead of copying it.
    // mark_target_read records that the current surface's colour or depth is
    // now laid out for sampling; before a draw or clear next writes to that
    // surface, before_surface_write runs (with the surface's identity) to copy
    // what was resolved out of it, and the surface is made writable again.
    void mark_target_read(bool color, bool depth);
    void set_before_surface_write(std::function<void(const void* surface)> callback);
    // From before_surface_write during a clear: what the clear overwrites in
    // all of the current surface (1 colour, 2 depth and stencil), or 0.
    [[nodiscard]] uint8_t write_replaces() const noexcept;
    // Gives the current surface a fresh colour or depth texture (a spare not
    // in_use, made when there is none), keeping the one it had alive for the
    // resolves that sample it: no copy, where the next write replaces all of
    // it. False when no spare is free.
    bool replace_target_attachment(bool depth, const std::function<bool(const plume::RenderTexture*)>& in_use);
    // A draw into the current surface tests or writes its stencil.
    void note_stencil_use() noexcept;
    // What the first record of a draw does, done before the draw looks up
    // its textures: a draw back into a surface it has just resolved out of
    // then samples the copy rather than the surface it writes.
    void prepare_surface_write();
    // Records made between these (a resolve's own barriers and copies) do
    // not write the current surface, so they leave its resolves aliased.
    // SFR_GPU_TIMING=2, from inside a record: a resolve's copy starts here
    // (copy names it; empty: by the target bound), or the current target's
    // next render pass does (null).
    void mark_gpu_pass(const char* copy);
    void begin_non_writing_records() noexcept;
    void end_non_writing_records() noexcept;
    [[nodiscard]] std::pair<uint32_t, uint32_t> target_size() const noexcept;
    // SFR_PASS_TRACE=<present>: that present's draws, clears and resolves,
    // one PASS_TRACE line each, to see which pass reads what (Issue #176).
    // pass_trace_frame is told each present's number.
    [[nodiscard]] static bool pass_trace_active() noexcept;
    static void pass_trace_frame(uint32_t present) noexcept;
    // "fb", or the current surface's pixel size and identity.
    [[nodiscard]] std::string target_trace_name() const;
    // Tightly packed BGRA at render_width() x render_height().
    [[nodiscard]] std::vector<uint8_t> readback_color();
    // A screenshot (screenshot.h) without waiting for the GPU: the next
    // present copies its frame into a readback buffer in the frame's own
    // list, and a few presents later, once that list is long done, `done`
    // gets the pixels on a thread of its own (it may encode and write there).
    // The touch controls, readouts and notices are drawn over the frame when
    // it is shown, so they are not in it. A request made while one waits for
    // its present replaces it.
    struct CapturedFrame {
        std::vector<uint8_t> bgra;  // tightly packed, rows from the top
        uint32_t width = 0, height = 0;
        // What of it the window shows (presented_area in render pixels, and
        // presented_aspect): screenshot::shown_picture.
        uint32_t area_width = 0, area_height = 0;
        float shape = 0.0f;
    };
    void request_capture(std::function<void(CapturedFrame&&)> done);
    // Presents the framebuffer. When the frame only drew into the top-left
    // area (a title rendering at a back buffer smaller than the framebuffer),
    // that area is stretched to the window, as a console's scaler does; zero
    // presents the whole framebuffer.
    // display_aspect > 0 shows the part in a centered area of that shape (ultrawide
    // windows keep 16:9 content 16:9) instead of filling the framebuffer's shape.
    void present(uint32_t area_width = 0, uint32_t area_height = 0, float display_aspect = 0.0f);
    // The render thread submits and shows a present while the caller goes on
    // (SFR_PRESENT_THREAD). This waits until it has: needed before anything
    // that counts on the last present being in the GPU's queue, such as
    // NativeGraphics::wait_idle.
    void wait_for_present();
    // SFR_INTERP_PACING=1 (pacing_probe.h): whether the frame about to be
    // presented is the race proper. Called before present.
    void note_race_frame(bool racing);
    // Whether anything reads the race flag (the pacing probe,
    // SFR_INTERP_REPLAY, SFR_INTERP_KEEP).
    static bool wants_race_frames();
    // SFR_INTERP_KEEP (docs/frame-interpolation.md, step 6): race frames'
    // lists are kept to be run again after they are shown, so the renderer
    // keeps three upload rings and holds released texture slots one frame
    // longer.
    static bool keeps_frames();
    // SFR_INTERP_BLEND (step 7): the frame being drawn, whose draws the
    // renderer notes for the kept frame's blended runs (frame_blend_live.h);
    // null when blending is off. The caller's thread draws into it.
    interp::LiveFrame* blend_frame();
    // While set, a frame that does not fill the window is shown in its bottom
    // right corner instead of centered: the plain race loading screen (Issue
    // #365) is black but for Now Loading, which then sits in the window's
    // corner on an ultrawide window too.
    void set_corner_anchor(bool anchored) noexcept;
    // Whether a window narrower than a wide frame shows the frame's middle
    // (aspect_settings.h visible_width) instead of all of it with black above
    // and below: the frame's width follows a shape (aspect::follows_shape).
    void set_crop_to_window(bool crop) noexcept;
    // The logical width of the part of the frame the last present showed of
    // a whole frame (visible_width), or the framebuffer's width: the race
    // HUD's edges follow it.
    [[nodiscard]] uint32_t shown_width() const noexcept;
    void prepare_player_model();
    // The model loads on its own thread; this waits for it and builds it
    // (for callers that need it drawn at once, such as the tests).
    void wait_for_player_model();
    // Draw at the character pass using the title's current viewport/scissor.
    // Later title draws (including HUD) retain their original ordering.
    void draw_player_model(const AvatarFrameTransform& frame);
    std::optional<std::array<float, 16>> avatar_hand_transform(const AvatarPose&, uint32_t bone) const;
    // The area the last present stretched, or the framebuffer size.
    [[nodiscard]] std::pair<uint32_t, uint32_t> presented_area() const noexcept;
    // The shape the last present gave that area (width / height), or 0 when
    // it kept the area's own.
    [[nodiscard]] float presented_aspect() const noexcept;
    // Records commands against the color/depth framebuffer with the current
    // viewport and scissor into the frame's open command list.
    void record(const std::function<void(plume::RenderCommandList&)>& body);
    // Like record(), but the commands are made by a render thread while the
    // caller goes on. body is copied into a queue slot, so it must be
    // trivially copyable and capture values, never references to the caller's
    // locals; it is called as body(list, generation) with the list_generation
    // the caller saw. Clears are queued the same way. Everything else that
    // touches the command list (record, present, flush, ...) first waits for
    // the queue to empty, so the commands still land in the order they were
    // asked for. SFR_RENDER_THREAD=0
    // runs them on the calling thread, straight away.
    static constexpr size_t record_payload_bytes = 256;
    template <class Body>
    void record_async(const Body& body) {
        static_assert(std::is_trivially_copyable_v<Body> && sizeof(Body) <= record_payload_bytes && alignof(Body) <= 16,
                      "an asynchronous record body is copied into a fixed-size queue slot");
        record_async_raw([](const void* payload, plume::RenderCommandList& list, uint64_t generation) {
            (*static_cast<const Body*>(payload))(list, generation);
        }, &body, sizeof(Body));
    }
    // Changes when a list begins or a custom pass invalidates guest bindings.
    uint64_t list_generation() const;
    // Submits the recorded draws and clears and waits for them (and for a
    // frame still in flight), then runs the after_flush callbacks with
    // complete set (resource recycling).
    void flush();
    // Runs waits for unfinished GPU work, process-wide (one presentation).
    // Already-signaled fences are consumed without invoking this wrapper.
    // The default just waits; the diagnostic releases the guest execution
    // permit around it, so a guest worker can run while the frame renders
    // instead of queueing behind a thread that is only waiting
    // (docs/performance.md). While a wait is in flight, recording from any
    // thread is refused rather than corrupting the submitted list.
    static void set_gpu_wait(std::function<void(const std::function<void()>&)> wait);
    // Submit independent uploads on the same queue before recorded draws.
    // Also called by an empty flush, so pending copies cannot outlive teardown.
    void before_submit(std::function<void()> callback);
    // The render size follows a resized window (SFR_RENDER_SIZE, Issue #365):
    // once its new size has settled, a present makes the framebuffer and the
    // render surfaces again at the new scale (render_width() and
    // render_height() change; width() and height() do not). This runs first,
    // when nothing in flight uses the old ones, so that what samples them
    // (the renderer's views of the surfaces) lets go of them before they go.
    void set_before_rescale(std::function<void()> callback);
    void clear_before_submit();
    // Runs after each submission. complete: every submitted command has
    // finished. Otherwise a present submitted the frame without waiting for
    // it (the GPU runs a frame behind); the frame before it has finished.
    void after_flush(std::function<void(bool complete)> callback);
    void clear_after_flush();
    void pump_events();
    bool preparation_progress(size_t completed, size_t total, bool cancelling = false);
    void finish_preparation();
    [[nodiscard]] bool close_requested() const noexcept;
    [[nodiscard]] void* window_handle() const noexcept;

private:
    using RecordFunction = void (*)(const void* payload, plume::RenderCommandList&, uint64_t generation);
    void record_async_raw(RecordFunction function, const void* payload, size_t bytes);
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
