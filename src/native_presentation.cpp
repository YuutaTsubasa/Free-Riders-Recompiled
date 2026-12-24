#include "avatar_transform.h"
#include "avatar_notice.h"
#include "native_presentation.h"
#include "render_scale.h"
#include "window_resize.h"
#include "aspect_settings.h"
#include "consecutive_failures.h"
#include <unordered_set>
#include <functional>

#include "native_graphics.h"
#include "host_core_plan.h"
#include "host_thread_stats.h"
#include "performance_hint.h"
#include "native_raster_state.h"
#include "native_depth_flip.h"
#include "gltf_model.h"
#include "plain_race_loading.h"
#include "touch_controls.h"
#include "fps_readout.h"
#include "screen_overlay_renderer.h"
#include "control_prompts.h"
#include <chrono>
#include "title_stats.h"
#include "frame_keep.h"
#include "frame_blend_live.h"
#include "screenshot.h"
#include <filesystem>
#include <fstream>
#ifdef _WIN32
#include "plume_d3d11.h"
#include "plume_d3d12.h"
#endif
#include "plume_vulkan.h"
#include "plume_render_interface.h"
#include "plume_render_interface_builders.h"

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>
#pragma comment(lib, "dwmapi.lib")
#else
#include <SDL.h>
#if defined(__ANDROID__) || defined(__APPLE__)
#include <SDL_syswm.h>
#endif
#ifdef __APPLE__
#include <SDL_metal.h>
#endif
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <vector>
#include <stdexcept>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <condition_variable>
#include <future>
#include <memory>
#include <exception>
#include <mutex>
#include <unordered_map>
#include <optional>
#include <stdexcept>
#include <thread>
#include <utility>
#include <string>
#include <string_view>
#include <iostream>

// The blit shaders, compiled at build time (CMakeLists.txt, sfr_embed_shader).
#include "blit_vs_dxil.h"
#include "model_vs_dxil.h"
#include "model_ps_dxil.h"
#include "blit_ps_dxil.h"
#include "blit_vs_spirv.h"
#include "blit_ps_spirv.h"
#include "model_vs_spirv.h"
#include "model_ps_spirv.h"
#ifdef _WIN32
// Inverted viewport depth where D3D12 cannot do it (native_depth_flip.h).
#include "depth_flip_point_gs_dxil.h"
#include "depth_flip_line_gs_dxil.h"
#include "depth_flip_triangle_gs_dxil.h"
// Direct3D 11's (shader model 5.0, Issue #359).
#include "blit_vs_dxbc.h"
#include "blit_ps_dxbc.h"
#include "model_vs_dxbc.h"
#include "model_ps_dxbc.h"
#include "depth_flip_point_gs_dxbc.h"
#include "depth_flip_line_gs_dxbc.h"
#include "depth_flip_triangle_gs_dxbc.h"
#endif
#include "pacing_probe.h"

namespace {
#ifdef _WIN32
constexpr wchar_t window_class_name[] = L"SonicFreeRidersNativePresentation";

// Borderless full screen over the window's monitor, and back to the window
// it was (Alt+Enter toggles, SFR_FULLSCREEN=1 starts in it).
constexpr DWORD windowed_style = WS_OVERLAPPEDWINDOW;
void set_fullscreen(HWND window, bool fullscreen) {
    static WINDOWPLACEMENT windowed{sizeof(WINDOWPLACEMENT)};
    const bool now = (GetWindowLongW(window, GWL_STYLE) & WS_POPUP) != 0;
    if (now == fullscreen) return;
    if (fullscreen) {
        GetWindowPlacement(window, &windowed);
        MONITORINFO monitor{sizeof(monitor)};
        GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY), &monitor);
        SetWindowLongW(window, GWL_STYLE, WS_POPUP | WS_VISIBLE);
        const RECT& r = monitor.rcMonitor;
        SetWindowPos(window, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top,
                     SWP_FRAMECHANGED | SWP_NOOWNERZORDER);
    } else {
        SetWindowLongW(window, GWL_STYLE, windowed_style | WS_VISIBLE);
        SetWindowPlacement(window, &windowed);
        SetWindowPos(window, nullptr, 0, 0, 0, 0,
                     SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER);
    }
}

// Asks the window's own thread to destroy it (DestroyWindow works only there).
constexpr UINT destroy_window_message = WM_APP + 1;
constexpr UINT_PTR close_timer = 1;
// SFR_TEST_WINDOW_RESIZE (window_resize.h), done on the window's own thread:
// full screen on (wparam 1) or off, and a client area of wparam x lparam.
constexpr UINT test_fullscreen_message = WM_APP + 2;
constexpr UINT test_size_message = WM_APP + 3;
// The player is dragging the window's edge (or moving it): a new render size
// waits for the drag to end (window_resize::Settle). One game window a process.
std::atomic<bool> window_sizing{false};

LRESULT CALLBACK presentation_window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == destroy_window_message) {
        DestroyWindow(window);
        return 0;
    }
    if (message == WM_DESTROY) PostQuitMessage(0);  // ends its thread's loop
    if (message == WM_SYSKEYDOWN && wparam == VK_RETURN && (lparam & (LPARAM(1) << 29))) {
        set_fullscreen(window, !(GetWindowLongW(window, GWL_STYLE) & WS_POPUP));
        return 0;
    }
    if (message == WM_SYSCHAR && wparam == VK_RETURN) return 0;  // no beep for Alt+Enter
    if (message == WM_ENTERSIZEMOVE) window_sizing.store(true, std::memory_order_relaxed);
    if (message == WM_EXITSIZEMOVE) window_sizing.store(false, std::memory_order_relaxed);
    if (message == test_fullscreen_message) {
        set_fullscreen(window, wparam != 0);
        return 0;
    }
    if (message == test_size_message) {
        RECT bounds{0, 0, LONG(wparam), LONG(lparam)};
        AdjustWindowRectExForDpi(&bounds, DWORD(GetWindowLongW(window, GWL_STYLE)), FALSE,
                                 DWORD(GetWindowLongW(window, GWL_EXSTYLE)), GetDpiForWindow(window));
        SetWindowPos(window, nullptr, 0, 0, bounds.right - bounds.left, bounds.bottom - bounds.top,
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
        return 0;
    }
    // The mouse moved over the game is the Kinect hand cursor (Issue #217).
    if (message == WM_MOUSEMOVE) {
        RECT client{};
        if (GetClientRect(window, &client) && client.right > 0 && client.bottom > 0)
            if (const auto at = sfr::pointer_from_window(float(GET_X_LPARAM(lparam)) / float(client.right),
                                                    float(GET_Y_LPARAM(lparam)) / float(client.bottom)))
                sfr::publish_pointer((*at)[0], (*at)[1]);
    }
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lparam);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    if (message == WM_CLOSE) {
        if (auto* requested = reinterpret_cast<std::atomic<bool>*>(GetWindowLongPtrW(window, GWLP_USERDATA)))
            requested->store(true);
        // The game ends at its next frame. One that never comes (the game
        // stuck) would leave the player a window that answers but will not
        // close, and, answering, Windows no longer offers to end it: so a
        // close still waiting after five seconds ends the process.
        SetTimer(window, close_timer, 5000, nullptr);
        return 0;
    }
    if (message == WM_TIMER && wparam == close_timer) {
        TerminateProcess(GetCurrentProcess(), 0);
        return 0;
    }
    if (message == WM_GETMINMAXINFO) {
        auto* limits = reinterpret_cast<MINMAXINFO*>(lparam);
        limits->ptMinTrackSize = POINT{1, 1};
        return 0;
    }
    if (message == WM_NCDESTROY)
        SetWindowLongPtrW(window, GWLP_USERDATA, 0);
    return DefWindowProcW(window, message, wparam, lparam);
}

void ensure_window_class() {
    static std::once_flag once;
    static DWORD error = ERROR_SUCCESS;
    std::call_once(once, [] {
        // Window sizes are real pixels, not ones Windows scales up blurred.
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        WNDCLASSEXW descriptor{};
        descriptor.cbSize = sizeof(descriptor);
        descriptor.lpfnWndProc = presentation_window_proc;
        descriptor.hInstance = GetModuleHandleW(nullptr);
        descriptor.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        descriptor.lpszClassName = window_class_name;
        if (!RegisterClassExW(&descriptor)) error = GetLastError();
    });
    if (error != ERROR_SUCCESS && error != ERROR_CLASS_ALREADY_EXISTS)
        throw std::runtime_error("failed to register the native presentation window class");
}

// The game's window, made by and living on its own thread, which does
// nothing but handle its messages. The game draws and presents into it from
// its own thread as before. Pumped from the presents instead, the window
// stopped answering whenever a frame took long (a shader translated, a load,
// a wait): its title bar did not bring it to the front, and Alt+Enter and
// Alt+F4 did nothing; Windows marked it as not responding.
class WindowThread {
public:
    WindowThread(DWORD style, int width, int height, std::atomic<bool>* close_requested) {
        std::promise<HWND> made;
        auto window = made.get_future();
        thread_ = std::thread([&made, style, width, height, close_requested] {
            HWND created = CreateWindowExW(0, window_class_name, L"Sonic Free Riders", style, CW_USEDEFAULT,
                                           CW_USEDEFAULT, width, height, nullptr, nullptr, GetModuleHandleW(nullptr),
                                           close_requested);
            made.set_value(created);
            if (!created) return;
            MSG message{};
            while (GetMessageW(&message, nullptr, 0, 0) > 0) {
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
        });
        window_ = window.get();
    }
    ~WindowThread() {
        if (window_) PostMessageW(window_, destroy_window_message, 0, 0);
        if (thread_.joinable()) thread_.join();
    }
    WindowThread(const WindowThread&) = delete;
    WindowThread& operator=(const WindowThread&) = delete;
    HWND window() const { return window_; }

private:
    std::thread thread_;
    HWND window_ = nullptr;
};
#else
// Borderless full screen on the window's display (Alt+Enter toggles).
void set_fullscreen(SDL_Window* window, bool fullscreen) {
    SDL_SetWindowFullscreen(window, fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
}
#endif

// A VkResult as game.log shows it: its name when it is one a swap chain
// returns, and its number.
std::string vk_result_text(VkResult result) {
    const char* name = "VkResult";
    switch (result) {
    case VK_SUCCESS: name = "VK_SUCCESS"; break;
    case VK_NOT_READY: name = "VK_NOT_READY"; break;
    case VK_TIMEOUT: name = "VK_TIMEOUT"; break;
    case VK_SUBOPTIMAL_KHR: name = "VK_SUBOPTIMAL_KHR"; break;
    case VK_ERROR_OUT_OF_DATE_KHR: name = "VK_ERROR_OUT_OF_DATE_KHR"; break;
    case VK_ERROR_SURFACE_LOST_KHR: name = "VK_ERROR_SURFACE_LOST_KHR"; break;
    case VK_ERROR_DEVICE_LOST: name = "VK_ERROR_DEVICE_LOST"; break;
    case VK_ERROR_OUT_OF_HOST_MEMORY: name = "VK_ERROR_OUT_OF_HOST_MEMORY"; break;
    case VK_ERROR_OUT_OF_DEVICE_MEMORY: name = "VK_ERROR_OUT_OF_DEVICE_MEMORY"; break;
    case VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT: name = "VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT"; break;
    case VK_ERROR_UNKNOWN: name = "VK_ERROR_UNKNOWN"; break;
    default: break;
    }
    return std::string(name) + '(' + std::to_string(int(result)) + ')';
}

std::string with_result(const char* message, const std::string& result) {
    return result.empty() ? std::string(message) : std::string(message) + ": " + result;
}

[[noreturn]] void unavailable(const char* object) {
    throw std::runtime_error(std::string("failed to create native presentation ") + object);
}
}

namespace sfr {
namespace {
// The blit draws into the swap chain: Android surfaces are RGBA, desktop ones BGRA.
#ifdef __ANDROID__
constexpr auto swap_chain_format = plume::RenderFormat::R8G8B8A8_UNORM;
#else
constexpr auto swap_chain_format = plume::RenderFormat::B8G8R8A8_UNORM;
#endif
}
struct NativePresentation::Impl {
    NativeGraphics* graphics = nullptr;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t render_width = 0;
    uint32_t render_height = 0;
    plume::RenderRect render_rectangle(const plume::RenderRect& rect) const {
        // Round shared endpoints identically: neighboring player scissors and
        // clears must neither overlap nor leave a seam at fractional scales.
        const auto coordinate = [](int32_t value, uint32_t render, uint32_t logical) {
            return int32_t((uint64_t(value) * render + logical / 2) / logical);
        };
        return {coordinate(rect.left, render_width, width), coordinate(rect.top, render_height, height),
                coordinate(rect.right, render_width, width), coordinate(rect.bottom, render_height, height)};
    }
    // One of the title's own render surfaces (NativePresentation::set_target).
    struct SurfaceTarget {
        uint32_t width = 0, height = 0;  // pixels
        // A shadow map at the launcher's Shadow resolution (SFR_SHADOW_SCALE):
        // its own logical/pixel ratio, not the frame's (target_own_scale).
        bool own_scale = false;
        std::array<float, 2> own_ratio{1, 1};
        std::unique_ptr<plume::RenderTexture> color, depth;
        // Asking side: textures a clear swapped out (replace_target_attachment)
        // and a framebuffer for each pairing of colour and depth used. Every
        // texture is declared before every framebuffer, so the framebuffers
        // (which hold views of them) are destroyed first: after a swap the
        // first framebuffer's textures may be among the spares.
        std::vector<std::unique_ptr<plume::RenderTexture>> spare_color, spare_depth;
        std::unique_ptr<plume::RenderFramebuffer> framebuffer;
        // What framebuffer holds, fixed at creation: the recording side's
        // first use reads these, as color and depth may be swapped by then.
        plume::RenderTexture* first_color = nullptr;
        plume::RenderTexture* first_depth = nullptr;
        std::map<std::pair<const plume::RenderTexture*, const plume::RenderTexture*>,
                 std::unique_ptr<plume::RenderFramebuffer>> framebuffers;
        // Recording side: the framebuffer of what is attached now.
        plume::RenderFramebuffer* recording_framebuffer = nullptr;
        // Asking side: a draw or clear has used the stencil since creation
        // (until then it holds the zeros it started with).
        bool stencil_used = false;
        bool prepared = false;  // recording side: its first barriers are in a list
        // Asking side: colour (1) and depth (2) laid out for sampling.
        uint8_t reading = 0;
        uint16_t pass_category = 0;  // SFR_GPU_TIMING=2
    };
    std::function<void(const void*)> before_surface_write;
    // Asking side, before a draw or clear records into the current target:
    // copies out what was resolved from it and makes it writable again. The
    // copies are queued in order, ahead of the write.
    uint32_t non_writing = 0;
    // Asking side, during a clear: what it overwrites in all of the current
    // target (1 colour, 2 depth and stencil), so a resolve aliased to that
    // part needs no copy (replace_target_attachment).
    uint8_t write_replaces = 0;
    // SFR_DEFER_CLEARS (on unless 0, Issue #176): a clear of the whole
    // framebuffer waits for the framebuffer's next use. A race frame clears it
    // first and then draws its shadows into a surface of their own: recorded
    // at once, that clear was a render pass of its own that a tiling GPU
    // (Mali) wrote out to memory in full, only for the scene's pass to read it
    // all back. Waiting, it is the scene pass's first clear, and with
    // SFR_CLEAR_LOAD_OPS that pass's load operation.
    static bool defer_clears() {
        static const bool on = [] {
            const char* t = std::getenv("SFR_DEFER_CLEARS");
            const bool enabled = !t || *t != '0';
            std::cerr << "NATIVE_DEFER_CLEARS enabled=" << enabled << '\n';
            return enabled;
        }();
        return on;
    }
    std::optional<NativeClear> deferred_clear;
    // Asking side: records the waiting clear into the framebuffer, ahead of
    // whatever uses the framebuffer next.
    void emit_deferred_clear() {
        if (!deferred_clear) return;
        const NativeClear clear = *deferred_clear;
        deferred_clear.reset();
        SurfaceTarget* const current = target;
        target = nullptr;
        enqueue_clear(clear, {});
        target = current;
    }
    // Asking side: a clear of the current target, queued in order like a
    // draw, so the title's thread does not wait for the draws before it.
    // No rectangles: all of the target.
    void enqueue_clear(const NativeClear& clear, std::span<const plume::RenderRect> rectangles) {
        struct Clear {
            NativeClear clear;
            uint32_t count = 0;
            std::array<plume::RenderRect, 12> rectangles;
            void operator()(plume::RenderCommandList& list, uint64_t) const {
                const auto* const rects = count ? rectangles.data() : nullptr;
                if (clear.color) {
                    const auto& c = clear.color_value;
                    list.clearColor(0, plume::RenderColor(c[0], c[1], c[2], c[3]), rects, count);
                }
                if (clear.depth || clear.stencil)
                    list.clearDepthStencil(clear.depth, clear.stencil, clear.depth_value, clear.stencil_value, rects, count);
            }
        };
        do {  // more rectangles than a queue slot holds take several
            Clear body{};
            body.clear = clear;
            body.count = uint32_t((std::min)(rectangles.size(), body.rectangles.size()));
            std::copy_n(rectangles.begin(), body.count, body.rectangles.begin());
            rectangles = rectangles.subspan(body.count);
            enqueue_body(body);
        } while (!rectangles.empty());
    }
    void prepare_write() {
        if (non_writing || !target || !target->reading) return;
        SurfaceTarget* const surface = target;
        const uint8_t reading = surface->reading;
        surface->reading = 0;
        if (before_surface_write) before_surface_write(surface);
        struct Writable {
            plume::RenderTexture* color; plume::RenderTexture* depth; Impl* impl;
            void operator()(plume::RenderCommandList& list, uint64_t) const {
                std::array<plume::RenderTextureBarrier, 2> barriers{};
                uint32_t count = 0;
                if (color) barriers[count++] = plume::RenderTextureBarrier(color, plume::RenderTextureLayout::COLOR_WRITE);
                if (depth) barriers[count++] = plume::RenderTextureBarrier(depth, plume::RenderTextureLayout::DEPTH_WRITE);
                list.barriers(plume::RenderBarrierStage::GRAPHICS, barriers.data(), count);
                if (gpu_pass_timing()) impl->mark_pass(impl->bound_category());
            }
        };
        const Writable writable{(reading & 1) ? surface->color.get() : nullptr, (reading & 2) ? surface->depth.get() : nullptr, this};
        enqueue_body(writable);
    }
    template <class Body> void enqueue_body(const Body& body) {
        static_assert(std::is_trivially_copyable_v<Body> && sizeof(Body) <= NativePresentation::record_payload_bytes &&
                      alignof(Body) <= 16, "copied into a fixed-size queue slot");
        enqueue([](const void* payload, plume::RenderCommandList& list, uint64_t generation) {
            (*static_cast<const Body*>(payload))(list, generation);
        }, &body, sizeof(Body));
    }
    std::unordered_map<uint64_t, std::unique_ptr<SurfaceTarget>> surfaces;
    // Asking side: where the next draw or clear goes (null: the framebuffer),
    // and the logical size mapped onto all of it.
    SurfaceTarget* target = nullptr;
    uint32_t target_logical_width = 0, target_logical_height = 0;
    // Recording side: the framebuffer set on the open list.
    SurfaceTarget* bound = nullptr;
    void bind(SurfaceTarget* next) {
        if (next == bound) return;
        if (next) {
            if (!next->prepared) {
                const std::array<plume::RenderTextureBarrier, 2> barriers{
                    plume::RenderTextureBarrier(next->first_color, plume::RenderTextureLayout::COLOR_WRITE),
                    plume::RenderTextureBarrier(next->first_depth, plume::RenderTextureLayout::DEPTH_WRITE)};
                command_list->barriers(plume::RenderBarrierStage::GRAPHICS, barriers.data(), uint32_t(barriers.size()));
                next->recording_framebuffer = next->framebuffer.get();
                command_list->setFramebuffer(next->recording_framebuffer);
                // A new surface's depth holds nothing until the title clears it;
                // start it at the far plane rather than undefined bytes.
                command_list->clearDepthStencil(true, true, 1.0f, 0);
                next->prepared = true;
            }
            command_list->setFramebuffer(next->recording_framebuffer);
        } else {
            command_list->setFramebuffer(framebuffer.get());
        }
        bound = next;
        if (gpu_pass_timing()) mark_pass(bound_category());
    }
    // A logical rectangle on the current target, in its pixels.
    plume::RenderRect target_rectangle(const plume::RenderRect& rect) const {
        if (!target) return render_rectangle(rect);
        const auto coordinate = [](int32_t value, uint32_t pixels, uint32_t logical) {
            const int64_t mapped = (int64_t(value) * pixels + logical / 2) / logical;
            return int32_t(std::clamp<int64_t>(mapped, 0, pixels));
        };
        return {coordinate(rect.left, target->width, target_logical_width),
                coordinate(rect.top, target->height, target_logical_height),
                coordinate(rect.right, target->width, target_logical_width),
                coordinate(rect.bottom, target->height, target_logical_height)};
    }
    // The title's viewport and scissor at the render resolution.
    void scaled_raster(plume::RenderViewport& viewport, plume::RenderRect& scissor) const {
        viewport = raster_state->device_viewport();
        const float x = target ? float(target->width) / target_logical_width : float(render_width) / width;
        const float y = target ? float(target->height) / target_logical_height : float(render_height) / height;
        viewport.x *= x; viewport.width *= x;
        viewport.y *= y; viewport.height *= y;
        scissor = target_rectangle(raster_state->scissor());
    }
    void apply_raster() {
        plume::RenderViewport viewport;
        plume::RenderRect scissor;
        scaled_raster(viewport, scissor);
        command_list->setViewports(viewport);
        command_list->setScissors(scissor);
    }
#ifdef _WIN32
    std::unique_ptr<WindowThread> window_thread;
    HWND window = nullptr;  // window_thread's
#else
    SDL_Window* window = nullptr;  // NativeGraphics owns it
#endif
    std::atomic<bool> close_requested{false};  // set from the window's thread too
    bool shown = false;
    bool start_fullscreen = false;
    // SDL's Wayland driver (video_driver.h): the window is shown before its
    // first frame there (present).
    bool wayland = false;
    bool ready = false;
    std::unique_ptr<NativeRasterState> raster_state;
    // Made only where the device cannot invert viewport depth: points, lines, triangles.
    std::array<std::unique_ptr<plume::RenderShader>, 3> depth_flip_shaders;
    std::unique_ptr<plume::RenderSwapChain> swap_chain;
    std::unique_ptr<plume::RenderTexture> color;
    std::unique_ptr<plume::RenderTexture> depth;
    std::unique_ptr<plume::RenderFramebuffer> framebuffer;
    std::unique_ptr<plume::RenderCommandList> command_list;
    std::unique_ptr<plume::RenderCommandFence> fence;
    // A present submits its frame and returns while the GPU renders it: the
    // next frame records into the spare list, and waits for the frame in
    // flight only when it is submitted itself (SFR_GPU_PIPELINE=0: present
    // waits for its frame, as every flush does).
    std::unique_ptr<plume::RenderCommandList> spare_list;
    std::unique_ptr<plume::RenderCommandFence> spare_fence;
    bool spare_in_flight = false;
    // Screenshots (request_capture). The wanted one is taken by the present
    // that records it; in flight until `presents` has moved far enough past
    // it that its list (and any run of it again, SFR_INTERP_KEEP) is done;
    // then read and handed on by the capture thread. Buffers it is done with
    // are let go on the guest's thread.
    struct Capture {
        std::unique_ptr<plume::RenderBuffer> buffer;
        uint64_t offset = 0, row_pitch = 0;
        uint64_t present = 0;
        NativePresentation::CapturedFrame frame;
        std::function<void(NativePresentation::CapturedFrame&&)> done;
    };
    std::mutex capture_mutex;
    std::function<void(NativePresentation::CapturedFrame&&)> capture_wanted;
    std::vector<Capture> captures_in_flight, captures_ready, captures_retired;
    std::atomic<uint64_t> capture_presents{0};
    std::condition_variable capture_wake;
    bool capture_stop = false;
    std::thread capture_thread;
    void record_capture();
    void hand_on_captures();
    void capture_loop();
    void stop_captures() {
        {
            std::lock_guard lock(capture_mutex);
            capture_stop = true;
        }
        capture_wake.notify_all();
        if (capture_thread.joinable()) capture_thread.join();
        captures_in_flight.clear();
        captures_ready.clear();
        captures_retired.clear();
    }
    static bool pipelined() {
        static const bool enabled = [] {
            const char* const text = std::getenv("SFR_GPU_PIPELINE");
            return !text || *text != '0';
        }();
        return enabled;
    }
    // Stretching present: one pipeline sampling the framebuffer into the
    // acquired swap-chain texture, built the first time it is needed.
    std::unique_ptr<plume::RenderShader> blit_vertex, blit_pixel;
    std::unique_ptr<plume::RenderPipelineLayout> blit_layout;
    std::unique_ptr<plume::RenderPipeline> blit_pipeline;
    // The player's own model, drawn over the frame while they race as the
    // Avatar (SFR_AVATAR_MODEL). Topology is static; posed vertices alternate
    // between two buffers while the preceding frame is on the GPU.
    std::optional<sfr::GltfModel> model;
    std::unique_ptr<plume::RenderShader> model_vertex, model_pixel;
    std::unique_ptr<plume::RenderPipelineLayout> model_layout;
    std::unique_ptr<plume::RenderPipeline> model_pipeline, model_double_sided_pipeline;
    std::unique_ptr<plume::RenderPipeline> model_reverse_pipeline, model_reverse_double_sided_pipeline;
    // One upload buffer per draw, recycled only after the preceding frame's
    // submission has completed. Both split-screen views can draw both riders.
    // (Three while frames are kept, SFR_INTERP_KEEP: a kept frame runs again
    // while the frame after the next one is recorded.)
    std::array<std::vector<std::unique_ptr<plume::RenderBuffer>>, 3> model_vertices;
    uint64_t model_present = ~uint64_t(0);
    size_t model_draw_index = 0;
    std::array<std::unique_ptr<plume::RenderBuffer>, 2> model_indices;
    uint32_t model_vertex_slot = 0;
    bool model_animation_enabled = true;
    bool model_mirrored = false;
    // Each part's slice of the index buffer, the picture its material paints
    // it with and the colour that picture is multiplied by: one draw a part,
    // so a face is not the colour of a sleeve.
    struct ModelPart {
        uint32_t first = 0, count = 0, picture = 0;
        float colour[4] = {1, 1, 1, 1};
        float cutoff = 0;
        bool double_sided = false, unlit = false;
    };
    std::vector<ModelPart> model_parts;
    // The model's pictures, and last of them a single white pixel for the
    // parts that have none, so that one pipeline draws both.
    std::vector<std::unique_ptr<plume::RenderTexture>> model_pictures;
    std::vector<std::unique_ptr<plume::RenderTextureView>> model_picture_views;
    std::vector<std::unique_ptr<plume::RenderDescriptorSet>> model_picture_sets;
    std::unique_ptr<plume::RenderDescriptorSet> model_sampler;
    std::unique_ptr<plume::RenderSampler> model_sampler_object;
    uint32_t model_index_count = 0;
    bool model_tried = false;
    // The model is read and decoded on its own thread -- a VRM can take many
    // seconds -- and uploaded here once it is ready. While it loads, the
    // presented frame says so (model_overlay: thousandths done, or ~0u).
    std::future<std::optional<sfr::GltfModel>> model_loading;
    std::shared_ptr<sfr::GltfLoadProgress> model_progress;
    std::shared_ptr<std::string> model_error;
    std::chrono::steady_clock::time_point model_started;
    std::atomic<uint32_t> model_overlay{~0u};
    // A local Avatar drawn with no model to draw (avatar_notice.h): written
    // as the Avatar is drawn, read as the frame is presented.
    sfr::AvatarNotice avatar_notice;
    std::mutex avatar_notice_lock;
    void avatar_drawn_bare(sfr::AvatarNotice::Reason reason) {
        const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        std::lock_guard lock(avatar_notice_lock);
        avatar_notice.drawn(now, reason);
    }
    void build_model();
    void draw_model(const AvatarFrameTransform& frame);
    // The last blit's viewport (x, y, width, height) and window size, for touches.
    std::array<float, 6> touch_view{};
    // An acquire refused (VK_ERROR_OUT_OF_DATE_KHR: on Linux the window
    // manager is still sizing a full-screen window): the swap chain is made
    // again and the frame skipped, a few times in a row before giving up.
    bool resize_swap_chain = false;
    uint32_t acquire_failures = 0;
    // A present refused (VK_ERROR_OUT_OF_DATE_KHR, and on MoltenVK also
    // VK_SUBOPTIMAL_KHR: the layer is no longer the swap chain's size): the
    // swap chain is made again next frame, a few times in a row before giving up.
    uint32_t present_failures = 0;
    // A resize refused while the window is dragged: tried again next frame.
    uint32_t resize_failures = 0;
    // MoltenVK still shows an image it calls suboptimal (scaled into the
    // layer). When a swap chain made again does not help, the game goes on
    // with it instead of closing (Issue #191); a normal present ends this.
    bool suboptimal_kept = false;
    bool present_refused();
    // What the swap chain's last present or acquire returned, for game.log
    // (Vulkan; empty on D3D12).
    std::string swap_chain_result(bool present) const;
#if defined(__ANDROID__) || defined(SFR_IOS)
    // Android destroys the window's surface in the background; the swap chain
    // is made again on the new one when the app returns (or a present fails).
    // iOS keeps its Metal layer, and a new surface is the last resort there.
    std::atomic<bool> rebuild_swap_chain{false};
    bool rebuild_surface();
#endif
#ifdef __ANDROID__
    // Back held for a second leaves the game (a short press is the game's B).
    uint32_t back_down_ms = 0;
#endif
#ifdef SFR_IOS
    // The window and SDL's Metal layer, for a new surface.
    plume::RenderWindow render_window{};
    // iOS refuses GPU work in the background: nothing is drawn until the
    // app is back in front.
    void wait_in_background();
#endif
    FpsCounter fps;  // the in-game frame-rate readout's (fps_readout.h)
#ifndef _WIN32
    TouchControls touch_controls;
    SDL_Sensor* tilt_sensor = nullptr;
    bool tilt_sensor_checked = false;
    bool tilt_steer = false;    // SFR_TILT (default on): the roll steers
    bool tilt_lean_on = false;  // SFR_TILT_LEAN=1: the pitch leans (Issue #247)
    TiltLean tilt_lean;
    TiltKick tilt_kick;
    uint32_t tilt_lean_ms = 0;
    // Fingers that went down since the last read (window fractions), kept as
    // touches for a few reads when they are already up again: a quick tap
    // can come and go between two reads of the fingers (Issue #217).
    struct BriefTouch { int64_t id; float x, y; int reads; };
    std::vector<BriefTouch> brief_touches;
    void read_touch_controls();
#endif
#if !defined(_WIN32) && !defined(__ANDROID__) && !defined(SFR_IOS)
    std::chrono::steady_clock::time_point title_since{};
    void update_window_title();
#endif
    void show_window();  // and full screen, when the game starts so
    std::unique_ptr<plume::RenderDescriptorSet> blit_texture, blit_sampler;
    std::unique_ptr<plume::RenderSampler> blit_sampler_object;
    std::unique_ptr<plume::RenderTextureView> blit_view;
    std::vector<std::unique_ptr<plume::RenderFramebuffer>> blit_targets;
    // The port's own pictures over the frame (screen_overlay.h, Issue #288).
    std::unique_ptr<sfr::ScreenOverlayRenderer> overlay_renderer;
    std::pair<uint32_t, uint32_t> presented_area{0, 0};
    // Solid rectangles over the shown frame, in runs of one colour.
    struct PresentFill {
        struct Run { plume::RenderColor colour; size_t first, count; };
        std::vector<Run> runs;
        std::vector<plume::RenderRect> rectangles;
        void clear() { runs.clear(); rectangles.clear(); }
        void add(const plume::RenderColor& colour, std::span<const plume::RenderRect> more) {
            runs.push_back({colour, rectangles.size(), more.size()});
            rectangles.insert(rectangles.end(), more.begin(), more.end());
        }
    };
    // What the present being made shows. Written by the guest's thread once
    // the queued present before it is done (wait_for_present).
    struct {
        bool stretch = false;
        uint32_t width = 0, height = 0;  // the window's
        plume::RenderViewport viewport;
        std::array<uint32_t, 32> constants{};
        PresentFill prompts, notice;
        // A screenshot of this frame (request_capture), and what the window
        // shows of it.
        std::function<void(NativePresentation::CapturedFrame&&)> capture;
        uint32_t area_width = 0, area_height = 0;
        float shape = 0.0f;
    } present_state;
    void present_fill(const PresentFill& fill);
    // source (with the set the blit samples it with): a pool image
    // (SFR_INTERP_PRESENT) instead of the frame's own.
    void record_present(plume::RenderTexture* swap_texture, uint32_t texture_index, bool queued,
                        plume::RenderTexture* source = nullptr, plume::RenderDescriptorSet* source_set = nullptr);
    bool present_frame(bool queued);
    float presented_aspect = 0.0f;
    std::atomic<bool> corner_anchor{false};  // set_corner_anchor
    std::atomic<bool> crop_to_window{false};  // set_crop_to_window
    std::atomic<uint32_t> shown_width{0};     // NativePresentation::shown_width, 0 before a present
    void build_blit();
    void build_blit_targets();
    // The framebuffer's colour and depth textures and their framebuffer, at
    // render_width x render_height.
    void make_targets();
    // The render size follows a resized window (Issue #365): SFR_RENDER_SIZE
    // is the launcher's Render Size (window_resize.h); without it the render
    // size stays what SFR_RENDER_SCALE made it. render_percent is the scale
    // the targets have now.
    std::optional<uint32_t> render_size;
    uint32_t render_percent = 0;
    sfr::window_resize::Settle settle;
    // Run before the targets are made again, once nothing in flight uses
    // them: the renderer lets go of what samples the old ones.
    std::function<void()> before_rescale;
    void follow_window(uint32_t out_width, uint32_t out_height);
    void rescale(uint32_t percent);
    // SFR_TEST_WINDOW_RESIZE: the window changed at given presents.
    std::vector<sfr::window_resize::ScriptStep> resize_script;
    size_t resize_step = 0;
    uint64_t present_count = 0;
    void run_resize_script();

    ~Impl() {
        try { drain(); } catch (...) {}
        stop_render_thread();
        if (ready && list_begun) {
            // Unsubmitted commands may reference resources of owners already
            // destroyed; discard them instead of executing.
            command_list->end();
            list_begun = open = false;
        }
        if (ready) {
            command_list->begin();
            command_list->end();
            graphics->queue().executeCommandLists(command_list.get(), fence.get());
            graphics->queue().waitForCommandFence(fence.get());
            if (spare_in_flight) graphics->queue().waitForCommandFence(spare_fence.get());
            spare_in_flight = false;
            try { wait_runs(); } catch (...) {}
            for (size_t i = 0; i < show_lists.size(); ++i)
                if (std::exchange(show_pending[i], false)) graphics->queue().waitForCommandFence(show_fences[i].get());
            if (std::exchange(restore_pending, false)) graphics->queue().waitForCommandFence(restore_fence.get());
        }
        // A screenshot on its way finishes (the GPU is idle) before its
        // buffer goes with the device.
        try { stop_captures(); } catch (...) {}
        fence.reset();
        command_list.reset();
        spare_fence.reset();
        spare_list.reset();
        third_fence.reset();
        third_list.reset();
        for (auto& list : present_lists) list.reset();
        run_before.reset();
        run_after.reset();
        run_fence.reset();
        run_timer.reset();
        for (auto& list : show_lists) list.reset();
        for (auto& fence : show_fences) fence.reset();
        run_restore.reset();
        restore_fence.reset();
        stamp_list.reset();
        frame_timer.reset();
        held.reset();
        blend_images.clear();
        dump_list.reset();
        dump_fence.reset();
        blit_targets.clear();
        overlay_renderer.reset();
        blit_pipeline.reset();
        blit_layout.reset();
        blit_texture.reset();
        blit_sampler.reset();
        blit_sampler_object.reset();
        blit_view.reset();
        blit_vertex.reset();
        blit_pixel.reset();
        surfaces.clear();
        framebuffer.reset();
        depth.reset();
        color.reset();
#ifdef _WIN32
        // Plume's D3D12 swap chain leaves its waitable object open.
        if (swap_chain && graphics->backend() == sfr::GraphicsBackend::d3d12) {
            auto* native_swap_chain = static_cast<plume::D3D12SwapChain*>(swap_chain.get());
            if (native_swap_chain->waitableObject) {
                CloseHandle(native_swap_chain->waitableObject);
                native_swap_chain->waitableObject = nullptr;
            }
        }
#endif
        swap_chain.reset();
#ifdef _WIN32
        sfr::set_game_window(nullptr);  // before its handle can be reused
        if (window) SetThreadExecutionState(ES_CONTINUOUS);  // the display may sleep again
        window_thread.reset();
        window = nullptr;
#else
        if (window) SDL_HideWindow(window);
#endif
    }

    void wait_for(plume::RenderCommandFence* target) {
        const auto wait = [this, target] { graphics->queue().waitForCommandFence(target); };
        if (!gpu_wait()) { wait(); return; }
        static const bool fast = [] {
            const char* text = std::getenv("SFR_GPU_WAIT_FAST");
            return !text || *text != '0';
        }();
        if (fast) {
#ifdef _WIN32
            if (graphics->backend() == sfr::GraphicsBackend::d3d12) {
                // Plume uses an auto-reset event. This zero-time wait also
                // consumes it; waiting a second time would block forever.
                const auto* fence = static_cast<plume::D3D12CommandFence*>(target);
                if (WaitForSingleObjectEx(fence->fenceEvent, 0, FALSE) == WAIT_OBJECT_0) return;
            } else if (graphics->backend() == sfr::GraphicsBackend::vulkan)
#endif
            {
                const auto* fence = static_cast<plume::VulkanCommandFence*>(target);
                if (vkGetFenceStatus(fence->device->vk, fence->vk) == VK_SUCCESS) {
                    // Unlike the D3D12 event, querying does not consume the
                    // signal. Plume's wait resets this fence before reuse.
                    wait();
                    return;
                }
            }
        }
        in_gpu_wait.store(true, std::memory_order_release);
        try { gpu_wait()(wait); }
        catch (...) { in_gpu_wait.store(false, std::memory_order_release); throw; }
        in_gpu_wait.store(false, std::memory_order_release);
    }
    // Each submission's fence event is waited for exactly once.
    void wait_in_flight() {
        if (!spare_in_flight) return;
        spare_in_flight = false;
        wait_for(spare_fence.get());
        read_timing(spare_timing.get(), spare_timing_ended);
    }
    // Vulkan: the list that draws into an acquired swap-chain image waits for
    // the acquisition and signals the presentation (D3D12 needs neither).
    std::vector<std::unique_ptr<plume::RenderCommandSemaphore>> acquired, rendered;
    uint32_t next_acquired = 0;
    plume::RenderCommandSemaphore* wait_semaphore = nullptr;
    plume::RenderCommandSemaphore* signal_semaphore = nullptr;
    void wait_presentation_queue() {
        if (graphics->backend() != GraphicsBackend::vulkan) return;
        auto* queue = static_cast<plume::VulkanCommandQueue*>(&graphics->queue());
        const std::scoped_lock lock(*queue->queue->mutex);
        if (vkQueueWaitIdle(queue->queue->vk) != VK_SUCCESS)
            throw std::runtime_error("failed to wait for the presentation queue before resizing");
    }
    void rebuild_swap_chain_sync() {
        if (graphics->backend() != GraphicsBackend::vulkan) return;
        // Image count can grow after resize (observed on Adreno). Never index
        // the old image-indexed signals with the new swap chain's image index.
        // Allocate first, so an allocation failure leaves the old set intact.
        decltype(acquired) next_waits, next_signals;
        for (uint32_t i = 0; i <= swap_chain->getTextureCount(); ++i) {
            next_waits.push_back(graphics->device().createCommandSemaphore());
            next_signals.push_back(graphics->device().createCommandSemaphore());
            if (!next_waits.back() || !next_signals.back() ||
                !static_cast<plume::VulkanCommandSemaphore*>(next_waits.back().get())->vk ||
                !static_cast<plume::VulkanCommandSemaphore*>(next_signals.back().get())->vk)
                unavailable("swap-chain semaphores");
        }
        acquired = std::move(next_waits);
        rendered = std::move(next_signals);
        next_acquired = 0;
        wait_semaphore = signal_semaphore = nullptr;
    }
    void run_list() {
        drain();
        for (auto& callback : before_submit) callback();
        run_list_now();
    }
    void run_list_now() {
        const plume::RenderCommandList* lists[] = {command_list.get()};
        uint32_t waits = wait_semaphore ? 1 : 0, signals = signal_semaphore ? 1 : 0;
        graphics->queue().executeCommandLists(lists, 1, &wait_semaphore, waits, &signal_semaphore, signals, fence.get());
        wait_semaphore = signal_semaphore = nullptr;
    }
    void execute() {
        run_list();
        wait_for(fence.get());
        read_timing(timing.get(), timing_ended);
        wait_in_flight();
    }
    // Submits without waiting; the frame in flight before it must finish
    // first, as its list becomes the one recorded next.
    void submit() {
        wait_in_flight();
        run_list();
        swap_lists();
    }
    void swap_lists() {
        std::swap(command_list, spare_list);
        std::swap(fence, spare_fence);
        std::swap(timing, spare_timing);
        std::swap(timing_ended, spare_timing_ended);
        std::swap(passes, spare_passes);
        spare_in_flight = true;
        // Keeping frames (SFR_INTERP_KEEP): three lists in turn. The one
        // just in flight is the one kept; the one before it, run again
        // before the frame now in flight was submitted, rests a frame before
        // it is recorded into again. Its own fence has been waited for. (No
        // GPU timing here: it turns the present thread, and so this, off.)
        if (third_list) {
            std::swap(command_list, third_list);
            std::swap(fence, third_fence);
        }
    }
    static std::function<void(const std::function<void()>&)>& gpu_wait() {
        static std::function<void(const std::function<void()>&)> wrapper;
        return wrapper;
    }
    std::atomic<bool> in_gpu_wait{false};
    void refuse_during_gpu_wait() const {
        if (in_gpu_wait.load(std::memory_order_acquire))
            throw std::logic_error("native presentation used while it waits for the GPU");
    }
    // The render thread: draws are recorded into the open command list by a
    // thread of its own (NativePresentation::record_async), so the guest's
    // thread only queues them. One producer, one consumer; the producer
    // empties the queue (drain) before it touches the list itself.
    // On unless SFR_RENDER_THREAD=0, on every backend: Unleashed and Marathon
    // Recompiled record every draw on their render thread. An AYN Thor race
    // (Vulkan, frames 15000-20500, A/B/A) took the main thread from 26.7 to
    // 23.0 ms of CPU a frame and frames of 50 ms or more from 113 to 1; on a
    // ROG Xbox Ally X (Windows Vulkan) at its 60 fps cap it changed only the
    // tail.
    bool render_thread_enabled() const {
        static const bool enabled = [] {
            const char* const text = std::getenv("SFR_RENDER_THREAD");
            return !(text && *text == '0');
        }();
        return enabled;
    }
    static constexpr uint64_t queue_capacity = 4096;
    struct RecordSlot {
        NativePresentation::RecordFunction function = nullptr;
        SurfaceTarget* target = nullptr;
        bool draws = true;  // false: the list's own work (begin, present), with no target or raster state
        plume::RenderViewport viewport;  // as the title had them when the draw was asked for
        plume::RenderRect scissor;
        uint64_t generation = 0;
        alignas(16) unsigned char payload[NativePresentation::record_payload_bytes];
    };
    std::unique_ptr<RecordSlot[]> slots;
    std::atomic<uint64_t> queue_head{0}, queue_tail{0};  // consumed, produced
    std::atomic<bool> worker_sleeping{false}, producer_waiting{false}, worker_stop{false}, worker_failed{false};
    std::mutex queue_mutex;
    std::condition_variable work_ready, work_done;
    std::exception_ptr worker_error;
    std::thread render_thread;

    void start_render_thread() {
        slots = std::make_unique<RecordSlot[]>(queue_capacity);
        render_thread = std::thread([this] {
            note_render_thread_for_hints();
            if (const uint64_t mask = place_host_thread(HostThreadRole::render))
                std::fprintf(stderr, "RENDER_THREAD_AFFINITY mask=0x%llx\n", static_cast<unsigned long long>(mask));
            run_render_thread();
            forget_placement();  // host_core_plan.h: before the thread id can be reused
        });
    }
    void run_render_thread() {
#ifdef __ANDROID__
        RenderBurstClock burst;  // host_thread_stats.h (HOST_THREADS)
#endif
        for (;;) {
            // SFR_INTERP_PRESENT: an image whose Present is due goes first.
            pace_tick();
            const uint64_t head = queue_head.load(std::memory_order_relaxed);
            if (head != queue_tail.load(std::memory_order_seq_cst)) {
#ifdef __ANDROID__
                if (!burst.running()) burst.begin();
#endif
                auto& slot = slots[head % queue_capacity];
                if (!worker_failed.load(std::memory_order_relaxed)) {
                    try {
                        if (slot.draws) {
                            bind(slot.target);
                            command_list->setViewports(slot.viewport);
                            command_list->setScissors(slot.scissor);
                        }
                        slot.function(slot.payload, *command_list, slot.generation);
                    } catch (...) {
                        std::lock_guard lock(queue_mutex);
                        worker_error = std::current_exception();
                        worker_failed.store(true, std::memory_order_release);
                    }
                }
                queue_head.store(head + 1, std::memory_order_seq_cst);
                if (producer_waiting.load(std::memory_order_seq_cst)) {
                    std::lock_guard lock(queue_mutex);
                    work_done.notify_one();
                }
                continue;
            }
            // Empty: spin a little (the next draw is usually microseconds
            // away), then sleep until the producer wakes the thread.
            // SFR_RENDER_SPIN: yields before sleeping (2000; an experiment knob).
            static const int spin = [] {
                const char* text = std::getenv("SFR_RENDER_SPIN");
                const long value = text && *text ? std::strtol(text, nullptr, 10) : 2000;
                return int(value >= 0 && value <= 100000 ? value : 2000);
            }();
#ifdef __ANDROID__
            burst.end();
#endif
            bool found = false;
            for (int i = 0; i < spin && !found; ++i) {
                found = head != queue_tail.load(std::memory_order_acquire) || pace_due();
                if (!found) std::this_thread::yield();
            }
            if (found) continue;
            std::unique_lock lock(queue_mutex);
            worker_sleeping.store(true, std::memory_order_seq_cst);
            const auto woken = [&] {
                return worker_stop.load(std::memory_order_seq_cst) ||
                       head != queue_tail.load(std::memory_order_seq_cst);
            };
            if (pace_waiting.load(std::memory_order_relaxed)) {
                // Until a little before the next Present is due (a wait
                // ends a millisecond or so late); the spin above takes the
                // rest.
                const double until = pace_next.load(std::memory_order_relaxed) - 0.0015;
                work_ready.wait_until(lock,
                                      std::chrono::steady_clock::time_point(
                                          std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                              std::chrono::duration<double>(until))),
                                      woken);
            } else {
                work_ready.wait(lock, woken);
            }
            worker_sleeping.store(false, std::memory_order_seq_cst);
            if (worker_stop.load(std::memory_order_seq_cst) && head == queue_tail.load(std::memory_order_seq_cst)) return;
        }
    }
    // Waits until the render thread has consumed entry target - 1.
    void wait_for_head(uint64_t target) {
#ifdef __ANDROID__
        // How long the main thread waits for the render thread (HOST_THREADS).
        if (queue_head.load(std::memory_order_acquire) >= target) return;
        struct Timed {
            uint64_t start = host_monotonic_ns();
            ~Timed() {
                render_thread_stats.wait_ns.fetch_add(host_monotonic_ns() - start, std::memory_order_relaxed);
                render_thread_stats.waits.fetch_add(1, std::memory_order_relaxed);
            }
        } timed;
#endif
        for (int i = 0; i < 4000 && queue_head.load(std::memory_order_acquire) < target; ++i)
            std::this_thread::yield();
        if (queue_head.load(std::memory_order_seq_cst) >= target) return;
        std::unique_lock lock(queue_mutex);
        producer_waiting.store(true, std::memory_order_seq_cst);
        work_done.wait(lock, [&] { return queue_head.load(std::memory_order_seq_cst) >= target; });
        producer_waiting.store(false, std::memory_order_seq_cst);
    }
    void rethrow_worker_error() {
        if (!worker_failed.load(std::memory_order_acquire)) return;
        std::exception_ptr error;
        {
            std::lock_guard lock(queue_mutex);
            // Reporting an error does not make a partially recorded list safe.
            // Keep skipping queued work until flush drains and discards it.
            error = worker_error;
        }
        if (error) std::rethrow_exception(error);
    }
    // Every command asked for so far is in the list.
    void drain() {
        if (!render_thread.joinable()) return;
        wait_for_head(queue_tail.load(std::memory_order_relaxed));
        rethrow_worker_error();
    }
    void stop_render_thread() {
        if (!render_thread.joinable()) return;
        {
            std::lock_guard lock(queue_mutex);
            worker_stop.store(true, std::memory_order_seq_cst);
        }
        work_ready.notify_one();
        render_thread.join();
    }
    void enqueue(NativePresentation::RecordFunction function, const void* payload, size_t bytes) {
        if (!target) emit_deferred_clear();
        prepare_write();
        if (!render_thread_enabled()) {
            ensure_open();
            bind(target);
            apply_raster();
            function(payload, *command_list, list_generation);
            return;
        }
        if (present_async_enabled()) ensure_open_async();
        else ensure_open();
        auto& slot = next_slot();
        slot.function = function;
        slot.target = target;
        slot.draws = true;
        scaled_raster(slot.viewport, slot.scissor);
        slot.generation = list_generation;
        std::memcpy(slot.payload, payload, bytes);
        publish_slot();
    }
    RecordSlot& next_slot() {
        rethrow_worker_error();
        if (!render_thread.joinable()) start_render_thread();
        const uint64_t tail = queue_tail.load(std::memory_order_relaxed);
        if (tail - queue_head.load(std::memory_order_acquire) >= queue_capacity) wait_for_head(tail - queue_capacity + 1);
        return slots[tail % queue_capacity];
    }
    void publish_slot() {
        const uint64_t tail = queue_tail.load(std::memory_order_relaxed);
        queue_tail.store(tail + 1, std::memory_order_seq_cst);
        if (worker_sleeping.load(std::memory_order_seq_cst)) {
            std::lock_guard lock(queue_mutex);
            work_ready.notify_one();
        }
    }
    // The list's own work, in the queue's order.
    void enqueue_list_work(void (*work)(Impl&)) {
        struct Work { Impl* impl; void (*work)(Impl&); } payload{this, work};
        auto& slot = next_slot();
        slot.function = [](const void* bytes, plume::RenderCommandList&, uint64_t) {
            const auto& queued = *static_cast<const Work*>(bytes);
            queued.work(*queued.impl);
        };
        slot.target = nullptr;
        slot.draws = false;
        slot.generation = list_generation;
        std::memcpy(slot.payload, &payload, sizeof payload);
        publish_slot();
    }
    // The render thread also begins each frame's list, ends and submits it and
    // presents it (as in knuckleslee's windows-core, PR #467), so the guest's
    // thread makes no driver calls for them and does not wait for the queue
    // to empty at each present. The next present first waits until this one
    // has been submitted, so the guest is never more than a frame ahead and
    // the swap chain is never used by both threads.
    // SFR_PRESENT_THREAD=0 does it on the guest's thread. D3D11 replays on
    // its immediate context, and SFR_GPU_TIMING reads its queries there: both
    // stay on the guest's thread.
    bool present_async_enabled() const {
        static const bool wanted = [] {
            const char* const text = std::getenv("SFR_PRESENT_THREAD");
            return !(text && *text == '0');
        }();
        return wanted && render_thread_enabled() && pipelined() && !gpu_timing() &&
               graphics->backend() != GraphicsBackend::d3d11;
    }
    // The queue position after the last queued present. Atomic: the guest's
    // resource locks (synchronize_resource_memory) may wait for it from
    // another guest thread.
    std::atomic<uint64_t> present_entry{0};
    // SFR_INTERP_PACING=1: his pacer fed with the real frames as they reach
    // the present thread (pacing_probe.h). The guest thread sets the next
    // frame's flag, and after waiting for the last present (so the present
    // thread is done with them) copies it to the one present_frame reads.
    std::unique_ptr<sfr::pacing::PacingProbe> pacing_probe;
    bool probe_racing_next = false, probe_racing = false;
    // SFR_INTERP_REPLAY=<n> (docs/frame-interpolation.md, step 5): a race
    // frame's list runs n more times, unchanged, before it is shown, which
    // measures what running a recorded frame again costs (the way blended
    // images will be drawn) and shows whether it draws the same image. The
    // present thread on D3D12 and Vulkan only. The list notes each texture's
    // state before its first transition (patches/plume-first-states.patch);
    // a small list gives those states back before each run.
    static uint32_t replay_count() {
        static const uint32_t count = [] {
            const char* const text = std::getenv("SFR_INTERP_REPLAY");
            const long value = text && *text ? std::strtol(text, nullptr, 10) : 0;
            return uint32_t(value > 0 && value <= 8 ? value : 0);
        }();
        return count;
    }
    std::vector<plume::RenderCommandList::FirstState> first_states;
    struct ReplayLog {
        uint64_t frames = 0, runs = 0, restored = 0;
        double first_ms = 0, runs_ms = 0;
        std::chrono::steady_clock::time_point since{};
    } replay_log;
    size_t restore_first_states(plume::RenderCommandList& list);
    void replay_frame();
    // SFR_INTERP_KEEP=<n> (docs/frame-interpolation.md, step 6): a race
    // frame's list is kept after it has been shown, with its upload ring and
    // the texture slots it released (NativeRenderer keeps three rings), and
    // run again when the next real frame reaches the present thread, before
    // that frame is submitted: n times, or with SFR_INTERP_PACING=1 as many
    // times as the pacer plans blended images for that step (none at 61 Hz
    // or less; SFR_INTERP_PACING_HZ plans for a faster display). Nothing is
    // presented in between and nothing blended yet: the next frame draws over
    // whatever the runs drew. The present thread on D3D12 and Vulkan only.
    // The present's copy to the window goes into a list of its own, so the
    // kept list holds the frame's draws only.
    // SFR_INTERP_PRESENT keeps frames too (its runs are the pacer's plan).
    static uint32_t keep_count() {
        static const uint32_t count = [] {
            const char* const text = std::getenv("SFR_INTERP_KEEP");
            const long value = text && *text ? std::strtol(text, nullptr, 10) : 0;
            if (sfr::pacing::present_enabled()) return uint32_t(max_blend_images);
            return uint32_t(value > 0 && value <= 8 ? value : 0);
        }();
        return count;
    }
    // Made only when frames are kept: a third frame list (swap_lists), the
    // lists the present records into (one per frame in flight), and the two
    // small lists around each run with its fence and timestamps.
    std::unique_ptr<plume::RenderCommandList> third_list;
    std::unique_ptr<plume::RenderCommandFence> third_fence;
    std::array<std::unique_ptr<plume::RenderCommandList>, 2> present_lists;
    uint32_t present_index = 0;
    std::unique_ptr<plume::RenderCommandList> run_before, run_after;
    std::unique_ptr<plume::RenderCommandFence> run_fence;
    std::unique_ptr<plume::RenderQueryPool> run_timer;
    bool run_pending = false;
    // The kept frame: always the list in flight (spare_list) while valid. A
    // flush drops it (the renderer then lets go of every ring and slot), and
    // a frame part of which a flush submitted is not kept.
    struct Kept {
        bool valid = false;
        const plume::RenderCommandList* list = nullptr;
        std::vector<sfr::interp::KeptTexture> textures;
        std::chrono::steady_clock::time_point submitted{};
    } kept;
    bool frame_broken = false;
    struct KeepLog {
        uint64_t frames = 0, kept = 0, runs = 0, unused = 0, timed = 0, before = 0, after = 0, run_frames = 0;
        double lag_ms = 0, wait_ms = 0, gpu_ms = 0;
        std::chrono::steady_clock::time_point since{};
    } keep_log;
    uint32_t tracked_state(void* texture) const;
    void change_states(plume::RenderCommandList& list, const std::vector<sfr::interp::StateChange>& changes);
    void wait_runs();
    void run_kept();
    void log_keep();
    // SFR_INTERP_BLEND (step 7, frame_blend_live.h): the kept frame's runs
    // are blended toward the frame after it. The guest's thread notes the
    // frame it draws (blend_recording) and hands it over at its present
    // (blend_handoff); the present thread pairs it with the frame before
    // (blend_last) and, when that one is kept (blend_kept), patches the kept
    // frame's constants before each run. His held copy: the real image the
    // runs draw over is saved before them and put back after them, and each
    // run's image is copied into one of its own (blend_images).
    bool blending = false;
    std::shared_ptr<sfr::interp::LiveFrame> blend_recording, blend_handoff, blend_current, blend_last, blend_kept;
    std::atomic<size_t> blend_reserve_draws{0}, blend_reserve_values{0};
    uint64_t blend_presents = 0;
    std::vector<int> blend_pairs;
    sfr::interp::Reason blend_reason = sfr::interp::Reason::not_racing;
    static constexpr uint32_t max_blend_images = 8;
    std::unique_ptr<plume::RenderTexture> held;
    // A run's image, at the size of the frame's image. Showing them, each
    // also has what the blit to the window samples it with, and is taken
    // from the pool until it has been shown or given up (queued).
    struct BlendImage {
        std::unique_ptr<plume::RenderTexture> texture;
        std::unique_ptr<plume::RenderTextureView> view;
        std::unique_ptr<plume::RenderDescriptorSet> set;
        bool queued = false;
    };
    std::vector<BlendImage> blend_images;
    // The images the runs of this frame drew (the dump's).
    std::vector<plume::RenderTexture*> run_images;
    uint32_t blend_width = 0, blend_height = 0;
    struct BlendLog {
        uint64_t frames = 0, measured = 0, considered = 0, blended = 0, runs = 0, draws = 0, written = 0;
        std::array<uint64_t, size_t(sfr::interp::Reason::count)> reasons{};
        double pair_rate = 0, pair_ms = 0, patch_ms = 0;
    } blend_log;
    // SFR_INTERP_BLEND_DUMP=<folder>: every SFR_INTERP_BLEND_DUMP_EVERY'th
    // blended frame (300), after SFR_INTERP_BLEND_DUMP_SKIP (0), at most
    // SFR_INTERP_BLEND_DUMP_COUNT times (10): the real frame before, each
    // blended image and the real frame after, as BMPs, to look at.
    struct BlendDump {
        bool due = false;
        uint64_t blended = 0, written = 0, present = 0;
        std::vector<double> t;
    } blend_dump;
    std::unique_ptr<plume::RenderCommandList> dump_list;
    std::unique_ptr<plume::RenderCommandFence> dump_fence;
    // SFR_INTERP_PRESENT (step 8, the launcher's Smooth motion): in a race on
    // a display faster than 61 Hz the images are shown at his pacer's times
    // (his time_images, pace_enqueue and flush_time). A race frame's runs
    // follow its plan, each blended at its slot's t into an image of the
    // pool, and the real frame is copied into one; each waits in the
    // pacer's queue (pacing_probe.h) until its Present is due, and is then
    // drawn into the window (record_present) and presented by the present
    // thread, between and around the work it records. Outside the race, and
    // at 61 Hz or less, frames are presented as they always were.
    bool pace_present = false;
    bool pace_frame = false;  // the frame present_frame is on goes through the pacer
    // Nothing could be shown (61 Hz or less, no rate known yet, Vulkan with
    // VSync on): the renderer notes no draws and no frame is kept, so Smooth
    // motion costs nothing there. Set by the present thread every frame.
    std::atomic<bool> pace_idle{true};
    sfr::pacing::PacePlan pace_plan;
    static constexpr uint32_t max_pace_images = 16;
    // The guest's thread drops the queue (pace_stop) before it touches the
    // swap chain; the present thread holds this while it presents.
    std::recursive_mutex pace_mutex;
    std::atomic<bool> pace_waiting{false};
    std::atomic<double> pace_next{-1};
    std::array<std::unique_ptr<plume::RenderCommandList>, 4> show_lists;
    std::array<std::unique_ptr<plume::RenderCommandFence>, 4> show_fences;
    std::array<bool, 4> show_pending{};
    uint32_t show_index = 0;
    // The held image goes back after the runs in a list of its own: which
    // run is the last is only known once they have been admitted.
    std::unique_ptr<plume::RenderCommandList> run_restore;
    std::unique_ptr<plume::RenderCommandFence> restore_fence;
    bool restore_pending = false;
    // The real frame's GPU time (his image_cost, from each frame's timing):
    // a list with a timestamp before the frame's and one at the end of its
    // present list, read once they are done.
    std::unique_ptr<plume::RenderCommandList> stamp_list;
    std::unique_ptr<plume::RenderQueryPool> frame_timer;
    bool frame_timed = false;
    bool read_frame_timer();
    // What the window shows around the image, as of the last paced frame
    // (present_state is the guest's to write meanwhile).
    decltype(present_state) pace_state;
    double pace_vblank_at = 0;
    static double pace_seconds() {
        return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    bool pace_due() const {
        return pace_waiting.load(std::memory_order_relaxed) && pace_seconds() >= pace_next.load(std::memory_order_relaxed);
    }
    bool fence_done(plume::RenderCommandFence* fence) const;
    void pace_tick();
    void pace_flush();
    bool pace_room();
    bool pace_token = false;
    double pace_last_present = 0;
    // His pace_sample_clock and pace_flip_pending (D3D12): the swap chain's
    // flips and the composition clock, looked at on every flush.
    double pace_clock_at = 0;
    uint32_t pace_flip_count = 0;
    bool pace_flip_holding = false;
    // Whether the statistics follow the Presents (the images flip directly):
    // in each half second, at least 1 in 4 Presents seen flipping on its own
    // (the count one up since the last look). A composed window's statistics
    // succeed too, but jump several Presents at a time, a refresh or two
    // late: holding a Present for them waited out every refresh there
    // (measured: on their own in 40% or more directly, 6% at most composed).
    double pace_direct_at = 0;
    uint32_t pace_direct_presents = 0, pace_direct_flips = 0;
    bool pace_direct = false;
    void pace_sample_clock();
    bool pace_flip_pending();
    // SFR_INTERP_FLIP_PENDING=1: hold a Present behind one not flipped yet
    // (pace_flip_pending). Off: our Presents use sync interval 0, which shows
    // the newest finished image at each refresh, so one late flip does not
    // keep the next ones late; measured, the hold made Presents late and
    // dropped images (docs/frame-interpolation.md, step 9).
    static bool flip_pending_enabled() {
        static const bool enabled = [] {
            const char* text = std::getenv("SFR_INTERP_FLIP_PENDING");
            return text && *text == '1';
        }();
        return enabled;
    }
    void pace_show(const sfr::pacing::PaceEntry& entry);
    uint32_t pace_take_image();
    void pace_free(uint32_t image);
    void pace_drop_all();
    void pace_stop();
    std::unique_lock<std::recursive_mutex> pace_settle();
    void pace_sample_display();
    void record_real(uint32_t image);
    static const std::string& blend_dump_folder() {
        static const std::string folder = [] {
            const char* text = std::getenv("SFR_INTERP_BLEND_DUMP");
            return std::string(text ? text : "");
        }();
        return folder;
    }
    // Every, skip and count.
    static const std::array<uint64_t, 3>& blend_dump_every() {
        static const std::array<uint64_t, 3> values = [] {
            const auto read = [](const char* name, uint64_t fallback) {
                const char* text = std::getenv(name);
                const long long value = text && *text ? std::strtoll(text, nullptr, 10) : -1;
                return value >= 0 ? uint64_t(value) : fallback;
            };
            const uint64_t every = read("SFR_INTERP_BLEND_DUMP_EVERY", 300);
            return std::array<uint64_t, 3>{every ? every : 1, read("SFR_INTERP_BLEND_DUMP_SKIP", 0),
                                           read("SFR_INTERP_BLEND_DUMP_COUNT", 10)};
        }();
        return values;
    }
    void blend_arrive();
    bool ensure_blend_images(uint32_t count);
    void color_copy(plume::RenderCommandList& list, plume::RenderTexture* image, uint32_t at, bool from_color);
    std::vector<std::vector<uint8_t>> read_textures(const std::vector<plume::RenderTexture*>& textures);
    void dump_blend();
    uint64_t probe_frame = 0;
    std::atomic<double> probe_hz{0};
    std::chrono::steady_clock::time_point probe_hz_at{};
    // The window's display's refresh rate, once a second (guest thread).
    void probe_query_display() {
        const auto now = std::chrono::steady_clock::now();
        if (probe_hz_at != std::chrono::steady_clock::time_point{} && now - probe_hz_at < std::chrono::seconds(1)) return;
        probe_hz_at = now;
        double hz = 0;
#ifdef _WIN32
        if (window) {
            MONITORINFOEXW info{};
            info.cbSize = sizeof info;
            DEVMODEW mode{};
            mode.dmSize = sizeof mode;
            if (GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &info) &&
                EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode) && mode.dmDisplayFrequency > 1)
                hz = mode.dmDisplayFrequency;
        }
#else
        if (window) {
            SDL_DisplayMode mode{};
            const int display = SDL_GetWindowDisplayIndex(window);
            if (display >= 0 && SDL_GetCurrentDisplayMode(display, &mode) == 0 && mode.refresh_rate > 0)
                hz = mode.refresh_rate;
        }
#endif
        probe_hz.store(hz, std::memory_order_relaxed);
    }
    void probe_arrive() {
        if (!pacing_probe) return;
        const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        pacing_probe->display(probe_hz.load(std::memory_order_relaxed), std::cerr);
        pacing_probe->arrive(now, probe_frame, probe_racing, std::cerr);
    }
    // The last queued present has been submitted and presented.
    void wait_for_present() {
        if (!render_thread.joinable()) return;
        wait_for_head(present_entry.load(std::memory_order_acquire));
        rethrow_worker_error();
    }
    // Draws and clears accumulate in one open list per frame; present,
    // readback and explicit flushes submit it. open is the guest thread's
    // view (a begin may still be queued); list_begun is the list's own state,
    // changed by whichever thread records.
    bool open = false;
    bool list_begun = false;
    std::vector<std::function<void()>> before_submit;
    std::vector<std::function<void(bool)>> after_flush;
    // Binding generation: new lists and custom passes both invalidate the
    // layout/pipeline/descriptors cached by NativeRenderer.
    uint64_t list_generation = 0;
    // SFR_GPU_TIMING=1: GPU time of every submitted list (a timestamp at its
    // start and end), read only after the CPU has waited for that list
    // anyway, and logged as GPU_TIMING every 120 lists. Off: nothing is created.
    static bool gpu_timing() {
        static const bool enabled = [] { const char* t = std::getenv("SFR_GPU_TIMING"); return t && (*t == '1' || *t == '2'); }();
        return enabled;
    }
    std::unique_ptr<plume::RenderQueryPool> timing, spare_timing;
    bool timing_ended = false, spare_timing_ended = false;
    uint32_t timing_count = 0;
    double timing_sum_ms = 0, timing_max_ms = 0;
    // SFR_GPU_TIMING=2 also times each render pass: a timestamp wherever the
    // list leaves one pass for another (a new target, a resolve's copy, the
    // present), each span charged to what it drew into: the framebuffer
    // ("fb"), a render surface ("s<width>x<height>" in guest pixels), a
    // resolve copy, the present's blit. Logged as GPU_PASSES every 120 lists,
    // per list: milliseconds and spans (render passes) of each.
    static bool gpu_pass_timing() {
        static const bool enabled = [] { const char* t = std::getenv("SFR_GPU_TIMING"); return t && *t == '2'; }();
        return enabled;
    }
    static constexpr uint32_t pass_capacity = 512;
    struct PassTiming {
        std::unique_ptr<plume::RenderQueryPool> pool;
        std::vector<uint16_t> category;  // of the span each timestamp starts
        uint32_t used = 0;
        bool ended = false;
    };
    PassTiming passes, spare_passes;
    std::mutex pass_mutex;  // the names, read when a list completes
    std::vector<std::string> pass_names;
    std::vector<double> pass_ms;
    std::vector<uint32_t> pass_spans;
    uint32_t pass_lists = 0;
    uint16_t pass_category(const std::string& name) {
        std::lock_guard lock(pass_mutex);
        if (pass_names.empty()) {
            pass_names = {"fb", "copy", "present"};  // fb_category, copy_category, blit_category
            pass_ms.assign(3, 0.0);
            pass_spans.assign(3, 0u);
        }
        for (size_t i = 0; i < pass_names.size(); ++i)
            if (pass_names[i] == name) return uint16_t(i);
        pass_names.push_back(name);
        pass_ms.push_back(0);
        pass_spans.push_back(0);
        return uint16_t(pass_names.size() - 1);
    }
    static constexpr uint16_t fb_category = 0, copy_category = 1, blit_category = 2;
    std::vector<uint16_t> copy_categories;  // recording side: by bound category
    // Recording side: a span of this category starts here.
    void mark_pass(uint16_t category) {
        if (!passes.pool || passes.used + 1 >= pass_capacity) return;
        command_list->writeTimestamp(passes.pool.get(), passes.used);
        passes.category[passes.used++] = category;
    }
    uint16_t bound_category() const { return bound ? bound->pass_category : fb_category; }
    void read_passes(PassTiming& timing) {
        if (!timing.pool || !timing.ended) return;
        timing.ended = false;
        timing.pool->queryResults();
        const uint64_t* r = timing.pool->getResults();
        if (!r) return;
        // The framebuffer's passes one by one (fb1, fb2...), in the list's
        // order: a race splits it at each resolve (Issue #176).
        std::array<uint16_t, 8> numbered{};
        for (size_t i = 0; i < numbered.size(); ++i) numbered[i] = pass_category("fb" + std::to_string(i + 1));
        std::lock_guard lock(pass_mutex);
        size_t framebuffer_spans = 0;
        for (uint32_t i = 0; i < timing.used; ++i) {
            if (r[i + 1] < r[i]) continue;
            uint16_t category = timing.category[i];
            if (category == fb_category) category = numbered[(std::min)(framebuffer_spans++, numbered.size() - 1)];
            pass_ms[category] += double(r[i + 1] - r[i]) / 1e6;
            ++pass_spans[category];
        }
        if (++pass_lists < 120) return;
        // This list's passes in order, as a race's frame runs them.
        std::string spans = "GPU_PASS_ORDER";
        size_t framebuffer_order = 0;
        for (uint32_t i = 0; i < timing.used; ++i) {
            if (r[i + 1] < r[i]) continue;
            uint16_t category = timing.category[i];
            if (category == fb_category) category = numbered[(std::min)(framebuffer_order++, numbered.size() - 1)];
            char span[96];
            std::snprintf(span, sizeof span, " %s=%.2f", pass_names[category].c_str(), double(r[i + 1] - r[i]) / 1e6);
            spans += span;
        }
        std::cerr << spans << char(10);
        std::vector<size_t> order(pass_names.size());
        for (size_t i = 0; i < order.size(); ++i) order[i] = i;
        std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return pass_ms[a] > pass_ms[b]; });
        double total = 0;
        for (double ms : pass_ms) total += ms;
        char text[128];
        std::snprintf(text, sizeof text, "GPU_PASSES lists=%u render=%ux%u total_ms=%.3f", pass_lists, render_width,
                      render_height, total / pass_lists);
        std::string line = text;
        for (size_t i : order) {
            if (!pass_spans[i]) continue;
            std::snprintf(text, sizeof text, " %s=%.3f/%.1f", pass_names[i].c_str(), pass_ms[i] / pass_lists,
                          double(pass_spans[i]) / pass_lists);
            line += text;
        }
        std::cerr << line << '\n';
        std::fill(pass_ms.begin(), pass_ms.end(), 0.0);
        std::fill(pass_spans.begin(), pass_spans.end(), 0u);
        pass_lists = 0;
    }
    // SFR_GPU_TIMING (Vulkan): render passes begun, and those that cleared
    // through their load operations (SFR_CLEAR_LOAD_OPS), per list.
    std::atomic<uint64_t> passes_begun{0}, passes_clearing{0};
    plume::VulkanCommandList* vulkan_list() const {
        return graphics->backend() == GraphicsBackend::vulkan ? static_cast<plume::VulkanCommandList*>(command_list.get())
                                                              : nullptr;
    }
    void begin_list() {
        drain();
        ++list_generation;
        start_list();
    }
    void start_list() {
        command_list->begin();
        command_list->firstStates = replay_count() || third_list ? &first_states : nullptr;
        first_states.clear();
        list_begun = true;
        if (gpu_timing())
            if (auto* list = vulkan_list()) list->renderPassesBegun = list->renderPassesClearing = 0;
        if (gpu_timing()) {
            if (!timing) timing = graphics->device().createQueryPool(2);
            if (timing) {
                command_list->resetQueryPool(timing.get(), 0, 2);
                command_list->writeTimestamp(timing.get(), 0);
            }
            timing_ended = false;
        }
        if (gpu_pass_timing()) {
            if (!passes.pool) {
                passes.pool = graphics->device().createQueryPool(pass_capacity);
                passes.category.assign(pass_capacity, 0);
                pass_category("fb");
            }
            if (passes.pool) command_list->resetQueryPool(passes.pool.get(), 0, pass_capacity);
            passes.used = 0;
            passes.ended = false;
        }
    }
    void end_list() {
        if (gpu_timing() && timing) {
            command_list->writeTimestamp(timing.get(), 1);
            timing_ended = true;
        }
        if (gpu_pass_timing() && passes.pool) {
            // The end of the last span, then every unused query (Plume
            // reads them all, and an unwritten one fails the read).
            for (uint32_t i = passes.used; i < pass_capacity; ++i) command_list->writeTimestamp(passes.pool.get(), i);
            passes.ended = true;
        }
        command_list->end();
        list_begun = false;
        if (gpu_timing())
            if (auto* list = vulkan_list()) {
                passes_begun += list->renderPassesBegun;
                passes_clearing += list->renderPassesClearing;
            }
    }
    // The list whose fence was just waited for: its two timestamps are final.
    void read_timing(plume::RenderQueryPool* pool, bool& ended) {
        if (gpu_pass_timing()) read_passes(pool == timing.get() ? passes : spare_passes);
        if (!pool || !ended) return;
        ended = false;
        pool->queryResults();
        const uint64_t* r = pool->getResults();
        if (!r || r[1] < r[0]) return;
        const double ms = double(r[1] - r[0]) / 1e6;
        timing_sum_ms += ms;
        timing_max_ms = (std::max)(timing_max_ms, ms);
        if (++timing_count == 120) {
            std::cerr << "GPU_TIMING lists=" << timing_count << " mean_ms=" << timing_sum_ms / timing_count
                      << " max_ms=" << timing_max_ms;
            if (vulkan_list())
                std::cerr << " passes=" << double(passes_begun.exchange(0)) / timing_count
                          << " clearing_passes=" << double(passes_clearing.exchange(0)) / timing_count;
            std::cerr << '\n';
            timing_count = 0;
            timing_sum_ms = timing_max_ms = 0;
        }
    }
    void ensure_open() {
        if (open) return;
        begin_list();
        start_frame();
        open = true;
    }
    void ensure_open_async() {
        if (open) return;
        // Before the begin below, so that entry carries the new generation.
        ++list_generation;
        enqueue_list_work([](Impl& impl) {
            impl.start_list();
            impl.start_frame();
        });
        open = true;
    }
    // A frame's list starts with the framebuffer bound.
    void start_frame() {
        std::array<plume::RenderTextureBarrier, 2> barriers{
            plume::RenderTextureBarrier(color.get(), plume::RenderTextureLayout::COLOR_WRITE),
            plume::RenderTextureBarrier(depth.get(), plume::RenderTextureLayout::DEPTH_WRITE)};
        command_list->barriers(plume::RenderBarrierStage::GRAPHICS, barriers.data(), 2);
        command_list->setFramebuffer(framebuffer.get());
        bound = nullptr;
        if (gpu_pass_timing()) mark_pass(fb_category);
    }
    void flush() {
        try { drain(); }
        catch (...) {
            // Resource owners call flush during destruction. A failed record
            // must not bypass completion of the previous pipelined frame.
            // Discard this partial list rather than submitting failed work.
            const auto error = std::current_exception();
            wait_in_flight();
            // Legacy texture uploads can follow the presentation fence or run
            // without a presentation frame. Complete those submissions too.
            graphics->wait_idle();
            // A queued begin may have been skipped, or a queued present have
            // failed halfway: only a list that was begun can be ended.
            if (list_begun) {
                command_list->end();
                list_begun = false;
            }
            open = false;
            kept.valid = false;
            {
                std::lock_guard lock(queue_mutex);
                worker_error = nullptr;
                worker_failed.store(false, std::memory_order_release);
            }
            std::rethrow_exception(error);
        }
        // A flush lets the renderer give out every ring and slot again: the
        // kept frame cannot run any more, and the one being recorded is not
        // whole (SFR_INTERP_KEEP).
        if (kept.valid) ++keep_log.unused;
        kept.valid = false;
        if (open) frame_broken = true;
        if (open) {
            end_list();
            // Ended: a wait below that fails (a stopping guest) must not leave
            // the list open for the teardown to end again, which crashed the
            // Adreno driver (vkEndCommandBuffer on a submitted buffer).
            open = false;
            execute();
        } else {
            for (auto& callback : before_submit) callback();
            wait_in_flight();
        }
        for (auto& callback : after_flush) callback(true);
    }
};


void NativePresentation::Impl::build_blit() {
    if (blit_pipeline) return;
    auto& device = graphics->device();
    // src/shaders/blit.hlsl, compiled for this backend.
    if (graphics->backend() == sfr::GraphicsBackend::vulkan) {
        blit_vertex = device.createShader(blit_vs_spirv, sizeof(blit_vs_spirv), "vertexMain", plume::RenderShaderFormat::SPIRV);
        blit_pixel = device.createShader(blit_ps_spirv, sizeof(blit_ps_spirv), "pixelMain", plume::RenderShaderFormat::SPIRV);
#ifdef _WIN32
    } else if (graphics->backend() == sfr::GraphicsBackend::d3d11) {
        blit_vertex = device.createShader(blit_vs_dxbc, sizeof(blit_vs_dxbc), "vertexMain", plume::RenderShaderFormat::DXIL);
        blit_pixel = device.createShader(blit_ps_dxbc, sizeof(blit_ps_dxbc), "pixelMain", plume::RenderShaderFormat::DXIL);
#endif
    } else {
        blit_vertex = device.createShader(blit_vs_dxil, sizeof(blit_vs_dxil), "vertexMain", plume::RenderShaderFormat::DXIL);
        blit_pixel = device.createShader(blit_ps_dxil, sizeof(blit_ps_dxil), "pixelMain", plume::RenderShaderFormat::DXIL);
    }
    if (!blit_vertex || !blit_pixel) unavailable("blit shaders");

    plume::RenderPipelineLayoutBuilder layout;
    layout.begin(false, true);
    plume::RenderDescriptorSetBuilder textures;
    textures.begin();
    textures.addTexture(0);
    textures.end();
    blit_texture = textures.create(&device);
    layout.addDescriptorSet(textures);
    plume::RenderDescriptorSetBuilder samplers;
    samplers.begin();
    samplers.addSampler(0);
    samplers.end();
    blit_sampler = samplers.create(&device);
    layout.addDescriptorSet(samplers);
    // The sampled area, then the touch controls packed as half floats (blit.hlsl).
    layout.addPushConstant(0, 2, sizeof(float) * 32,
                           plume::RenderShaderStageFlag::VERTEX | plume::RenderShaderStageFlag::PIXEL);
    layout.end();
    blit_layout = layout.create(&device);
    if (!blit_layout || !blit_texture || !blit_sampler) unavailable("blit pipeline layout");

    plume::RenderSamplerDesc sampler_desc;
    sampler_desc.minFilter = plume::RenderFilter::LINEAR;
    // SFR_PRESENT_FILTER=nearest (the launcher's Sharp scaling, Issue #301):
    // a picture smaller than the window is enlarged by repeating pixels. A
    // larger one (supersampling) is still averaged down.
    const char* present_filter = std::getenv("SFR_PRESENT_FILTER");
    const bool nearest = present_filter && std::strcmp(present_filter, "nearest") == 0;
    sampler_desc.magFilter = nearest ? plume::RenderFilter::NEAREST : plume::RenderFilter::LINEAR;
    std::cerr << "NATIVE_PRESENT_FILTER magnify=" << (nearest ? "nearest" : "linear") << '\n';
    sampler_desc.addressU = plume::RenderTextureAddressMode::CLAMP;
    sampler_desc.addressV = plume::RenderTextureAddressMode::CLAMP;
    sampler_desc.addressW = plume::RenderTextureAddressMode::CLAMP;
    blit_sampler_object = device.createSampler(sampler_desc);
    blit_view = color->createTextureView(
        plume::RenderTextureViewDesc::Texture2D(plume::RenderFormat::B8G8R8A8_UNORM));
    if (!blit_sampler_object || !blit_view) unavailable("blit sampler");
    blit_sampler->setSampler(0, blit_sampler_object.get());
    blit_texture->setTexture(0, color.get(), plume::RenderTextureLayout::SHADER_READ, blit_view.get());

    plume::RenderGraphicsPipelineDesc pipeline_desc;
    pipeline_desc.pipelineLayout = blit_layout.get();
    pipeline_desc.vertexShader = blit_vertex.get();
    pipeline_desc.pixelShader = blit_pixel.get();
    pipeline_desc.primitiveTopology = plume::RenderPrimitiveTopology::TRIANGLE_LIST;
    pipeline_desc.cullMode = plume::RenderCullMode::NONE;
    pipeline_desc.depthEnabled = false;
    pipeline_desc.depthWriteEnabled = false;
    pipeline_desc.renderTargetCount = 1;
    pipeline_desc.renderTargetFormat[0] = swap_chain_format;
    // A blend description of its own: the default one leaves every factor
    // UNKNOWN, which reaches Vulkan as VK_BLEND_FACTOR_MAX_ENUM and is not a
    // valid value even with blending off (the validation layer reports six of
    // them for this pipeline). This one writes the source, as the blit wants.
    pipeline_desc.renderTargetBlend[0] = plume::RenderBlendDesc::Copy();
    blit_pipeline = device.createGraphicsPipeline(pipeline_desc);
    if (!blit_pipeline) unavailable("blit pipeline");

    build_blit_targets();
}

namespace {
// Built-in 5x7 text as clear rectangles (defined with preparation_progress).
void glyph_rectangles(std::vector<plume::RenderRect>& out, const std::string& text, int x, int y, int scale,
                      int width, int height);
}

// The model the player chose for the Avatar, uploaded once. SFR_AVATAR_MODEL
// names a .vrm (or any binary glTF); without it nothing is drawn and nothing
// is built.
void NativePresentation::Impl::build_model() {
    if (model_tried) return;
    const auto path = sfr::avatar_model_path();
    if (path.empty()) { model_tried = true; return; }
    // Standing as a rider, not in the T-pose the file was authored in;
    // SFR_AVATAR_MODEL_POSE=rest asks for the file as it is, which is how to
    // tell a posing mistake from a modelling one.
    const char* const pose_text = std::getenv("SFR_AVATAR_MODEL_POSE");
    const bool rest_pose = pose_text && std::strcmp(pose_text, "rest") == 0;
    const auto utf8 = path.u8string();
    const std::string shown(utf8.begin(), utf8.end());
    if (!model_loading.valid()) {
        model_progress = std::make_shared<sfr::GltfLoadProgress>();
        model_error = std::make_shared<std::string>();
        model_started = std::chrono::steady_clock::now();
        model_overlay.store(0, std::memory_order_relaxed);
        model_loading = std::async(std::launch::async, [path, rest_pose, progress = model_progress, error = model_error] {
            return sfr::load_binary_gltf(path, error.get(), rest_pose ? sfr::GltfPose::rest : sfr::GltfPose::riding,
                                         progress.get());
        });
        std::cerr << "NATIVE_MODEL loading path=" << shown << '\n';
        return;
    }
    if (model_loading.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
        model_overlay.store((std::min)(999u, model_progress->permille.load(std::memory_order_relaxed)),
                            std::memory_order_relaxed);
        return;
    }
    model_tried = true;
    model_overlay.store(~0u, std::memory_order_relaxed);
    model_animation_enabled = !rest_pose;
    model = model_loading.get();
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - model_started).count();
    if (!model) {
        std::cerr << "NATIVE_MODEL unavailable=" << *model_error << " path=" << shown << '\n';
        return;
    }
    std::cerr << "NATIVE_MODEL loaded seconds=" << seconds << " primitives=" << model->primitives.size()
              << " images=" << model->images.size() << '\n';
    // One buffer for the lot: position and normal a vertex, with each
    // primitive's indices shifted past the vertices before it.
    std::vector<float> vertices;
    std::vector<uint32_t> indices;
    for (const auto& primitive : model->primitives) {
        // Where this part's vertices start, counted in vertices: eight floats
        // each, position, normal and texture coordinate.
        const uint32_t base = uint32_t(vertices.size() / 8);
        const size_t count = primitive.positions.size() / 3;
        const bool shaded = primitive.normals.size() == primitive.positions.size();
        ModelPart part;
        part.first = uint32_t(indices.size());
        part.count = uint32_t(primitive.indices.size());
        for (int channel = 0; channel < 4; ++channel) part.colour[channel] = primitive.colour[channel];
        // The last picture is the white one, which is what a part with no
        // picture of its own is painted with.
        part.picture = primitive.image < model->images.size() ? primitive.image : uint32_t(model->images.size());
        part.cutoff = primitive.alpha_cutoff;
        part.double_sided = primitive.double_sided;
        part.unlit = primitive.unlit;
        model_parts.push_back(part);
        for (size_t vertex = 0; vertex < count; ++vertex) {
            vertices.push_back(primitive.positions[vertex * 3]);
            vertices.push_back(primitive.positions[vertex * 3 + 1]);
            vertices.push_back(primitive.positions[vertex * 3 + 2]);
            vertices.push_back(shaded ? primitive.normals[vertex * 3] : 0.0f);
            vertices.push_back(shaded ? primitive.normals[vertex * 3 + 1] : 1.0f);
            vertices.push_back(shaded ? primitive.normals[vertex * 3 + 2] : 0.0f);
            const bool painted = primitive.texcoords.size() == primitive.positions.size() / 3 * 2;
            vertices.push_back(painted ? primitive.texcoords[vertex * 2] : 0.0f);
            vertices.push_back(painted ? primitive.texcoords[vertex * 2 + 1] : 0.0f);
        }
        for (const uint32_t index : primitive.indices) indices.push_back(base + index);
    }
    model_index_count = uint32_t(indices.size());
    if (!model_index_count) { model.reset(); return; }

    auto& device = graphics->device();
    const uint64_t vertex_bytes = vertices.size() * sizeof(float);
    const uint64_t index_bytes = indices.size() * sizeof(uint32_t);
    for (size_t slot = 0; slot < (third_list ? 3u : 2u); ++slot) {
        auto& group = model_vertices[slot];
        group.push_back(device.createBuffer(plume::RenderBufferDesc::UploadBuffer(vertex_bytes, plume::RenderBufferFlag::VERTEX)));
        if (!group.back()) { model.reset(); return; }
    }
    for (auto& buffer : model_indices)
        buffer = device.createBuffer(plume::RenderBufferDesc::UploadBuffer(index_bytes, plume::RenderBufferFlag::INDEX));
    if (!model_indices[0] || !model_indices[1]) { model.reset(); return; }
    // A reflected skeleton reverses winding. Keep both static index orders so
    // back-face culling and SV_IsFrontFace agree with the reflected normals.
    for (auto& buffer : model_indices) {
        void* const at = buffer->map();
        if (!at) { model.reset(); return; }
        std::memcpy(at, indices.data(), size_t(index_bytes));
        buffer->unmap();
        for (size_t i = 0; i + 2 < indices.size(); i += 3) std::swap(indices[i + 1], indices[i + 2]);
    }

    if (graphics->backend() == sfr::GraphicsBackend::vulkan) {
        model_vertex = device.createShader(model_vs_spirv, sizeof(model_vs_spirv), "vertexMain", plume::RenderShaderFormat::SPIRV);
        model_pixel = device.createShader(model_ps_spirv, sizeof(model_ps_spirv), "pixelMain", plume::RenderShaderFormat::SPIRV);
#ifdef _WIN32
    } else if (graphics->backend() == sfr::GraphicsBackend::d3d11) {
        model_vertex = device.createShader(model_vs_dxbc, sizeof(model_vs_dxbc), "vertexMain", plume::RenderShaderFormat::DXIL);
        model_pixel = device.createShader(model_ps_dxbc, sizeof(model_ps_dxbc), "pixelMain", plume::RenderShaderFormat::DXIL);
#endif
    } else {
        model_vertex = device.createShader(model_vs_dxil, sizeof(model_vs_dxil), "vertexMain", plume::RenderShaderFormat::DXIL);
        model_pixel = device.createShader(model_ps_dxil, sizeof(model_ps_dxil), "pixelMain", plume::RenderShaderFormat::DXIL);
    }
    plume::RenderPipelineLayoutBuilder layout;
    layout.begin(false, true);
    plume::RenderDescriptorSetBuilder pictures;
    pictures.begin();
    pictures.addTexture(0);
    pictures.end();
    layout.addDescriptorSet(pictures);
    plume::RenderDescriptorSetBuilder samplers;
    samplers.begin();
    samplers.addSampler(0);
    samplers.end();
    model_sampler = samplers.create(&device);
    layout.addDescriptorSet(samplers);
    layout.addPushConstant(0, 2, sizeof(float) * 28,
                           plume::RenderShaderStageFlag::VERTEX | plume::RenderShaderStageFlag::PIXEL);
    layout.end();
    model_layout = layout.create(&device);
    if (!model_vertex || !model_pixel || !model_layout || !model_sampler) { model.reset(); return; }

    plume::RenderSamplerDesc sampler_desc;
    sampler_desc.minFilter = plume::RenderFilter::LINEAR;
    sampler_desc.magFilter = plume::RenderFilter::LINEAR;
    // A VRM's texture coordinates run past the edge where a part is meant to
    // repeat, which is what its own sampler asks for.
    sampler_desc.addressU = plume::RenderTextureAddressMode::WRAP;
    sampler_desc.addressV = plume::RenderTextureAddressMode::WRAP;
    sampler_desc.addressW = plume::RenderTextureAddressMode::WRAP;
    model_sampler_object = device.createSampler(sampler_desc);
    if (!model_sampler_object) { model.reset(); return; }
    model_sampler->setSampler(0, model_sampler_object.get());

    // The pictures, uploaded once. This waits for the copy: it happens at
    // load, and the alternative is keeping the staging buffers alive for a
    // frame to save a wait nobody sees.
    {
        auto upload = graphics->queue().createCommandList();
        auto finished = device.createCommandFence();
        std::vector<std::unique_ptr<plume::RenderBuffer>> staging;
        if (!upload || !finished) { model.reset(); return; }
        sfr::DecodedImage white;
        white.width = white.height = 1;
        white.rgba = {255, 255, 255, 255};
        upload->begin();
        for (size_t index = 0; index <= model->images.size(); ++index) {
            const sfr::DecodedImage& picture = index < model->images.size() ? model->images[index] : white;
            auto texture = device.createTexture(plume::RenderTextureDesc::Texture2D(
                picture.width, picture.height, 1, plume::RenderFormat::R8G8B8A8_UNORM));
            // A row of a texture being copied starts on a 256 byte boundary.
            const uint32_t row_bytes = (picture.width * 4 + 255) & ~255u;
            auto buffer = device.createBuffer(
                plume::RenderBufferDesc::UploadBuffer(uint64_t(row_bytes) * picture.height));
            if (!texture || !buffer) { model.reset(); return; }
            if (auto* const at = static_cast<uint8_t*>(buffer->map())) {
                for (uint32_t row = 0; row < picture.height; ++row)
                    std::memcpy(at + uint64_t(row) * row_bytes, picture.rgba.data() + size_t(row) * picture.width * 4,
                                size_t(picture.width) * 4);
                buffer->unmap();
            }
            upload->barriers(plume::RenderBarrierStage::COPY,
                             plume::RenderTextureBarrier(texture.get(), plume::RenderTextureLayout::COPY_DEST));
            upload->copyTextureRegion(
                plume::RenderTextureCopyLocation::Subresource(texture.get()),
                plume::RenderTextureCopyLocation::PlacedFootprint(buffer.get(), plume::RenderFormat::R8G8B8A8_UNORM,
                                                                  picture.width, picture.height, 1, row_bytes / 4));
            upload->barriers(plume::RenderBarrierStage::GRAPHICS,
                             plume::RenderTextureBarrier(texture.get(), plume::RenderTextureLayout::SHADER_READ));
            auto view = texture->createTextureView(
                plume::RenderTextureViewDesc::Texture2D(plume::RenderFormat::R8G8B8A8_UNORM));
            auto set = pictures.create(&device);
            if (!view || !set) { model.reset(); return; }
            set->setTexture(0, texture.get(), plume::RenderTextureLayout::SHADER_READ, view.get());
            model_pictures.push_back(std::move(texture));
            model_picture_views.push_back(std::move(view));
            model_picture_sets.push_back(std::move(set));
            staging.push_back(std::move(buffer));
        }
        upload->end();
        graphics->queue().executeCommandLists(upload.get(), finished.get());
        graphics->queue().waitForCommandFence(finished.get());
    }

    const plume::RenderInputElement elements[3] = {
        plume::RenderInputElement("POSITION", 0, 0, plume::RenderFormat::R32G32B32_FLOAT, 0, 0),
        plume::RenderInputElement("NORMAL", 0, 1, plume::RenderFormat::R32G32B32_FLOAT, 0, 12),
        plume::RenderInputElement("TEXCOORD", 0, 2, plume::RenderFormat::R32G32_FLOAT, 0, 24)};
    const plume::RenderInputSlot slot(0, sizeof(float) * 8);
    plume::RenderGraphicsPipelineDesc pipeline_desc;
    pipeline_desc.pipelineLayout = model_layout.get();
    pipeline_desc.vertexShader = model_vertex.get();
    pipeline_desc.pixelShader = model_pixel.get();
    pipeline_desc.inputElements = elements;
    pipeline_desc.inputElementsCount = 3;
    pipeline_desc.inputSlots = &slot;
    pipeline_desc.inputSlotsCount = 1;
    pipeline_desc.primitiveTopology = plume::RenderPrimitiveTopology::TRIANGLE_LIST;
    // Back faces are dropped, so the model's own far side does not draw over
    // its near one: glTF winds its front faces counter-clockwise.
    // SFR_AVATAR_MODEL_FLAT keeps them, for telling a winding problem from a
    // placement one.
    static const bool flat = [] {
        const char* const text = std::getenv("SFR_AVATAR_MODEL_FLAT");
        return text && *text && *text != '0';
    }();
    pipeline_desc.cullMode = flat ? plume::RenderCullMode::NONE : plume::RenderCullMode::BACK;
    // Share the scene depth so later scenery cannot overwrite the rider.
    // The title uses reversed depth in races; normal viewports are also valid.
    static const bool flatten_depth = [] {
        const char* const text = std::getenv("SFR_AVATAR_MODEL_NO_DEPTH");
        return text && *text && *text != '0';
    }();
    pipeline_desc.depthEnabled = !flatten_depth;
    pipeline_desc.depthWriteEnabled = !flatten_depth;
    // Nearer is smaller: this projection puts the near plane at zero and
    // everything beyond it between there and one.
    pipeline_desc.depthFunction = plume::RenderComparisonFunction::LESS;
    pipeline_desc.renderTargetCount = 1;
    // The game's own frame, not the swap chain: its colour and depth formats.
    pipeline_desc.renderTargetFormat[0] = plume::RenderFormat::B8G8R8A8_UNORM;
    pipeline_desc.depthTargetFormat = graphics->depth_format();
    pipeline_desc.depthClipEnabled = graphics->clips_depth();
    pipeline_desc.renderTargetBlend[0] = plume::RenderBlendDesc::Copy();
    model_pipeline = device.createGraphicsPipeline(pipeline_desc);
    pipeline_desc.cullMode = plume::RenderCullMode::NONE;
    model_double_sided_pipeline = device.createGraphicsPipeline(pipeline_desc);
    pipeline_desc.depthFunction = plume::RenderComparisonFunction::GREATER;
    model_reverse_double_sided_pipeline = device.createGraphicsPipeline(pipeline_desc);
    pipeline_desc.cullMode = flat ? plume::RenderCullMode::NONE : plume::RenderCullMode::BACK;
    model_reverse_pipeline = device.createGraphicsPipeline(pipeline_desc);
    if (!model_pipeline || !model_double_sided_pipeline || !model_reverse_pipeline || !model_reverse_double_sided_pipeline) {
        model_pipeline.reset(); model.reset(); return;
    }
    std::cerr << "NATIVE_MODEL loaded primitives=" << model->primitives.size() << " vertices=" << model->vertices
              << " triangles=" << model->triangles << " height=" << (model->highest[1] - model->lowest[1])
              << " pictures=" << model->images.size() << '\n';
}

// Use this frame's actual Avatar world and camera transforms.
void NativePresentation::Impl::draw_model(const AvatarFrameTransform& frame) {
    if (frame.present != model_present) {
        model_present = frame.present;
        model_vertex_slot = (model_vertex_slot + 1) % (third_list ? 3 : 2);
        model_draw_index = 0;
    }
    auto& group = model_vertices[model_vertex_slot];
    if (model_draw_index == group.size()) {
        group.push_back(graphics->device().createBuffer(plume::RenderBufferDesc::UploadBuffer(
            model->vertices * 8 * sizeof(float), plume::RenderBufferFlag::VERTEX)));
    }
    auto* buffer = group[model_draw_index++].get();
    if (!buffer) return;
    // Rebuild from bind data even on invalid poses: another player's pose
    // must not become the fallback for this rider.
    AvatarPose pose = frame.pose;
    if (!model_animation_enabled || !pose.valid) { pose = {}; pose.valid = true; }
    bool posed = pose_gltf_model(*model, pose);
    if (!posed && model->rig) {
        pose = {}; pose.valid = true;
        posed = pose_gltf_model(*model, pose);
    }
    model_mirrored = posed && pose.mirrored;
    auto* destination = static_cast<float*>(buffer->map());
    if (!destination) return;
    for (const auto& primitive : model->primitives) {
        const size_t count = primitive.positions.size() / 3;
        for (size_t vertex = 0; vertex < count; ++vertex) {
            for (size_t axis = 0; axis < 3; ++axis) *destination++ = primitive.positions[vertex * 3 + axis];
            for (size_t axis = 0; axis < 3; ++axis)
                *destination++ = primitive.normals.size() == count * 3 ? primitive.normals[vertex * 3 + axis] : (axis == 1 ? 1.f : 0.f);
            for (size_t axis = 0; axis < 2; ++axis)
                *destination++ = primitive.texcoords.size() == count * 2 ? primitive.texcoords[vertex * 2 + axis] : 0.f;
        }
    }
    buffer->unmap();
    const float scale = avatar_model_scale();
    // VRM vertices are in metres, with their lowest point on the rider's
    // local origin. Use the exact Avatar world/view/projection from this frame.
    std::array<float, 28> constants{};
    const auto transform = avatar_model_to_clip(frame.world, frame.view, frame.projection,
                                                scale, model->ground_y);
    std::copy(transform.begin(), transform.end(), constants.begin());
    constants[16] = 0.4f; constants[17] = -0.7f; constants[18] = 0.6f; constants[19] = 0.45f;
    command_list->setGraphicsPipelineLayout(model_layout.get());
    const auto& viewport = raster_state->viewport();
    const bool reversed = viewport.minDepth > viewport.maxDepth;
    const auto* single_sided = reversed ? model_reverse_pipeline.get() : model_pipeline.get();
    const auto* double_sided = reversed ? model_reverse_double_sided_pipeline.get() : model_double_sided_pipeline.get();
    command_list->setPipeline(single_sided);
    const plume::RenderVertexBufferView vertex_view(plume::RenderBufferReference(buffer, 0),
                                                    uint32_t(model->vertices * 8 * sizeof(float)));
    const plume::RenderInputSlot slot(0, sizeof(float) * 8);
    command_list->setVertexBuffers(0, &vertex_view, 1, &slot);
    const plume::RenderIndexBufferView index_view(plume::RenderBufferReference(model_indices[model_mirrored ? 1 : 0].get(), 0),
                                                  model_index_count * uint32_t(sizeof(uint32_t)),
                                                  plume::RenderFormat::R32_UINT);
    command_list->setIndexBuffer(&index_view);
    command_list->setGraphicsDescriptorSet(model_sampler.get(), 1);
    for (const ModelPart& part : model_parts) {
        if (!part.count || part.picture >= model_picture_sets.size()) continue;
        command_list->setPipeline(part.double_sided ? double_sided : single_sided);
        for (int channel = 0; channel < 4; ++channel) constants[20 + size_t(channel)] = part.colour[channel];
        constants[24] = part.cutoff;
        constants[25] = part.unlit ? 1.0f : 0.0f;
        constants[26] = raster_state->flips_depth() ? 1.0f : 0.0f;
        command_list->setGraphicsDescriptorSet(model_picture_sets[part.picture].get(), 0);
        command_list->setGraphicsPushConstants(0, constants.data());
        command_list->drawIndexedInstanced(part.count, 1, part.first, 0, 0);
    }
}

void NativePresentation::Impl::build_blit_targets() {
    blit_targets.clear();
    for (uint32_t i = 0; i < swap_chain->getTextureCount(); ++i) {
        const plume::RenderTexture* attachment = swap_chain->getTexture(i);
        plume::RenderFramebufferDesc target(&attachment, 1);
        blit_targets.push_back(graphics->device().createFramebuffer(target));
        if (!blit_targets.back()) unavailable("blit render target");
    }
}

NativePresentation::NativePresentation(NativeGraphics& graphics, uint32_t width, uint32_t height) {
    if (width == 0 || height == 0 || width > 8192 || height > 8192)
        throw std::invalid_argument("native presentation dimensions must be between 1 and 8192");

    auto implementation = std::make_unique<Impl>();
    implementation->graphics = &graphics;
    implementation->width = width;
    implementation->height = height;
    // Any whole percent in render_scale.h's range, lowered when the scaled
    // targets would exceed the largest side the renderer creates.
    const char* scale_setting = std::getenv("SFR_RENDER_SCALE");
    bool valid = true;
    const uint32_t requested = render_scale::parse_percent(scale_setting, &valid);
    if (!valid) std::cerr << "NATIVE_RENDER_SCALE invalid=" << scale_setting << " fallback=" << requested << '\n';
    const uint32_t percent = render_scale::fit_percent(requested, width, height);
    implementation->render_width = render_scale::scaled_extent(width, percent);
    implementation->render_height = render_scale::scaled_extent(height, percent);
    if (implementation->render_width > render_scale::max_extent || implementation->render_height > render_scale::max_extent)
        throw std::invalid_argument("scaled native presentation dimensions exceed 8192");
    std::cerr << "NATIVE_RENDER_SCALE percent=" << percent << " logical=" << width << 'x' << height
              << " physical=" << implementation->render_width << 'x' << implementation->render_height;
    if (percent != requested) std::cerr << " requested=" << requested;
    std::cerr << '\n';

    const bool d3d12 = graphics.backend() == GraphicsBackend::d3d12;
#ifdef _WIN32
    if (d3d12) {
        auto* native_device = static_cast<plume::D3D12Device*>(&graphics.device());
        auto* native_queue = static_cast<plume::D3D12CommandQueue*>(&graphics.queue());
        if (!native_device->d3d || !native_device->allocator || !native_queue->d3d)
            throw std::runtime_error("native graphics has unavailable D3D12 handles");
    }
#endif
    // Each step is named before it runs: a driver that dies inside one
    // leaves the log at its name (Issue #1, a Mali-G57 that stops silently here).
    const auto step = [](const char* name) { std::cerr << "NATIVE_PRESENTATION step=" << name << '\n'; };
    step("raster_state");
    implementation->raster_state = std::make_unique<NativeRasterState>(graphics, width, height);
#ifdef _WIN32
    if (graphics.backend() != GraphicsBackend::vulkan && !implementation->raster_state->inverted_depth_supported()) {
        const bool d3d11 = graphics.backend() == GraphicsBackend::d3d11;
        const std::array<std::pair<const unsigned char*, size_t>, 3> code{{
            d3d11 ? std::pair<const unsigned char*, size_t>{depth_flip_point_gs_dxbc, sizeof(depth_flip_point_gs_dxbc)}
                  : std::pair<const unsigned char*, size_t>{depth_flip_point_gs_dxil, sizeof(depth_flip_point_gs_dxil)},
            d3d11 ? std::pair<const unsigned char*, size_t>{depth_flip_line_gs_dxbc, sizeof(depth_flip_line_gs_dxbc)}
                  : std::pair<const unsigned char*, size_t>{depth_flip_line_gs_dxil, sizeof(depth_flip_line_gs_dxil)},
            d3d11 ? std::pair<const unsigned char*, size_t>{depth_flip_triangle_gs_dxbc, sizeof(depth_flip_triangle_gs_dxbc)}
                  : std::pair<const unsigned char*, size_t>{depth_flip_triangle_gs_dxil, sizeof(depth_flip_triangle_gs_dxil)}}};
        const char* entries[] = {"pointMain", "lineMain", "triangleMain"};
        for (size_t i = 0; i < code.size(); ++i) {
            implementation->depth_flip_shaders[i] = graphics.device().createShader(
                code[i].first, code[i].second, entries[i], plume::RenderShaderFormat::DXIL);
            if (!implementation->depth_flip_shaders[i]) unavailable("depth flip geometry shader");
        }
    }
#endif
    step("window");

#ifdef _WIN32
    ensure_window_class();
#endif
    // The window (and swap chain) size is the player's; the game draws at
    // width x height and present scales it in (SFR_WINDOW_WIDTH/HEIGHT).
    const auto setting = [](const char* name, uint32_t fallback) {
        const char* text = std::getenv(name);
        const unsigned long value = text ? std::strtoul(text, nullptr, 10) : 0;
        return value >= 160 && value <= 16384 ? uint32_t(value) : fallback;
    };
    const uint32_t window_width = setting("SFR_WINDOW_WIDTH", width);
    const uint32_t window_height = setting("SFR_WINDOW_HEIGHT", height);
#ifdef _WIN32
    RECT bounds{0, 0, static_cast<LONG>(window_width), static_cast<LONG>(window_height)};
    constexpr DWORD style = windowed_style;
    if (!AdjustWindowRectEx(&bounds, style, FALSE, 0)) unavailable("window bounds");
    implementation->window_thread = std::make_unique<WindowThread>(
        style, bounds.right - bounds.left, bounds.bottom - bounds.top, &implementation->close_requested);
    implementation->window = implementation->window_thread->window();
    sfr::set_game_window(implementation->window);  // its title: title_stats.h
    // A player on a Kinect or a webcam touches neither keyboard nor mouse, so
    // Windows took the game for idle and turned the display off (Issue #97).
    // SDL keeps the display on by itself on Linux and Android.
    if (implementation->window) SetThreadExecutionState(ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED);
#else
    // The window Plume's Vulkan instance was made for (NativeGraphics).
    implementation->window = static_cast<SDL_Window*>(graphics.host_window());
    if (implementation->window) {
        SDL_SetWindowSize(implementation->window, int(window_width), int(window_height));
        SDL_SetWindowPosition(implementation->window, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
        const char* driver = SDL_GetCurrentVideoDriver();
        implementation->wayland = driver && std::string_view(driver) == "wayland";
    }
#endif
    if (!implementation->window) unavailable("window");

#ifdef __ANDROID__
    // Plume draws into the window's ANativeWindow on Android.
    SDL_SysWMinfo system{};
    SDL_VERSION(&system.version);
    if (!SDL_GetWindowWMInfo(implementation->window, &system) || !system.info.android.window) unavailable("native window");
    plume::RenderWindow render_window = system.info.android.window;
#elif defined(__APPLE__)
    // MoltenVK draws into a CAMetalLayer: SDL makes a Metal view for it.
    SDL_SysWMinfo system{};
    SDL_VERSION(&system.version);
    if (!SDL_GetWindowWMInfo(implementation->window, &system)) unavailable("native window");
    SDL_MetalView view = SDL_Metal_CreateView(implementation->window);
    if (!view) unavailable("Metal view");
#ifdef SFR_IOS
    plume::RenderWindow render_window{(void*)system.info.uikit.window, SDL_Metal_GetLayer(view)};
    implementation->render_window = render_window;
#else
    plume::RenderWindow render_window{(void*)system.info.cocoa.window, SDL_Metal_GetLayer(view)};
#endif
#else
    plume::RenderWindow render_window = implementation->window;
#endif
    step("swap_chain");
    implementation->swap_chain = graphics.queue().createSwapChain(
        render_window, 3, swap_chain_format, 2);
    if (!implementation->swap_chain) unavailable("swap chain wrapper");
#ifdef _WIN32
    if (d3d12) {
        auto* native_swap_chain = static_cast<plume::D3D12SwapChain*>(implementation->swap_chain.get());
        if (!native_swap_chain->d3d) {
            native_swap_chain->textureCount = static_cast<uint32_t>(native_swap_chain->textures.size());
            unavailable("D3D12 swap chain");
        }
        if (native_swap_chain->textures.size() != 3) unavailable("D3D12 swap chain");
        for (const auto& texture : native_swap_chain->textures)
            if (!texture.d3d) unavailable("D3D12 swap-chain texture");
        // DXGI watches a swap chain's window through its message queue,
        // which is now the window's own thread (WindowThread): the first
        // present here and DXGI's handling there waited for each other, and
        // the game never drew. Alt+Enter is the game's own and full screen is
        // a borderless window, so DXGI is told not to watch at all.
        IDXGIFactory* factory = nullptr;
        if (SUCCEEDED(native_swap_chain->d3d->GetParent(IID_PPV_ARGS(&factory)))) {
            factory->MakeWindowAssociation(implementation->window, DXGI_MWA_NO_WINDOW_CHANGES | DXGI_MWA_NO_ALT_ENTER);
            factory->Release();
        }
    }
#endif
    if (!d3d12) {
        // Plume's Vulkan swap chain makes its images at the first resize.
        step("swap_chain_images");
        if (!implementation->swap_chain->resize()) unavailable("Vulkan swap chain images");
        implementation->rebuild_swap_chain_sync();
    }
    if (implementation->swap_chain->isEmpty() || implementation->swap_chain->getTextureCount() < 2)
        unavailable("swap chain");
    // Off unless asked for (Plume's Vulkan swap chain starts with it on).
    const char* vsync = std::getenv("SFR_VSYNC");
    implementation->swap_chain->setVsyncEnabled(vsync && *vsync == '1');
#ifdef __ANDROID__
    // A phone always plays on the whole display, in SDL's immersive mode, so
    // the status and navigation bars do not cover the game (Issue #118). The
    // launcher used to save fullscreen=0, and Android has no switch for it.
    implementation->start_fullscreen = true;
#else
    if (const char* fullscreen = std::getenv("SFR_FULLSCREEN"); fullscreen && *fullscreen == '1')
        implementation->start_fullscreen = true;
#endif

    step("targets");
    implementation->make_targets();
    step("framebuffer");
    implementation->command_list = graphics.queue().createCommandList();
    implementation->fence = graphics.device().createCommandFence();
    implementation->spare_list = graphics.queue().createCommandList();
    implementation->spare_fence = graphics.device().createCommandFence();
    if (!implementation->spare_list || !implementation->spare_fence) unavailable("spare command list");
    if (Impl::keep_count() && implementation->present_async_enabled() &&
        (graphics.backend() == GraphicsBackend::d3d12 || graphics.backend() == GraphicsBackend::vulkan)) {
        auto& impl = *implementation;
        impl.third_list = graphics.queue().createCommandList();
        impl.third_fence = graphics.device().createCommandFence();
        for (auto& list : impl.present_lists) list = graphics.queue().createCommandList();
        impl.run_before = graphics.queue().createCommandList();
        impl.run_after = graphics.queue().createCommandList();
        impl.run_fence = graphics.device().createCommandFence();
        impl.run_timer = graphics.device().createQueryPool(2);
        if (!impl.third_list || !impl.third_fence || !impl.present_lists[0] || !impl.present_lists[1] ||
            !impl.run_before || !impl.run_after || !impl.run_fence)
            unavailable("kept frame command lists");
        std::cerr << "INTERP_KEEP on runs=" << Impl::keep_count()
                  << (sfr::pacing::probe_enabled() ? " (as planned by the pacer)" : "") << '\n';
        impl.blending = sfr::interp::blend_enabled();
        if (impl.blending) std::cerr << "INTERP_BLEND on\n";
        impl.pace_present = impl.blending && sfr::pacing::present_enabled();
        if (impl.pace_present) {
            for (size_t i = 0; i < impl.show_lists.size(); ++i) {
                impl.show_lists[i] = graphics.queue().createCommandList();
                impl.show_fences[i] = graphics.device().createCommandFence();
                if (!impl.show_lists[i] || !impl.show_fences[i]) unavailable("paced present command lists");
            }
            impl.run_restore = graphics.queue().createCommandList();
            impl.restore_fence = graphics.device().createCommandFence();
            impl.stamp_list = graphics.queue().createCommandList();
            impl.frame_timer = graphics.device().createQueryPool(2);
            if (!impl.run_restore || !impl.restore_fence || !impl.stamp_list) unavailable("paced present command lists");
#ifdef _WIN32
            // One paced Present in flight at most (pace_room); nothing waits
            // for this object outside the pacer.
            if (d3d12) static_cast<plume::D3D12SwapChain*>(impl.swap_chain.get())->d3d->SetMaximumFrameLatency(1);
#endif
            std::cerr << "INTERP_PRESENT on\n";
        }
    } else if (sfr::pacing::present_enabled()) {
        std::cerr << "INTERP_PRESENT off: it needs the present thread and D3D12 or Vulkan\n";
    } else if (sfr::interp::blend_enabled()) {
        std::cerr << "INTERP_BLEND off: it runs kept frames (SFR_INTERP_KEEP, the present thread, D3D12 or Vulkan)\n";
    }
    if (!implementation->command_list) unavailable("command list");
    if (!implementation->fence) unavailable("command fence");
#ifdef _WIN32
    if (d3d12) {
        const auto* native_commands = static_cast<plume::D3D12CommandList*>(implementation->command_list.get());
        if (!native_commands->d3d || !native_commands->commandAllocator) unavailable("command list");
        const auto* native_fence = static_cast<plume::D3D12CommandFence*>(implementation->fence.get());
        if (!native_fence->d3d || !native_fence->fenceEvent) unavailable("command fence");
    }
#endif
    // The render size follows the window from here on (window_resize.h).
    implementation->render_percent = percent;
    implementation->render_size = sfr::window_resize::parse_render_size(std::getenv("SFR_RENDER_SIZE"));
    implementation->settle = sfr::window_resize::Settle(implementation->swap_chain->getWidth(),
                                                        implementation->swap_chain->getHeight());
    if (implementation->render_size)
        std::cerr << "NATIVE_RENDER_SIZE follows_window=1 render_size=" << *implementation->render_size << '\n';
    if (const char* script = std::getenv("SFR_TEST_WINDOW_RESIZE"); script && *script) {
        implementation->resize_script = sfr::window_resize::parse_script(script);
        std::cerr << "NATIVE_TEST_WINDOW_RESIZE steps=" << implementation->resize_script.size() << '\n';
    }
    step("ready");
    implementation->ready = true;
    impl_ = std::move(implementation);
}

void NativePresentation::Impl::make_targets() {
    auto& device = graphics->device();
    color = device.createTexture(plume::RenderTextureDesc::ColorTarget(render_width, render_height, plume::RenderFormat::B8G8R8A8_UNORM));
    depth = device.createTexture(plume::RenderTextureDesc::DepthTarget(render_width, render_height, graphics->depth_format()));
    if (!color) unavailable("color texture");
    if (!depth) unavailable("depth texture");
#ifdef _WIN32
    const bool d3d12 = graphics->backend() == GraphicsBackend::d3d12;
    if (d3d12 && (!static_cast<plume::D3D12Texture*>(color.get())->d3d || !static_cast<plume::D3D12Texture*>(depth.get())->d3d))
        unavailable("D3D12 color or depth texture");
#endif
    const plume::RenderTexture* color_attachment = color.get();
    framebuffer = device.createFramebuffer(plume::RenderFramebufferDesc(&color_attachment, 1, depth.get()));
    if (!framebuffer) unavailable("framebuffer");
    if (framebuffer->getWidth() != render_width || framebuffer->getHeight() != render_height) unavailable("framebuffer");
#ifdef _WIN32
    if (d3d12) {
        const auto* native_framebuffer = static_cast<plume::D3D12Framebuffer*>(framebuffer.get());
        if (native_framebuffer->colorHandles.size() != 1 || !native_framebuffer->colorHandles[0].ptr ||
            !native_framebuffer->depthHandle.ptr)
            unavailable("D3D12 framebuffer");
    }
#endif
}

void NativePresentation::Impl::run_resize_script() {
    const uint64_t present = ++present_count;
    while (resize_step < resize_script.size() && resize_script[resize_step].present <= present) {
        const auto& step = resize_script[resize_step++];
        using Action = sfr::window_resize::ScriptStep::Action;
        std::cerr << "NATIVE_TEST_WINDOW_RESIZE present=" << present << " step=" << resize_step << ' ';
        switch (step.action) {
        case Action::size: std::cerr << step.width << 'x' << step.height; break;
        case Action::minimize: std::cerr << "min"; break;
        case Action::restore: std::cerr << "restore"; break;
        case Action::fullscreen: std::cerr << "full"; break;
        case Action::windowed: std::cerr << "window"; break;
        }
        std::cerr << '\n';
#ifdef _WIN32
        // Asked of the window's own thread, without making it the active window.
        switch (step.action) {
        case Action::size: PostMessageW(window, test_size_message, WPARAM(step.width), LPARAM(step.height)); break;
        case Action::minimize: ShowWindowAsync(window, SW_SHOWMINNOACTIVE); break;
        case Action::restore: ShowWindowAsync(window, SW_SHOWNOACTIVATE); break;
        case Action::fullscreen: PostMessageW(window, test_fullscreen_message, 1, 0); break;
        case Action::windowed: PostMessageW(window, test_fullscreen_message, 0, 0); break;
        }
#else
        switch (step.action) {
        case Action::size: SDL_SetWindowSize(window, int(step.width), int(step.height)); break;
        case Action::minimize: SDL_MinimizeWindow(window); break;
        case Action::restore: SDL_RestoreWindow(window); break;
        case Action::fullscreen: set_fullscreen(window, true); break;
        case Action::windowed: set_fullscreen(window, false); break;
        }
#endif
    }
}

void NativePresentation::Impl::follow_window(uint32_t out_width, uint32_t out_height) {
    if (!render_size) return;
#ifdef _WIN32
    const bool dragging = window_sizing.load(std::memory_order_relaxed);
#else
    const bool dragging = false;
#endif
    const auto size = settle.update(out_width, out_height, dragging, sfr::window_resize::Settle::clock::now());
    if (!size) return;
    const uint32_t percent = sfr::window_resize::percent_for(size->second, *render_size, width, height);
    std::cerr << "NATIVE_RENDER_SIZE window=" << size->first << 'x' << size->second << " percent=" << percent
              << " was=" << render_percent << '\n';
    if (percent != render_percent) rescale(percent);
}

// The framebuffer and every render surface made again at another scale, at
// the end of a present: everything recorded so far has been submitted, and is
// waited for here, so nothing in flight still uses the old targets. The
// title's next draws make its surfaces again, at the new scale, as it names
// them (set_target); they start cleared, as after a start.
void NativePresentation::Impl::rescale(uint32_t percent) {
    const auto started = std::chrono::steady_clock::now();
    flush();
    graphics->wait_idle();
    // The renderer copies out what is still resolved from the surfaces (its
    // copies are recorded against the framebuffer, as between draws) and
    // lets go of its views of them; whatever it recorded is waited for too.
    target = nullptr;
    if (before_rescale) before_rescale();
    flush();
    graphics->wait_idle();
    bound = nullptr;
    deferred_clear.reset();
    surfaces.clear();
    blit_view.reset();
    framebuffer.reset();
    depth.reset();
    color.reset();
    const uint32_t old_width = render_width, old_height = render_height;
    render_width = render_scale::scaled_extent(width, percent);
    render_height = render_scale::scaled_extent(height, percent);
    render_percent = percent;
    make_targets();
    if (blit_texture) {
        blit_view = color->createTextureView(plume::RenderTextureViewDesc::Texture2D(plume::RenderFormat::B8G8R8A8_UNORM));
        if (!blit_view) unavailable("blit view");
        blit_texture->setTexture(0, color.get(), plume::RenderTextureLayout::SHADER_READ, blit_view.get());
    }
    ++list_generation;
    std::cerr << "NATIVE_RENDER_SCALE rescaled percent=" << percent << " logical=" << width << 'x' << height
              << " physical=" << render_width << 'x' << render_height << " was=" << old_width << 'x' << old_height
              << " ms=" << std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count()
              << '\n';
}

NativePresentation::~NativePresentation() = default;

uint32_t NativePresentation::width() const noexcept { return impl_->width; }
uint32_t NativePresentation::height() const noexcept { return impl_->height; }
uint32_t NativePresentation::render_width() const noexcept { return impl_->render_width; }
uint32_t NativePresentation::render_height() const noexcept { return impl_->render_height; }
plume::RenderRect NativePresentation::render_rectangle(const plume::RenderRect& rectangle) const {
    return impl_->render_rectangle(rectangle);
}
plume::RenderTexture& NativePresentation::color() { return *impl_->color; }
plume::RenderTexture& NativePresentation::depth() { return *impl_->depth; }

void NativePresentation::clear(const NativeClear& clear, std::span<const plume::RenderRect> rectangles) {
    impl_->refuse_during_gpu_wait();
    if (clear.color)
        for (float component : clear.color_value)
            if (!std::isfinite(component)) throw std::invalid_argument("clear color must be finite");
    if ((clear.depth || clear.stencil) &&
        (!std::isfinite(clear.depth_value) || clear.depth_value < 0.0f || clear.depth_value > 1.0f))
        throw std::invalid_argument("clear depth must be finite and between zero and one");
    const auto [logical_width, logical_height] = target_logical_size();
    for (const auto& rect : rectangles)
        if (rect.left < 0 || rect.top < 0 || rect.left >= rect.right || rect.top >= rect.bottom ||
            static_cast<uint32_t>(rect.right) > logical_width || static_cast<uint32_t>(rect.bottom) > logical_height)
            throw std::invalid_argument("clear rectangle is empty or outside the presentation bounds");
    if (!clear.color && !clear.depth && !clear.stencil) return;
    NativeClear effective = clear;
    uint8_t replaces = 0;
    const bool whole = rectangles.empty() || std::any_of(rectangles.begin(), rectangles.end(), [&, w = logical_width, h = logical_height](const auto& r) {
        return r.left <= 0 && r.top <= 0 && uint32_t(r.right) >= w && uint32_t(r.bottom) >= h;
    });
    if (auto* surface = impl_->target) {
        if (clear.stencil) surface->stencil_used = true;
        // A stencil nothing has used still holds zeros: clearing it to zero
        // with the depth changes nothing, and lets the clear replace both.
        if (whole && clear.depth && !clear.stencil && !surface->stencil_used) {
            effective.stencil = true;
            effective.stencil_value = 0;
        }
        if (whole) replaces = (effective.color ? 1 : 0) | (effective.depth && effective.stencil ? 2 : 0);
    } else if (whole && Impl::defer_clears()) {
        // All of the framebuffer: kept for its next use (defer_clears), on
        // top of what an earlier waiting clear does.
        auto& waiting = impl_->deferred_clear;
        if (!waiting) waiting.emplace();
        if (effective.color) { waiting->color = true; waiting->color_value = effective.color_value; }
        if (effective.depth) { waiting->depth = true; waiting->depth_value = effective.depth_value; }
        if (effective.stencil) { waiting->stencil = true; waiting->stencil_value = effective.stencil_value; }
        if (pass_trace_active())
            std::cerr << "PASS_TRACE clear target=fb deferred color=" << effective.color << " depth=" << effective.depth
                      << " stencil=" << effective.stencil << '\n';
        return;
    } else {
        impl_->emit_deferred_clear();
    }

    std::vector<plume::RenderRect> scaled;
    if (!rectangles.empty()) {
        scaled.reserve(rectangles.size());
        for (const auto& rectangle : rectangles) {
            const auto rect = impl_->target_rectangle(rectangle);
            if (rect.left < rect.right && rect.top < rect.bottom) scaled.push_back(rect);
        }
        // A subpixel logical rectangle may vanish at a lower scale. An empty
        // rectangle array means full clear to Plume, so do not submit it.
        if (scaled.empty()) return;
        rectangles = scaled;
    }

    if (pass_trace_active())
        std::cerr << "PASS_TRACE clear target=" << target_trace_name() << " color=" << effective.color
                  << " depth=" << effective.depth << " stencil=" << effective.stencil << " rects=" << rectangles.size()
                  << " whole=" << whole << " replaces=" << int(replaces) << '\n';
    impl_->write_replaces = replaces;
    impl_->prepare_write();
    impl_->write_replaces = 0;
    impl_->enqueue_clear(effective, rectangles);
}

void NativePresentation::record_async_raw(RecordFunction function, const void* payload, size_t bytes) {
    impl_->refuse_during_gpu_wait();
    impl_->enqueue(function, payload, bytes);
}

void NativePresentation::record(const std::function<void(plume::RenderCommandList&)>& body) {
    impl_->refuse_during_gpu_wait();
    if (!impl_->target) impl_->emit_deferred_clear();
    impl_->prepare_write();
    impl_->drain();
    impl_->ensure_open();
    impl_->bind(impl_->target);
    impl_->apply_raster();
    body(*impl_->command_list);
}

void NativePresentation::flush() {
    // What was asked for is submitted, a waiting clear too.
    impl_->emit_deferred_clear();
    impl_->flush();
}

uint64_t NativePresentation::list_generation() const { return impl_->list_generation; }

void NativePresentation::set_gpu_wait(std::function<void(const std::function<void()>&)> wait) {
    Impl::gpu_wait() = std::move(wait);
}

void NativePresentation::after_flush(std::function<void(bool)> callback) {
    impl_->after_flush.push_back(std::move(callback));
}

void NativePresentation::before_submit(std::function<void()> callback) {
    impl_->before_submit.push_back(std::move(callback));
}

void NativePresentation::set_before_rescale(std::function<void()> callback) {
    impl_->before_rescale = std::move(callback);
}

void NativePresentation::clear_before_submit() { impl_->before_submit.clear(); }

void NativePresentation::clear_after_flush() { impl_->after_flush.clear(); }

void NativePresentation::set_raster_state(const plume::RenderViewport& viewport, const plume::RenderRect& scissor) {
    // Applied by the next recorded draw or clear.
    impl_->raster_state->set(viewport, scissor);
}

const NativeRasterState& NativePresentation::raster_state() const noexcept { return *impl_->raster_state; }

const plume::RenderShader* NativePresentation::depth_flip_shader(plume::RenderPrimitiveTopology topology) const noexcept {
    switch (depth_flip_stage(topology)) {
    case DepthFlipStage::point: return impl_->depth_flip_shaders[0].get();
    case DepthFlipStage::line: return impl_->depth_flip_shaders[1].get();
    case DepthFlipStage::triangle: return impl_->depth_flip_shaders[2].get();
    default: return nullptr;
    }
}

void NativePresentation::set_target(uint64_t key, uint32_t surface_width, uint32_t surface_height,
                                    uint32_t logical_width, uint32_t logical_height) {
    if (!key) {
        impl_->target = nullptr;
        return;
    }
    if (!surface_width || !surface_height || !logical_width || !logical_height)
        throw std::invalid_argument("render surface has no size");
    auto& slot = impl_->surfaces[key];
    if (!slot) {
        // The render thread reaches a target only through queued slots, which
        // take its pointer once it is complete; the map itself is the asker's.
        auto made = std::make_unique<Impl::SurfaceTarget>();
        // Scaled as the frame is; a surface larger than the frame stops at
        // the largest side (its own ratio maps the raster, scaled_raster).
        const auto pixels = [](uint32_t value, uint32_t render, uint32_t logical) {
            return std::clamp<uint32_t>(uint32_t((std::min<uint64_t>)((uint64_t(value) * render + logical / 2) / logical,
                                                                      render_scale::max_extent)),
                                        1u, render_scale::max_extent);
        };
        made->width = pixels(surface_width, impl_->render_width, impl_->width);
        made->height = pixels(surface_height, impl_->render_height, impl_->height);
        // The launcher's Shadow resolution: the title's shadow map (its one
        // 768x768 surface) at 1, 2 or 4 times its own size, whatever Render
        // Size is. Its resolves carry that ratio (target_own_scale).
        if (const uint32_t times = shadow_scale(); times && surface_width == 768 && surface_height == 768) {
            made->width = made->height = (std::min)(768u * times, render_scale::max_extent);
            made->own_ratio = {768.0f / float(made->width), 768.0f / float(made->height)};
            made->own_scale = made->width != pixels(surface_width, impl_->render_width, impl_->width);
        }
        auto& device = impl_->graphics->device();
        made->color = device.createTexture(
            plume::RenderTextureDesc::ColorTarget(made->width, made->height, plume::RenderFormat::B8G8R8A8_UNORM));
        made->depth = device.createTexture(
            plume::RenderTextureDesc::DepthTarget(made->width, made->height, impl_->graphics->depth_format()));
        if (!made->color || !made->depth) throw std::runtime_error("render surface texture creation failed");
        made->first_color = made->color.get();
        made->first_depth = made->depth.get();
        const plume::RenderTexture* attachment = made->color.get();
        made->framebuffer = device.createFramebuffer(plume::RenderFramebufferDesc(&attachment, 1, made->depth.get()));
        if (!made->framebuffer) throw std::runtime_error("render surface framebuffer creation failed");
        if (Impl::gpu_pass_timing())
            made->pass_category = impl_->pass_category("s" + std::to_string(surface_width) + 'x' + std::to_string(surface_height));
        static uint32_t reported = 0;
        if (reported++ < 64)
            std::cerr << "NATIVE_SURFACE_TARGET key=0x" << std::hex << key << std::dec << " surface=" << surface_width
                      << 'x' << surface_height << " pixels=" << made->width << 'x' << made->height
                      << " count=" << impl_->surfaces.size() << '\n';
        slot = std::move(made);
    }
    impl_->target = slot.get();
    impl_->target_logical_width = logical_width;
    impl_->target_logical_height = logical_height;
}

std::pair<uint32_t, uint32_t> NativePresentation::target_logical_size() const noexcept {
    return impl_->target ? std::pair{impl_->target_logical_width, impl_->target_logical_height}
                         : std::pair{impl_->width, impl_->height};
}

bool NativePresentation::target_is_surface() const noexcept { return impl_->target != nullptr; }

plume::RenderTexture& NativePresentation::target_color() {
    return impl_->target ? *impl_->target->color : *impl_->color;
}

plume::RenderTexture& NativePresentation::target_depth() {
    return impl_->target ? *impl_->target->depth : *impl_->depth;
}

const void* NativePresentation::target_identity() const noexcept { return impl_->target; }

std::optional<std::array<float, 2>> NativePresentation::target_own_scale() const noexcept {
    if (!impl_->target || !impl_->target->own_scale) return std::nullopt;
    return impl_->target->own_ratio;
}

uint32_t NativePresentation::shadow_scale() {
    static const uint32_t times = [] {
        const char* text = std::getenv("SFR_SHADOW_SCALE");
        const uint32_t value = text ? uint32_t(std::strtoul(text, nullptr, 10)) : 0;
        const uint32_t chosen = value == 1 || value == 2 || value == 4 ? value : 0u;
        std::cerr << "NATIVE_SHADOW_SCALE times=" << chosen << (chosen ? "" : " (follows Render Size)") << '\n';
        return chosen;
    }();
    return times;
}

void NativePresentation::mark_gpu_pass(const char* copy) {
    if (!Impl::gpu_pass_timing()) return;
    const uint16_t bound = impl_->bound_category();
    if (!copy) {
        impl_->mark_pass(bound);
        return;
    }
    if (*copy) {
        impl_->mark_pass(impl_->pass_category(copy));
        return;
    }
    // Charged to the target bound at the copy: the framebuffer's own copies
    // ("copy-fb") apart from those out of a render surface.
    auto& copies = impl_->copy_categories;
    if (copies.size() <= bound) copies.resize(bound + 1, 0);
    if (!copies[bound]) {
        std::string name;
        {
            std::lock_guard lock(impl_->pass_mutex);
            name = "copy-" + impl_->pass_names[bound];
        }
        copies[bound] = impl_->pass_category(name);
    }
    impl_->mark_pass(copies[bound]);
}

void NativePresentation::begin_non_writing_records() noexcept { ++impl_->non_writing; }
void NativePresentation::end_non_writing_records() noexcept { --impl_->non_writing; }

void NativePresentation::mark_target_read(bool color, bool depth) {
    if (impl_->target) impl_->target->reading |= (color ? 1 : 0) | (depth ? 2 : 0);
}

void NativePresentation::prepare_surface_write() {
    impl_->refuse_during_gpu_wait();
    impl_->prepare_write();
}

uint8_t NativePresentation::write_replaces() const noexcept { return impl_->write_replaces; }

void NativePresentation::note_stencil_use() noexcept {
    if (impl_->target) impl_->target->stencil_used = true;
}

bool NativePresentation::replace_target_attachment(bool depth, const std::function<bool(const plume::RenderTexture*)>& in_use) {
    auto* surface = impl_->target;
    if (!surface) return false;
    auto& attached = depth ? surface->depth : surface->color;
    auto& spares = depth ? surface->spare_depth : surface->spare_color;
    // Three in all: the attachment and two spares cover a surface resolved
    // twice a frame (the shadow pass), each resolve sampled until the next.
    constexpr size_t most_spares = 2;
    auto free = std::find_if(spares.begin(), spares.end(), [&](const auto& spare) { return !in_use(spare.get()); });
    if (free == spares.end()) {
        if (spares.size() >= most_spares) return false;
        auto& device = impl_->graphics->device();
        auto made = depth ? device.createTexture(plume::RenderTextureDesc::DepthTarget(surface->width, surface->height,
                                                                                       impl_->graphics->depth_format()))
                          : device.createTexture(plume::RenderTextureDesc::ColorTarget(surface->width, surface->height,
                                                                                       plume::RenderFormat::B8G8R8A8_UNORM));
        if (!made) return false;
        spares.push_back(std::move(made));
        free = spares.end() - 1;
    }
    std::swap(attached, *free);
    auto& framebuffer = surface->framebuffers[{surface->color.get(), surface->depth.get()}];
    if (!framebuffer) {
        const plume::RenderTexture* color = surface->color.get();
        framebuffer = impl_->graphics->device().createFramebuffer(plume::RenderFramebufferDesc(&color, 1, surface->depth.get()));
        if (!framebuffer) throw std::runtime_error("render surface framebuffer creation failed");
    }
    // Both attachments writable before they are bound (D3D12 checks a
    // framebuffer's layouts when it is set): a spare is new or was sampled,
    // and the other attachment may be laid out for a resolve of its own.
    // The texture taken off stays sampled: an earlier swap of the other
    // attachment may have made it writable.
    struct Attach {
        Impl::SurfaceTarget* surface;
        plume::RenderFramebuffer* framebuffer;
        plume::RenderTexture* color;
        plume::RenderTexture* depth;
        plume::RenderTexture* released;
        void operator()(plume::RenderCommandList& list, uint64_t) const {
            const std::array<plume::RenderTextureBarrier, 3> barriers{
                plume::RenderTextureBarrier(color, plume::RenderTextureLayout::COLOR_WRITE),
                plume::RenderTextureBarrier(depth, plume::RenderTextureLayout::DEPTH_WRITE),
                plume::RenderTextureBarrier(released, plume::RenderTextureLayout::SHADER_READ)};
            list.barriers(plume::RenderBarrierStage::GRAPHICS, barriers.data(), uint32_t(barriers.size()));
            surface->recording_framebuffer = framebuffer;
            list.setFramebuffer(framebuffer);
        }
    };
    impl_->enqueue_body(Attach{surface, framebuffer.get(), surface->color.get(), surface->depth.get(), free->get()});
    return true;
}

void NativePresentation::set_before_surface_write(std::function<void(const void*)> callback) {
    impl_->before_surface_write = std::move(callback);
}

namespace {
std::atomic<bool> pass_trace_on{false};
}
bool NativePresentation::pass_trace_active() noexcept { return pass_trace_on.load(std::memory_order_relaxed); }
void NativePresentation::pass_trace_frame(uint32_t present) noexcept {
    static const uint32_t traced = [] { const char* t = std::getenv("SFR_PASS_TRACE"); return t ? uint32_t(std::strtoul(t, nullptr, 10)) : 0u; }();
    pass_trace_on.store(traced && present == traced, std::memory_order_relaxed);
}
std::string NativePresentation::target_trace_name() const {
    if (!impl_->target) return "fb";
    char name[64];
    std::snprintf(name, sizeof name, "s%ux%u@%p", impl_->target->width, impl_->target->height, static_cast<const void*>(impl_->target));
    return name;
}

std::pair<uint32_t, uint32_t> NativePresentation::target_size() const noexcept {
    return impl_->target ? std::pair{impl_->target->width, impl_->target->height}
                         : std::pair{impl_->render_width, impl_->render_height};
}

float NativePresentation::presented_aspect() const noexcept { return impl_->presented_aspect; }
void NativePresentation::set_corner_anchor(bool anchored) noexcept {
    impl_->corner_anchor.store(anchored, std::memory_order_relaxed);
}
void NativePresentation::set_crop_to_window(bool crop) noexcept {
    impl_->crop_to_window.store(crop, std::memory_order_relaxed);
}
uint32_t NativePresentation::shown_width() const noexcept {
    const uint32_t shown = impl_->shown_width.load(std::memory_order_relaxed);
    return shown ? shown : impl_->width;
}

std::pair<uint32_t, uint32_t> NativePresentation::presented_area() const noexcept {
    return impl_->presented_area.first ? impl_->presented_area : std::pair{impl_->width, impl_->height};
}

std::vector<uint8_t> NativePresentation::readback_color() {
    impl_->emit_deferred_clear();
    constexpr uint32_t bytes_per_pixel = 4;
    if (impl_->graphics->backend() == GraphicsBackend::vulkan) {
        // Plume copies buffers into textures only; the other way is native.
        const uint64_t row_pitch = uint64_t(impl_->render_width) * bytes_per_pixel;
        auto buffer = impl_->graphics->device().createBuffer(plume::RenderBufferDesc::ReadbackBuffer(row_pitch * impl_->render_height));
        if (!buffer) unavailable("readback buffer");
        impl_->flush();
        impl_->begin_list();
        impl_->command_list->barriers(plume::RenderBarrierStage::COPY,
            plume::RenderTextureBarrier(impl_->color.get(), plume::RenderTextureLayout::COPY_SOURCE));
        VkBufferImageCopy region{};
        region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        region.imageSubresource.layerCount = 1;
        region.imageExtent = {impl_->render_width, impl_->render_height, 1};
        vkCmdCopyImageToBuffer(static_cast<plume::VulkanCommandList*>(impl_->command_list.get())->vk,
                               static_cast<plume::VulkanTexture*>(impl_->color.get())->vk,
                               VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                               static_cast<plume::VulkanBuffer*>(buffer.get())->vk, 1, &region);
        impl_->command_list->barriers(plume::RenderBarrierStage::GRAPHICS,
            plume::RenderTextureBarrier(impl_->color.get(), plume::RenderTextureLayout::COLOR_WRITE));
        impl_->end_list();
        impl_->execute();
        const auto* mapped = static_cast<const uint8_t*>(buffer->map());
        if (!mapped) unavailable("mapped readback buffer");
        std::vector<uint8_t> result(mapped, mapped + row_pitch * impl_->render_height);
        buffer->unmap();
        return result;
    }
#ifndef _WIN32
    throw std::logic_error("native presentation readback: no D3D12 here");
#else
    if (impl_->graphics->backend() == GraphicsBackend::d3d11) {
        // Plume's own copy into a readback footprint (the backend maps a
        // staging texture as it replays the list).
        const uint64_t row_pitch = uint64_t(impl_->render_width) * bytes_per_pixel;
        auto buffer = impl_->graphics->device().createBuffer(plume::RenderBufferDesc::ReadbackBuffer(row_pitch * impl_->render_height));
        if (!buffer) unavailable("readback buffer");
        impl_->flush();
        impl_->begin_list();
        impl_->command_list->copyTextureRegion(
            plume::RenderTextureCopyLocation::PlacedFootprint(buffer.get(), plume::RenderFormat::B8G8R8A8_UNORM,
                                                              impl_->render_width, impl_->render_height, 1,
                                                              impl_->render_width),
            plume::RenderTextureCopyLocation::Subresource(impl_->color.get()));
        impl_->end_list();
        impl_->execute();
        const auto* mapped = static_cast<const uint8_t*>(buffer->map());
        if (!mapped) unavailable("mapped readback buffer");
        std::vector<uint8_t> result(mapped, mapped + row_pitch * impl_->render_height);
        buffer->unmap();
        return result;
    }
    const auto resource_desc = static_cast<plume::D3D12Texture*>(impl_->color.get())->d3d->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
    UINT row_count = 0;
    UINT64 row_bytes = 0;
    UINT64 total_bytes = 0;
    static_cast<plume::D3D12Device*>(&impl_->graphics->device())->d3d->GetCopyableFootprints(
        &resource_desc, 0, 1, 0, &footprint, &row_count, &row_bytes, &total_bytes);
    if (footprint.Footprint.Format != DXGI_FORMAT_B8G8R8A8_UNORM || row_count != impl_->render_height ||
        row_bytes != static_cast<UINT64>(impl_->render_width) * bytes_per_pixel ||
        footprint.Footprint.RowPitch < row_bytes || (footprint.Footprint.RowPitch & 255u) != 0)
        throw std::runtime_error("native presentation returned an invalid color copy footprint");
    auto buffer = impl_->graphics->device().createBuffer(
        plume::RenderBufferDesc::ReadbackBuffer(total_bytes));
    if (!buffer || !static_cast<plume::D3D12Buffer*>(buffer.get())->d3d) unavailable("readback buffer");

    impl_->flush();
    impl_->begin_list();
    impl_->command_list->barriers(plume::RenderBarrierStage::COPY,
        plume::RenderTextureBarrier(impl_->color.get(), plume::RenderTextureLayout::COPY_SOURCE));
    D3D12_TEXTURE_COPY_LOCATION destination{};
    destination.pResource = static_cast<plume::D3D12Buffer*>(buffer.get())->d3d;
    destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    destination.PlacedFootprint = footprint;
    D3D12_TEXTURE_COPY_LOCATION source{};
    source.pResource = static_cast<plume::D3D12Texture*>(impl_->color.get())->d3d;
    source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    source.SubresourceIndex = 0;
    // Plume 1192686 dereferences a null destination texture for buffer footprints.
    static_cast<plume::D3D12CommandList*>(impl_->command_list.get())->d3d->CopyTextureRegion(
        &destination, 0, 0, 0, &source, nullptr);
    impl_->command_list->barriers(plume::RenderBarrierStage::GRAPHICS,
        plume::RenderTextureBarrier(impl_->color.get(), plume::RenderTextureLayout::COLOR_WRITE));
    impl_->end_list();
    impl_->execute();

    const auto* mapped = static_cast<const uint8_t*>(buffer->map());
    if (!mapped) unavailable("mapped readback buffer");
    std::vector<uint8_t> result(static_cast<std::size_t>(impl_->render_width) * impl_->render_height * bytes_per_pixel);
    for (uint32_t y = 0; y < impl_->render_height; ++y)
        std::memcpy(result.data() + static_cast<std::size_t>(y) * impl_->render_width * bytes_per_pixel,
                    mapped + footprint.Offset + static_cast<std::size_t>(y) * footprint.Footprint.RowPitch,
                    impl_->render_width * bytes_per_pixel);
    buffer->unmap();
    return result;
#endif
}

void NativePresentation::request_capture(std::function<void(CapturedFrame&&)> done) {
    std::lock_guard lock(impl_->capture_mutex);
    impl_->capture_wanted = std::move(done);
}

// Into the frame's list, before its present: the frame's colour into a
// readback buffer, as readback_color copies it, without submitting.
void NativePresentation::Impl::record_capture() {
    Capture capture;
    capture.done = std::move(present_state.capture);
    present_state.capture = nullptr;
    capture.frame.width = render_width;
    capture.frame.height = render_height;
    capture.frame.area_width = present_state.area_width;
    capture.frame.area_height = present_state.area_height;
    capture.frame.shape = present_state.shape;
    constexpr uint32_t bytes_per_pixel = 4;
    capture.row_pitch = uint64_t(render_width) * bytes_per_pixel;
    uint64_t total = capture.row_pitch * render_height;
#ifdef _WIN32
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
    if (graphics->backend() == GraphicsBackend::d3d12) {
        const auto resource_desc = static_cast<plume::D3D12Texture*>(color.get())->d3d->GetDesc();
        UINT row_count = 0;
        UINT64 row_bytes = 0;
        static_cast<plume::D3D12Device*>(&graphics->device())->d3d->GetCopyableFootprints(
            &resource_desc, 0, 1, 0, &footprint, &row_count, &row_bytes, &total);
        if (footprint.Footprint.Format != DXGI_FORMAT_B8G8R8A8_UNORM || row_count != render_height ||
            row_bytes != uint64_t(render_width) * bytes_per_pixel) {
            std::cerr << "SCREENSHOT refused=footprint\n";
            return;
        }
        capture.offset = footprint.Offset;
        capture.row_pitch = footprint.Footprint.RowPitch;
    }
#endif
    capture.buffer = graphics->device().createBuffer(plume::RenderBufferDesc::ReadbackBuffer(total));
    if (!capture.buffer) {
        std::cerr << "SCREENSHOT refused=buffer\n";
        return;
    }
    command_list->barriers(plume::RenderBarrierStage::COPY,
        plume::RenderTextureBarrier(color.get(), plume::RenderTextureLayout::COPY_SOURCE));
    if (graphics->backend() == GraphicsBackend::vulkan) {
        VkBufferImageCopy region{};
        region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        region.imageSubresource.layerCount = 1;
        region.imageExtent = {render_width, render_height, 1};
        vkCmdCopyImageToBuffer(static_cast<plume::VulkanCommandList*>(command_list.get())->vk,
                               static_cast<plume::VulkanTexture*>(color.get())->vk, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                               static_cast<plume::VulkanBuffer*>(capture.buffer.get())->vk, 1, &region);
    }
#ifdef _WIN32
    else if (graphics->backend() == GraphicsBackend::d3d11) {
        command_list->copyTextureRegion(
            plume::RenderTextureCopyLocation::PlacedFootprint(capture.buffer.get(), plume::RenderFormat::B8G8R8A8_UNORM,
                                                              render_width, render_height, 1, render_width),
            plume::RenderTextureCopyLocation::Subresource(color.get()));
    } else {
        D3D12_TEXTURE_COPY_LOCATION destination{};
        destination.pResource = static_cast<plume::D3D12Buffer*>(capture.buffer.get())->d3d;
        destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        destination.PlacedFootprint = footprint;
        D3D12_TEXTURE_COPY_LOCATION source{};
        source.pResource = static_cast<plume::D3D12Texture*>(color.get())->d3d;
        source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        static_cast<plume::D3D12CommandList*>(command_list.get())->d3d->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
    }
#endif
    command_list->barriers(plume::RenderBarrierStage::GRAPHICS,
        plume::RenderTextureBarrier(color.get(), plume::RenderTextureLayout::COLOR_WRITE));
    capture.present = capture_presents.load(std::memory_order_relaxed);
    std::lock_guard lock(capture_mutex);
    captures_in_flight.push_back(std::move(capture));
}

// The guest's thread, at each present: buffers done with go; captures whose
// list is long finished go to the capture thread. Four presents: the frame
// after it waits for it before submitting, and a kept frame runs once more.
void NativePresentation::Impl::hand_on_captures() {
    std::vector<Capture> retired;
    bool woken = false;
    {
        std::lock_guard lock(capture_mutex);
        retired.swap(captures_retired);
        const uint64_t now = capture_presents.load(std::memory_order_acquire);
        for (auto it = captures_in_flight.begin(); it != captures_in_flight.end();) {
            if (now >= it->present + 4) {
                captures_ready.push_back(std::move(*it));
                it = captures_in_flight.erase(it);
                woken = true;
            } else {
                ++it;
            }
        }
        if (woken && !capture_thread.joinable()) capture_thread = std::thread([this] { capture_loop(); });
    }
    if (woken) capture_wake.notify_one();
}

void NativePresentation::Impl::capture_loop() {
    for (;;) {
        Capture capture;
        {
            std::unique_lock lock(capture_mutex);
            capture_wake.wait(lock, [&] { return capture_stop || !captures_ready.empty(); });
            if (captures_ready.empty()) return;
            capture = std::move(captures_ready.front());
            captures_ready.erase(captures_ready.begin());
        }
        NativePresentation::CapturedFrame frame = std::move(capture.frame);
        const auto* mapped = static_cast<const uint8_t*>(capture.buffer->map());
        if (mapped) {
            const size_t row = size_t(frame.width) * 4;
            frame.bgra.resize(row * frame.height);
            for (uint32_t y = 0; y < frame.height; ++y)
                std::memcpy(frame.bgra.data() + row * y, mapped + capture.offset + capture.row_pitch * y, row);
            capture.buffer->unmap();
        } else {
            std::cerr << "SCREENSHOT refused=map\n";
        }
        auto done = std::move(capture.done);
        {
            std::lock_guard lock(capture_mutex);
            captures_retired.push_back(std::move(capture));
        }
        if (done && !frame.bgra.empty()) {
            try { done(std::move(frame)); }
            catch (const std::exception& error) { std::cerr << "SCREENSHOT failed=" << error.what() << '\n'; }
        }
    }
}

std::string NativePresentation::Impl::swap_chain_result(bool present) const {
    if (graphics->backend() != GraphicsBackend::vulkan || !swap_chain) return {};
    const auto* vulkan = static_cast<const plume::VulkanSwapChain*>(swap_chain.get());
    return vk_result_text(present ? vulkan->lastPresentResult : vulkan->lastAcquireResult);
}

bool NativePresentation::Impl::present_refused() {
    if (graphics->backend() != GraphicsBackend::vulkan) return false;
    const bool suboptimal =
        static_cast<const plume::VulkanSwapChain*>(swap_chain.get())->lastPresentResult == VK_SUBOPTIMAL_KHR;
    if (suboptimal && suboptimal_kept) return true;
    if (++present_failures > 8) {
        if (!suboptimal) return false;
        suboptimal_kept = true;
        std::cerr << "NATIVE_PRESENTATION suboptimal_kept size=" << swap_chain->getWidth() << 'x'
                  << swap_chain->getHeight() << '\n';
        return true;
    }
    std::cerr << "NATIVE_PRESENTATION present_refused attempt=" << present_failures
              << " result=" << swap_chain_result(true)
              << " size=" << swap_chain->getWidth() << 'x' << swap_chain->getHeight() << '\n';
#ifdef SFR_IOS
    if (present_failures > 4) {
        rebuild_swap_chain = true;  // a new size did not help: a new surface
        return true;
    }
#endif
    resize_swap_chain = true;
    return true;
}

#if defined(__ANDROID__) || defined(SFR_IOS)
bool NativePresentation::Impl::rebuild_surface() {
    pace_stop();
    flush();
    wait_presentation_queue();
    const auto pace_lock = pace_settle();
    blit_targets.clear();
    swap_chain.reset();
#ifdef __ANDROID__
    SDL_SysWMinfo system{};
    SDL_VERSION(&system.version);
    if (!SDL_GetWindowWMInfo(window, &system) || !system.info.android.window) return false;
    swap_chain = graphics->queue().createSwapChain(system.info.android.window, 3, swap_chain_format, 2);
#else
    swap_chain = graphics->queue().createSwapChain(render_window, 3, swap_chain_format, 2);
#endif
    if (!swap_chain || !swap_chain->resize() || swap_chain->isEmpty()) {
        swap_chain.reset();
        return false;
    }
    const char* vsync = std::getenv("SFR_VSYNC");
    swap_chain->setVsyncEnabled(vsync && *vsync == '1');
    rebuild_swap_chain_sync();
    if (blit_pipeline) build_blit_targets();
    rebuild_swap_chain = false;
    std::cerr << "NATIVE_PRESENTATION surface rebuilt images=" << swap_chain->getTextureCount()
              << " size=" << swap_chain->getWidth() << 'x' << swap_chain->getHeight() << '\n';
    return true;
}
#endif

#ifdef SFR_IOS
void NativePresentation::Impl::wait_in_background() {
    flush();
    wait_presentation_queue();
    std::cerr << "NATIVE_PRESENTATION background" << std::endl;
    SDL_Event event;
    while (true) {
        if (!SDL_WaitEventTimeout(&event, 250)) continue;
        if (event.type == SDL_QUIT) {
            close_requested = true;
            break;
        }
        if (event.type == SDL_APP_DIDENTERFOREGROUND) break;
    }
    // The layer may have a new size (the phone turned over meanwhile).
    resize_swap_chain = true;
    std::cerr << "NATIVE_PRESENTATION foreground" << std::endl;
}
#endif

std::optional<std::array<float, 16>> NativePresentation::avatar_hand_transform(const AvatarPose& pose, uint32_t bone) const {
    if (!impl_->model || !impl_->model_animation_enabled) return std::nullopt;
    return gltf_avatar_bone_transform(*impl_->model, pose, bone, avatar_model_scale());
}

void NativePresentation::prepare_player_model() {
    if (sfr::model_wanted()) impl_->build_model();
}

void NativePresentation::wait_for_player_model() {
    if (!sfr::model_wanted()) return;
    impl_->build_model();
    if (impl_->model_loading.valid()) impl_->model_loading.wait();
    impl_->build_model();
}

void NativePresentation::draw_player_model(const AvatarFrameTransform& frame) {
    // No model chosen in the launcher: the Avatar races with nothing drawn
    // for it, and the frame says why.
    if (!sfr::model_wanted()) { impl_->avatar_drawn_bare(sfr::AvatarNotice::Reason::no_model); return; }
    for (const auto* matrix : {&frame.world, &frame.view, &frame.projection})
        for (float value : *matrix) if (!std::isfinite(value)) return;
    impl_->refuse_during_gpu_wait();
    impl_->build_model();
    if (!impl_->model_pipeline) {
        // Still loading has its own line; a model that will never be drawn
        // (unreadable, or its pipelines refused) says so.
        if (impl_->model_tried) impl_->avatar_drawn_bare(sfr::AvatarNotice::Reason::model_failed);
        return;
    }
    impl_->emit_deferred_clear();
    impl_->drain();
    impl_->ensure_open();
    impl_->apply_raster();
    impl_->draw_model(frame);
    // NativeRenderer caches layout/pipeline/descriptors/vertex bindings.
    // Force the next title draw to restore all of them after this custom pass.
    ++impl_->list_generation;
}

std::pair<uint32_t, uint32_t> primary_display_size() {
#ifdef _WIN32
    // The monitor a full-screen window starts on (CW_USEDEFAULT windows open
    // on the primary one). Only its shape is used, so DPI scaling is harmless.
    MONITORINFO monitor{sizeof(monitor)};
    if (GetMonitorInfoW(MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY), &monitor)) {
        const RECT& r = monitor.rcMonitor;
        if (r.right > r.left && r.bottom > r.top) return {uint32_t(r.right - r.left), uint32_t(r.bottom - r.top)};
    }
    return {0, 0};
#else
    if (!SDL_WasInit(SDL_INIT_VIDEO) && SDL_InitSubSystem(SDL_INIT_VIDEO) != 0) return {0, 0};
    SDL_DisplayMode mode{};
    if (SDL_GetDesktopDisplayMode(0, &mode) != 0 || mode.w <= 0 || mode.h <= 0) return {0, 0};
    return {uint32_t(mode.w), uint32_t(mode.h)};
#endif
}

void NativePresentation::Impl::present_fill(const PresentFill& fill) {
    // Small batches: some D3D12 drivers fail with hundreds of rectangles in one clear.
    for (const auto& run : fill.runs)
        for (size_t offset = 0; offset < run.count; offset += 16)
            command_list->clearColor(0, run.colour, fill.rectangles.data() + run.first + offset,
                                     uint32_t((std::min)(size_t(16), run.count - offset)));
}

void NativePresentation::Impl::record_present(plume::RenderTexture* swap_texture, uint32_t texture_index, bool queued,
                                              plume::RenderTexture* source, plume::RenderDescriptorSet* source_set) {
    const auto& frame = source ? pace_state : present_state;
    auto* const image = source ? source : color.get();
    if (!source && gpu_pass_timing()) {
        command_list->setFramebuffer(nullptr);  // ends the frame's last pass first
        mark_pass(blit_category);
    }
    if (frame.stretch) {
        const std::array<plume::RenderTextureBarrier, 2> draw_barriers{
            plume::RenderTextureBarrier(image, plume::RenderTextureLayout::SHADER_READ),
            plume::RenderTextureBarrier(swap_texture, plume::RenderTextureLayout::COLOR_WRITE)};
        command_list->barriers(plume::RenderBarrierStage::GRAPHICS, draw_barriers.data(), 2);
        command_list->setFramebuffer(blit_targets[texture_index].get());
        command_list->clearColor(0, plume::RenderColor(0.0f, 0.0f, 0.0f, 1.0f));
        const plume::RenderRect scissor(0, 0, int32_t(frame.width), int32_t(frame.height));
        command_list->setViewports(&frame.viewport, 1);
        command_list->setScissors(&scissor, 1);
        command_list->setGraphicsPipelineLayout(blit_layout.get());
        command_list->setPipeline(blit_pipeline.get());
        command_list->setGraphicsDescriptorSet(source ? source_set : blit_texture.get(), 0);
        command_list->setGraphicsDescriptorSet(blit_sampler.get(), 1);
        command_list->setGraphicsPushConstants(0, frame.constants.data());
        command_list->drawInstanced(3, 1, 0, 0);
        present_fill(frame.prompts);
        if (!queued && screen_layers_shown()) {
            const auto& view = frame.viewport;
            const auto layers = screen_layers(view.width, view.height);
            if (!overlay_renderer)
                overlay_renderer = std::make_unique<ScreenOverlayRenderer>(
                    graphics->device(), graphics->queue(), graphics->backend(), swap_chain_format);
            if (overlay_renderer->prepare(layers))
                overlay_renderer->draw(*command_list, layers, view.x, view.y, view.width, view.height,
                                       float(frame.width), float(frame.height));
        }
        present_fill(frame.notice);
        command_list->setFramebuffer(nullptr);
    } else {
        const std::array<plume::RenderTextureBarrier, 2> copy_barriers{
            plume::RenderTextureBarrier(image, plume::RenderTextureLayout::COPY_SOURCE),
            plume::RenderTextureBarrier(swap_texture, plume::RenderTextureLayout::COPY_DEST)};
        command_list->barriers(plume::RenderBarrierStage::COPY, copy_barriers.data(), 2);
        command_list->copyTexture(swap_texture, image);
    }
    command_list->barriers(plume::RenderBarrierStage::NONE,
        plume::RenderTextureBarrier(swap_texture, plume::RenderTextureLayout::PRESENT));
    if (!source)
        command_list->barriers(plume::RenderBarrierStage::GRAPHICS,
            plume::RenderTextureBarrier(color.get(), plume::RenderTextureLayout::COLOR_WRITE));
}

// SFR_INTERP_PRESENT: the real frame's image is copied into a pool image, in
// the frame's own lists, to be shown at its time.
void NativePresentation::Impl::record_real(uint32_t index) {
    auto* image = blend_images[index].texture.get();
    const std::array<plume::RenderTextureBarrier, 2> copy_barriers{
        plume::RenderTextureBarrier(color.get(), plume::RenderTextureLayout::COPY_SOURCE),
        plume::RenderTextureBarrier(image, plume::RenderTextureLayout::COPY_DEST)};
    command_list->barriers(plume::RenderBarrierStage::COPY, copy_barriers.data(), 2);
    command_list->copyTexture(image, color.get());
    command_list->barriers(plume::RenderBarrierStage::GRAPHICS,
        plume::RenderTextureBarrier(color.get(), plume::RenderTextureLayout::COLOR_WRITE));
}

// Acquires a swap-chain image, records the copy into it after the frame's
// draws, submits the list and presents. queued: on the render thread, where
// the guest's thread has already gone on to the next frame (it waited for the
// frame in flight and submitted the uploads). False: nothing was shown and
// the window is not touched further this time.
// The textures the frame's list moved get back the states it found them in
// (each one's first noted state), as the run's own barriers expect; the
// tracked state stays the one the run leaves them in.
size_t NativePresentation::Impl::restore_first_states(plume::RenderCommandList& list) {
    std::unordered_set<void*> seen;
    size_t restored = 0;
    if (graphics->backend() == GraphicsBackend::vulkan) {
        std::vector<plume::RenderTextureBarrier> barriers;
        std::vector<std::pair<plume::VulkanTexture*, std::pair<plume::RenderTextureLayout, plume::RenderBarrierStages>>> ends;
        for (const auto& first : first_states) {
            if (!first.texture || !seen.insert(first.resource).second) continue;
            auto* texture = static_cast<plume::VulkanTexture*>(first.resource);
            const auto layout = plume::RenderTextureLayout(first.state);
            // From UNDEFINED the run's own barrier is valid whatever it finds.
            if (layout == texture->textureLayout || layout == plume::RenderTextureLayout::UNKNOWN) continue;
            ends.push_back({texture, {texture->textureLayout, texture->barrierStages}});
            barriers.emplace_back(texture, layout);
        }
        if (!barriers.empty()) list.barriers(plume::RenderBarrierStage::ALL, barriers.data(), uint32_t(barriers.size()));
        for (const auto& [texture, end] : ends) {
            texture->textureLayout = end.first;
            texture->barrierStages = end.second;
        }
        restored = barriers.size();
    }
#ifdef _WIN32
    else if (graphics->backend() == GraphicsBackend::d3d12) {
        // Textures only: buffers decay to COMMON after each submission, as
        // they did before the first run.
        std::vector<D3D12_RESOURCE_BARRIER> barriers;
        for (const auto& first : first_states) {
            if (!first.texture || !seen.insert(first.resource).second) continue;
            const auto* texture = static_cast<const plume::D3D12Texture*>(first.resource);
            const auto state = D3D12_RESOURCE_STATES(first.state);
            if (state == texture->resourceStates) continue;
            D3D12_RESOURCE_BARRIER barrier{};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition.pResource = texture->d3d;
            barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            barrier.Transition.StateBefore = texture->resourceStates;
            barrier.Transition.StateAfter = state;
            barriers.push_back(barrier);
        }
        if (!barriers.empty())
            static_cast<plume::D3D12CommandList&>(list).d3d->ResourceBarrier(UINT(barriers.size()), barriers.data());
        restored = barriers.size();
    }
#endif
    return restored;
}

// SFR_INTERP_REPLAY: the frame's list is submitted and waited for, then run
// again after the states are given back; the present's own work follows in
// a fresh list. Logged every 5 s of racing. The present thread waits for
// the GPU itself (wait_for hands its waits to the guest thread's wrapper).
void NativePresentation::Impl::replay_frame() {
    if (!replay_count() || third_list || !probe_racing || !list_begun) return;
    const auto backend = graphics->backend();
    if (backend != GraphicsBackend::vulkan && backend != GraphicsBackend::d3d12) return;
    using clock = std::chrono::steady_clock;
    const auto ms = [](clock::duration d) { return std::chrono::duration<double, std::milli>(d).count(); };
    command_list->firstStates = nullptr;
    end_list();
    const auto start = clock::now();
    {
        const plume::RenderCommandList* lists[] = {command_list.get()};
        graphics->queue().executeCommandLists(lists, 1, nullptr, 0, nullptr, 0, fence.get());
        graphics->queue().waitForCommandFence(fence.get());
    }
    const auto first_done = clock::now();
    size_t restored = 0;
    for (uint32_t run = 0; run < replay_count(); ++run) {
        spare_list->firstStates = nullptr;
        spare_list->begin();
        restored = restore_first_states(*spare_list);
        spare_list->end();
        const plume::RenderCommandList* lists[] = {spare_list.get(), command_list.get()};
        graphics->queue().executeCommandLists(lists, 2, nullptr, 0, nullptr, 0, fence.get());
        graphics->queue().waitForCommandFence(fence.get());
    }
    const auto runs_done = clock::now();
    command_list->begin();
    list_begun = true;
    auto& log = replay_log;
    if (log.since == clock::time_point{}) log.since = start;
    ++log.frames;
    log.runs += replay_count();
    log.restored += restored;
    log.first_ms += ms(first_done - start);
    log.runs_ms += ms(runs_done - first_done);
    if (runs_done - log.since >= std::chrono::seconds(5)) {
        const double frames = double(log.frames);
        std::fprintf(stderr, "INTERP_REPLAY frames=%llu runs=%u first_ms=%.3f run_ms=%.3f restored=%.1f\n",
                     static_cast<unsigned long long>(log.frames), replay_count(), log.first_ms / frames,
                     log.runs_ms / double(log.runs), double(log.restored) / frames);
        log = {};
        log.since = runs_done;
    }
}

// SFR_INTERP_KEEP: a texture's state as Plume tracks it (Vulkan: its
// RenderTextureLayout; D3D12: its D3D12_RESOURCE_STATES), as noted in
// plume::RenderCommandList::FirstState.
uint32_t NativePresentation::Impl::tracked_state(void* texture) const {
#ifdef _WIN32
    if (graphics->backend() == GraphicsBackend::d3d12)
        return uint32_t(static_cast<const plume::D3D12Texture*>(texture)->resourceStates);
#endif
    return uint32_t(static_cast<const plume::VulkanTexture*>(texture)->textureLayout);
}

// Records the state changes into list without touching the states Plume
// tracks: those stay the ones the lists recorded since expect.
void NativePresentation::Impl::change_states(plume::RenderCommandList& list,
                                             const std::vector<sfr::interp::StateChange>& changes) {
    if (changes.empty()) return;
    if (graphics->backend() == GraphicsBackend::vulkan) {
        std::vector<plume::RenderTextureBarrier> barriers;
        std::vector<std::pair<plume::VulkanTexture*, std::pair<plume::RenderTextureLayout, plume::RenderBarrierStages>>> tracked;
        for (const auto& change : changes) {
            auto* texture = static_cast<plume::VulkanTexture*>(change.resource);
            tracked.push_back({texture, {texture->textureLayout, texture->barrierStages}});
            texture->textureLayout = plume::RenderTextureLayout(change.from);
            texture->barrierStages = plume::RenderBarrierStage::ALL;
            barriers.emplace_back(texture, plume::RenderTextureLayout(change.to));
        }
        list.barriers(plume::RenderBarrierStage::ALL, barriers.data(), uint32_t(barriers.size()));
        for (const auto& [texture, state] : tracked) {
            texture->textureLayout = state.first;
            texture->barrierStages = state.second;
        }
        return;
    }
#ifdef _WIN32
    std::vector<D3D12_RESOURCE_BARRIER> barriers;
    for (const auto& change : changes) {
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource = static_cast<const plume::D3D12Texture*>(change.resource)->d3d;
        barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        barrier.Transition.StateBefore = D3D12_RESOURCE_STATES(change.from);
        barrier.Transition.StateAfter = D3D12_RESOURCE_STATES(change.to);
        barriers.push_back(barrier);
    }
    static_cast<plume::D3D12CommandList&>(list).d3d->ResourceBarrier(UINT(barriers.size()), barriers.data());
#endif
}

// The last run has finished (its fence is waited for exactly once, as Plume's
// D3D12 event is reset by the wait): its GPU time is read.
void NativePresentation::Impl::wait_runs() {
    if (!run_pending) return;
    run_pending = false;
    // Showing the images: what is due is presented meanwhile (his
    // pace_wait_fence).
    if (pace_present)
        while (!fence_done(run_fence.get())) {
            pace_tick();
            std::this_thread::yield();
        }
    graphics->queue().waitForCommandFence(run_fence.get());
    if (!run_timer) return;
    run_timer->queryResults();
    const uint64_t* r = run_timer->getResults();
    if (!r || r[1] < r[0]) return;
    keep_log.gpu_ms += double(r[1] - r[0]) / 1e6;
    ++keep_log.timed;
    // A run draws the whole frame again: what a blended image costs (his
    // blend_cost).
    if (pace_present && pacing_probe) pacing_probe->blend_cost(double(r[1] - r[0]) / 1e9);
}

// SFR_INTERP_BLEND: the frame the guest's thread handed over arrives. It is
// paired with the frame before (its summary is decide's input), and whether
// the kept frame, which is that one, runs blended toward it is decided.
void NativePresentation::Impl::blend_arrive() {
    blend_dump.due = false;  // a frame refused its image before its dump
    blend_current = std::move(blend_handoff);
    blend_pairs.clear();
    blend_reason = sfr::interp::Reason::not_racing;
    auto* frame = blend_current.get();
    if (!frame) return;
    blend_reserve_draws.store(frame->size(), std::memory_order_relaxed);
    blend_reserve_values.store(frame->values.size(), std::memory_order_relaxed);
    if (!frame->racing) return;
    using clock = std::chrono::steady_clock;
    const auto start = clock::now();
    const auto* before = blend_last && blend_last->racing ? blend_last.get() : nullptr;
    blend_pairs = sfr::interp::summarize(before, *frame);
    blend_reason = sfr::interp::live_reason(before, *frame);
    auto& log = blend_log;
    log.pair_ms += std::chrono::duration<double, std::milli>(clock::now() - start).count();
    ++log.frames;
    log.draws += frame->size();
    if (frame->summary.has_previous) {
        ++log.measured;
        log.pair_rate += frame->summary.pair_rate;
    }
}

// The held copy and one image a run, at the size of the frame's image.
bool NativePresentation::Impl::ensure_blend_images(uint32_t count) {
    if (!color) return false;
    if (held && (blend_width != render_width || blend_height != render_height)) {
        pace_drop_all();  // their images go
        wait_runs();
        for (uint32_t i = 0; i < show_lists.size(); ++i)
            if (std::exchange(show_pending[i], false)) graphics->queue().waitForCommandFence(show_fences[i].get());
        if (std::exchange(restore_pending, false)) graphics->queue().waitForCommandFence(restore_fence.get());
        held.reset();
        blend_images.clear();
    }
    const auto make = [&] {
        return graphics->device().createTexture(
            plume::RenderTextureDesc::ColorTarget(render_width, render_height, plume::RenderFormat::B8G8R8A8_UNORM));
    };
    if (!held) {
        held = make();
        if (!held) return false;
        blend_width = render_width;
        blend_height = render_height;
    }
    while (blend_images.size() < count) {
        BlendImage image;
        image.texture = make();
        if (!image.texture) return false;
        if (pace_present) {
            // What the blit to the window samples (build_blit's set 0).
            image.view = image.texture->createTextureView(
                plume::RenderTextureViewDesc::Texture2D(plume::RenderFormat::B8G8R8A8_UNORM));
            plume::RenderDescriptorSetBuilder textures;
            textures.begin();
            textures.addTexture(0);
            textures.end();
            image.set = textures.create(&graphics->device());
            if (!image.view || !image.set) return false;
            image.set->setTexture(0, image.texture.get(), plume::RenderTextureLayout::SHADER_READ, image.view.get());
        }
        blend_images.push_back(std::move(image));
    }
    return true;
}

// A free image of the pool (made when none is), taken until it has been
// shown or given up; ~0u when there is none to be had.
uint32_t NativePresentation::Impl::pace_take_image() {
    for (uint32_t i = 0; i < blend_images.size(); ++i)
        if (!blend_images[i].queued) {
            blend_images[i].queued = true;
            return i;
        }
    if (blend_images.size() >= max_pace_images || !ensure_blend_images(uint32_t(blend_images.size()) + 1)) return ~0u;
    blend_images.back().queued = true;
    return uint32_t(blend_images.size() - 1);
}

// Whatever reads or writes the image later is submitted after what showed
// it, and its barriers wait for that.
void NativePresentation::Impl::pace_free(uint32_t image) {
    if (image < blend_images.size()) blend_images[image].queued = false;
}

void NativePresentation::Impl::pace_drop_all() {
    if (!pacing_probe) return;
    std::lock_guard lock(pace_mutex);
    std::vector<uint32_t> images;
    pacing_probe->drop_all(images);
    for (const uint32_t image : images) pace_free(image);
    pace_waiting.store(false, std::memory_order_relaxed);
}

// The guest's thread is about to touch the swap chain (a resize, a present
// of its own): nothing waiting is shown any more.
void NativePresentation::Impl::pace_stop() {
    if (pace_present) pace_drop_all();
}

// Before the swap chain is resized, once the present thread has drawn what it
// was given (flush): what it queued meanwhile goes too, the window's images
// are no longer drawn, and nothing is shown until the lock is let go.
std::unique_lock<std::recursive_mutex> NativePresentation::Impl::pace_settle() {
    std::unique_lock lock(pace_mutex, std::defer_lock);
    if (!pace_present) return lock;
    lock.lock();
    pace_drop_all();
    for (size_t i = 0; i < show_lists.size(); ++i)
        if (std::exchange(show_pending[i], false)) graphics->queue().waitForCommandFence(show_fences[i].get());
    return lock;
}

bool NativePresentation::Impl::fence_done(plume::RenderCommandFence* fence) const {
#ifdef _WIN32
    if (graphics->backend() == GraphicsBackend::d3d12) {
        const auto* native = static_cast<const plume::D3D12CommandFence*>(fence);
        return native->d3d->GetCompletedValue() + 1 >= native->fenceValue;
    }
#endif
    if (graphics->backend() == GraphicsBackend::vulkan) {
        const auto* native = static_cast<const plume::VulkanCommandFence*>(fence);
        return vkGetFenceStatus(native->device->vk, native->vk) == VK_SUCCESS;
    }
    return true;
}

// The last timed frame's GPU time, once its lists are done (the guest's
// thread may have waited for its fence already, so Vulkan asks the queries).
bool NativePresentation::Impl::read_frame_timer() {
    if (!frame_timed) return true;
    bool done = false;
#ifdef _WIN32
    if (graphics->backend() == GraphicsBackend::d3d12) done = fence_done(fence.get());
#endif
    if (graphics->backend() == GraphicsBackend::vulkan) {
        auto* pool = static_cast<plume::VulkanQueryPool*>(frame_timer.get());
        uint64_t ticks[2]{};
        done = vkGetQueryPoolResults(pool->device->vk, pool->vk, 0, 2, sizeof ticks, ticks, sizeof(uint64_t),
                                     VK_QUERY_RESULT_64_BIT) == VK_SUCCESS;
    }
    if (!done) return false;
    frame_timed = false;
    frame_timer->queryResults();
    const uint64_t* r = frame_timer->getResults();
    if (r && r[1] > r[0] && r[1] - r[0] < 100000000ull) pacing_probe->image_cost(double(r[1] - r[0]) / 1e9);
    return true;
}

// The present thread, between the work it records and while it waits: the
// images whose Present is due.
void NativePresentation::Impl::pace_tick() {
    if (!pace_due()) return;
    std::lock_guard lock(pace_mutex);
    pace_flush();
}

void NativePresentation::Impl::pace_flush() {
    if (!pacing_probe) return;
    pace_sample_clock();
    sfr::pacing::PaceEntry entry;
    bool no_room = false;
    for (;;) {
        const double now = pace_seconds();
        auto turn = pacing_probe->turn(now, entry, false);
        if (turn == sfr::pacing::PaceTurn::drop) {
            pace_free(entry.image);
            continue;
        }
        if (turn == sfr::pacing::PaceTurn::none || now < entry.issue) break;
        // Due: only with room for it in the swap chain, so that the GPU never
        // waits for a window image (his latency token).
        if (!pace_room()) {
            no_room = true;
            break;
        }
        // SFR_INTERP_FLIP_PENDING=1: the Present before it has not flipped
        // yet (with his sync interval 1 this one would queue behind it and
        // stay a refresh late). It waits, or gives way to the next image
        // when its refresh goes.
        if (pace_flip_pending()) {
            if (!std::exchange(pace_flip_holding, true)) pacing_probe->flip_held();
            no_room = true;
            break;
        }
        pace_flip_holding = false;
        turn = pacing_probe->turn(now, entry, true);
        if (turn == sfr::pacing::PaceTurn::drop) pace_free(entry.image);
        else if (turn == sfr::pacing::PaceTurn::show) pace_show(entry);
    }
    double next = pacing_probe->next_issue();
    // Asked again a little later, not in a loop.
    if (no_room) next = (std::max)(next, pace_seconds() + 0.0005);
    pace_next.store(next, std::memory_order_relaxed);
    pace_waiting.store(next >= 0, std::memory_order_relaxed);
}

// D3D12: the swap chain's frame latency object (one Present in flight, set
// where the pacer is made) has a credit; it is held from when it is taken
// until the Present. A swap chain that never answers is waited for after 2 s.
bool NativePresentation::Impl::pace_room() {
#ifdef _WIN32
    if (graphics->backend() != GraphicsBackend::d3d12 || pace_token) return true;
    HANDLE latency = static_cast<plume::D3D12SwapChain*>(swap_chain.get())->waitableObject;
    if (!latency) return true;
    const double now = pace_seconds();
    if (WaitForSingleObject(latency, 0) == WAIT_OBJECT_0 ||
        (pace_last_present > 0 && now - pace_last_present > 2 && WaitForSingleObject(latency, 1000) == WAIT_OBJECT_0)) {
        pace_token = true;
        return true;
    }
    return false;
#else
    return true;
#endif
}

// His pace_show and present_time: the image is drawn into the window's next
// image in a list of its own, and presented.
void NativePresentation::Impl::pace_show(const sfr::pacing::PaceEntry& entry) {
    const uint32_t index = show_index;
    show_index = (show_index + 1) % uint32_t(show_lists.size());
    if (std::exchange(show_pending[index], false)) graphics->queue().waitForCommandFence(show_fences[index].get());
    uint32_t texture_index = 0;
    plume::RenderCommandSemaphore* acquired_signal = nullptr;
    plume::RenderCommandSemaphore* rendered_signal = nullptr;
    if (!acquired.empty()) {
        acquired_signal = acquired[next_acquired].get();
        next_acquired = (next_acquired + 1) % uint32_t(acquired.size());
    }
    if (!swap_chain || entry.image >= blend_images.size() || !swap_chain->acquireTexture(acquired_signal, &texture_index) ||
        texture_index >= swap_chain->getTextureCount() || (acquired_signal && texture_index >= rendered.size()) ||
        texture_index >= blit_targets.size()) {
        pace_free(entry.image);
        pacing_probe->slot_lost();
        return;
    }
    if (acquired_signal) rendered_signal = rendered[texture_index].get();
    auto* swap_texture = swap_chain->getTexture(texture_index);
    auto& image = blend_images[entry.image];
    auto& list = show_lists[index];
    std::swap(command_list, list);
    command_list->begin();
    record_present(swap_texture, texture_index, true, image.texture.get(), image.set.get());
    command_list->end();
    std::swap(command_list, list);
    const plume::RenderCommandList* lists[] = {list.get()};
    graphics->queue().executeCommandLists(lists, 1, acquired_signal ? &acquired_signal : nullptr, acquired_signal ? 1 : 0,
                                          rendered_signal ? &rendered_signal : nullptr, rendered_signal ? 1 : 0,
                                          show_fences[index].get());
    show_pending[index] = true;
    pace_free(entry.image);
    const double called = pace_seconds();
    uint32_t count = 0;
    bool presented = false;
#ifdef _WIN32
    if (graphics->backend() == GraphicsBackend::d3d12) {
        // Made during the refresh before the image's own (the pacer's queued
        // model), with sync interval 0 and no tearing: the image is shown at
        // the next refresh, and a Present never waits for one, nor holds
        // the GPU's queue up (his sync interval 1 did here, in a window).
        auto* chain = static_cast<plume::D3D12SwapChain*>(swap_chain.get())->d3d;
        presented = SUCCEEDED(chain->Present(0, 0));
        UINT sent = 0;
        if (SUCCEEDED(chain->GetLastPresentCount(&sent))) count = sent;
    } else
#endif
        presented = swap_chain->present(texture_index, rendered_signal ? &rendered_signal : nullptr, rendered_signal ? 1 : 0);
    const double returned = pace_seconds();
    pace_token = false;
    pace_last_present = returned;
    if (presented) ++pace_direct_presents;
    if (!presented) {
        pacing_probe->slot_lost();
        resize_swap_chain = true;
        return;
    }
    pacing_probe->presented(entry, called, returned, count);
#ifdef _WIN32
    if (graphics->backend() == GraphicsBackend::d3d12) {
        // What reached the screen, and when (a window that is composed has
        // no statistics: then nothing is learned from them).
        auto* chain = static_cast<plume::D3D12SwapChain*>(swap_chain.get())->d3d;
        DXGI_FRAME_STATISTICS stats{};
        LARGE_INTEGER frequency{};
        if (SUCCEEDED(chain->GetFrameStatistics(&stats)) && stats.PresentCount && QueryPerformanceFrequency(&frequency))
            pacing_probe->flip(stats.PresentCount, double(stats.SyncQPCTime.QuadPart) / double(frequency.QuadPart),
                               stats.SyncRefreshCount);
    }
#endif
}

// His pace_sample_clock: what the swap chain's statistics say reached the
// screen (moving only while its images flip directly), and the composition
// clock, whose rate is what a composed window's images really leave at.
void NativePresentation::Impl::pace_sample_clock() {
#ifdef _WIN32
    if (graphics->backend() != GraphicsBackend::d3d12 || !swap_chain) return;
    const double now = pace_seconds();
    if (now - pace_clock_at < 0.001) return;
    pace_clock_at = now;
    LARGE_INTEGER frequency{};
    if (!QueryPerformanceFrequency(&frequency) || frequency.QuadPart <= 0) return;
    const double qpc = double(frequency.QuadPart);
    auto* chain = static_cast<plume::D3D12SwapChain*>(swap_chain.get())->d3d;
    DXGI_FRAME_STATISTICS stats{};
    if (SUCCEEDED(chain->GetFrameStatistics(&stats)) && stats.PresentCount) {
        if (stats.PresentCount != pace_flip_count) {
            if (pace_flip_count && stats.PresentCount == pace_flip_count + 1) ++pace_direct_flips;
            pace_flip_count = stats.PresentCount;
        }
        pacing_probe->flip(stats.PresentCount, double(stats.SyncQPCTime.QuadPart) / qpc, stats.SyncRefreshCount);
    }
    if (now - pace_direct_at >= 0.5) {
        pace_direct = pace_direct_presents >= 20 && pace_direct_flips * 4 >= pace_direct_presents;
        pacing_probe->direct(pace_direct);
        pace_direct_at = now;
        pace_direct_presents = pace_direct_flips = 0;
    }
    DWM_TIMING_INFO timing{};
    timing.cbSize = sizeof timing;
    if (SUCCEEDED(DwmGetCompositionTimingInfo(nullptr, &timing)) && timing.qpcRefreshPeriod)
        pacing_probe->composition(double(timing.qpcVBlank) / qpc, pace_direct);
#endif
}

// His pace_flip_pending: a Present's credit comes back when it leaves for the
// display, not when it is on screen. Only a swap chain whose images flip
// directly says when that is (pace_direct); there a Present sent behind one
// that missed its refresh would stay a refresh late for good. So a due
// Present waits while more than flip_lag of the ones before it are still to
// flip (shortly after the last Present only: one long gone has flipped, or
// never says).
bool NativePresentation::Impl::pace_flip_pending() {
#ifdef _WIN32
    if (!flip_pending_enabled() || !pace_direct || graphics->backend() != GraphicsBackend::d3d12 || !swap_chain ||
        pace_last_present <= 0)
        return false;
    const double hz = pacing_probe->refresh_hz();
    const uint32_t lag = pacing_probe->flip_lag();
    if (!(hz > 0) || pace_seconds() - pace_last_present > (2.5 + lag) / hz) return false;
    auto* chain = static_cast<plume::D3D12SwapChain*>(swap_chain.get())->d3d;
    DXGI_FRAME_STATISTICS stats{};
    UINT last = 0;
    if (FAILED(chain->GetFrameStatistics(&stats)) || !stats.PresentCount || FAILED(chain->GetLastPresentCount(&last)))
        return false;
    return stats.PresentCount + lag < last;
#else
    return false;
#endif
}

// The window's display and its composition clock, once a second.
void NativePresentation::Impl::pace_sample_display() {
    const double now = pace_seconds();
    if (now - pace_vblank_at < 1) return;
    pace_vblank_at = now;
#ifdef _WIN32
    DWM_TIMING_INFO timing{};
    timing.cbSize = sizeof timing;
    LARGE_INTEGER frequency{};
    if (SUCCEEDED(DwmGetCompositionTimingInfo(nullptr, &timing)) && timing.qpcRefreshPeriod &&
        QueryPerformanceFrequency(&frequency) && frequency.QuadPart > 0)
        pacing_probe->vblank(double(timing.qpcRefreshPeriod) / double(frequency.QuadPart),
                             double(timing.qpcVBlank) / double(frequency.QuadPart));
#endif
}

// Copies the frame's image into image (from_color) or back, inside a run's
// lists, where the image is in state `at` (as the kept textures note it)
// before and after: the states Plume tracks for it stay those of the lists
// recorded since. The run's own images go the way Plume tracks.
void NativePresentation::Impl::color_copy(plume::RenderCommandList& list, plume::RenderTexture* image, uint32_t at,
                                          bool from_color) {
    const bool vulkan = graphics->backend() == GraphicsBackend::vulkan;
    const auto layout = from_color ? plume::RenderTextureLayout::COPY_SOURCE : plume::RenderTextureLayout::COPY_DEST;
    uint32_t copy = uint32_t(layout);
#ifdef _WIN32
    if (!vulkan) copy = from_color ? uint32_t(D3D12_RESOURCE_STATE_COPY_SOURCE) : uint32_t(D3D12_RESOURCE_STATE_COPY_DEST);
#endif
    if (at != copy) change_states(list, {{color.get(), at, copy}});
    list.barriers(plume::RenderBarrierStage::COPY,
                  plume::RenderTextureBarrier(image, from_color ? plume::RenderTextureLayout::COPY_DEST
                                                                : plume::RenderTextureLayout::COPY_SOURCE));
    // Vulkan's copy names the layouts Plume tracks: the image's is the copy's
    // for the moment.
    auto* texture = vulkan ? static_cast<plume::VulkanTexture*>(color.get()) : nullptr;
    const auto tracked = texture ? texture->textureLayout : plume::RenderTextureLayout::UNKNOWN;
    if (texture) texture->textureLayout = layout;
    if (from_color) list.copyTexture(image, color.get());
    else list.copyTexture(color.get(), image);
    if (texture) texture->textureLayout = tracked;
    if (at != copy) change_states(list, {{color.get(), copy, at}});
}

// The real frame after the kept one has reached the present thread (it is
// about to be submitted): the kept frame's last chance to run. Each run is
// three lists, one submission: the kept textures back to the states the kept
// list found them in, the list itself, and the textures on to the states the
// lists recorded since expect (the present's, then the new frame's). A list
// is not run while a run of it is still on the GPU.
// SFR_INTERP_BLEND: before each run the kept frame's constants are blended
// toward the new frame's, t = 1/(runs+1), 2/(runs+1)...; a pair of frames his
// policy turns down (a camera cut, too few draws paired, the race not
// running) runs nothing, as the real frames are then shown alone. The image
// the runs draw over is held and put back after the last run, and each run's
// image is copied into one of its own.
void NativePresentation::Impl::run_kept() {
    run_images.clear();
    if (!kept.valid) return;
    kept.valid = false;
    if (!probe_racing) {
        ++keep_log.unused;
        return;
    }
    // Showing the images (SFR_INTERP_PRESENT): a run for each blended slot of
    // the frame's plan, at its t.
    std::array<sfr::pacing::PaceSlot, 6> slots{};
    uint32_t slot_count = 0;
    if (pace_frame)
        for (uint32_t i = 0; i < pace_plan.count; ++i)
            if (!pace_plan.slots[i].real) slots[slot_count++] = pace_plan.slots[i];
    uint32_t runs = pace_frame
        ? slot_count
        : sfr::interp::kept_runs(keep_count(), pacing_probe ? int(pacing_probe->planned_blends()) : -1);
    if (!runs) {
        ++keep_log.unused;
        return;
    }
    const sfr::interp::LiveFrame* a = nullptr;
    const sfr::interp::LiveFrame* b = blend_current.get();
    sfr::interp::FrameContext context;
    uint32_t color_last = 0, color_now = 0;
    if (blending) {
        // The kept frame is the one before (the lists turn every frame).
        const auto reason = blend_kept && b && blend_kept == blend_last ? blend_reason : sfr::interp::Reason::no_previous;
        ++blend_log.considered;
        ++blend_log.reasons[std::min<size_t>(size_t(reason), blend_log.reasons.size() - 1)];
        if (reason != sfr::interp::Reason::blend) return;
        runs = (std::min)(runs, max_blend_images);
        if (!ensure_blend_images(pace_frame ? 0 : runs)) return;
        a = blend_kept.get();
        context = sfr::interp::context(*a, *b);
        color_last = color_now = tracked_state(color.get());
        for (const auto& texture : kept.textures)
            if (texture.resource == color.get()) {
                color_last = texture.last;
                color_now = texture.now;
            }
        ++blend_log.blended;
        const auto& every = blend_dump_every();
        ++blend_dump.blended;
        blend_dump.due = !blend_dump_folder().empty() && blend_dump.written < every[2] &&
                         blend_dump.blended > every[1] && blend_dump.blended % every[0] == 0;
        if (blend_dump.due) {
            blend_dump.present = b->number;
            blend_dump.t.clear();
        }
    }
    using clock = std::chrono::steady_clock;
    const auto ms = [](clock::duration d) { return std::chrono::duration<double, std::milli>(d).count(); };
    const uint32_t undefined = graphics->backend() == GraphicsBackend::vulkan
        ? uint32_t(plume::RenderTextureLayout::UNKNOWN) : ~0u;
    const auto before = sfr::interp::before_run(kept.textures, undefined);
    const auto after = sfr::interp::after_run(kept.textures);
    auto& log = keep_log;
    // Showing the images, each slot is admitted again as its run is about to
    // start (his time_images): one that can no longer make its refresh, or
    // would push the next logic frame back, is left out.
    const auto admit = [&](sfr::pacing::PaceSlot& slot) { return pacing_probe->admit(slot, pace_seconds(), true); };
    bool held_taken = false;
    uint32_t done = 0;
    for (uint32_t run = 0; run < runs; ++run) {
        sfr::pacing::PaceSlot slot{};
        uint32_t image = run;
        if (pace_frame) {
            slot = slots[run];
            pace_tick();
            if (!admit(slot)) continue;
            image = pace_take_image();
            if (image == ~0u) {
                pacing_probe->slot_lost();
                continue;
            }
        }
        const auto wait_start = clock::now();
        wait_runs();
        const auto start = clock::now();
        log.wait_ms += ms(start - wait_start);
        if (done == 0) log.lag_ms += ms(start - kept.submitted);
        if (pace_frame && !admit(slot)) {
            pace_free(image);
            continue;
        }
        if (a) {
            // The GPU is done with the kept frame's constants: its own
            // submission finished before the guest's thread handed this
            // frame over (wait_in_flight), and the run before just now.
            const double t = pace_frame ? slot.t : sfr::interp::blend_t(run, runs);
            blend_log.written += sfr::interp::patch(*a, *b, blend_pairs, context, t);
            const double patch_ms = ms(clock::now() - start);
            blend_log.patch_ms += patch_ms;
            if (pace_frame) pacing_probe->patch_cost(patch_ms / 1000);
            ++blend_log.runs;
            if (blend_dump.due) blend_dump.t.push_back(t);
        }
        auto* target = a ? blend_images[image].texture.get() : nullptr;
        run_before->begin();
        if (run_timer) {
            run_before->resetQueryPool(run_timer.get(), 0, 2);
            run_before->writeTimestamp(run_timer.get(), 0);
        }
        if (a && !held_taken) color_copy(*run_before, held.get(), color_now, true);
        held_taken = held_taken || a;
        change_states(*run_before, before);
        run_before->end();
        run_after->begin();
        if (a) color_copy(*run_after, target, color_last, true);
        change_states(*run_after, after);
        if (a && !pace_frame && run + 1 == runs) color_copy(*run_after, held.get(), color_now, false);
        if (run_timer) run_after->writeTimestamp(run_timer.get(), 1);
        run_after->end();
        const plume::RenderCommandList* lists[] = {run_before.get(), kept.list, run_after.get()};
        graphics->queue().executeCommandLists(lists, 3, nullptr, 0, nullptr, 0, run_fence.get());
        run_pending = true;
        ++done;
        if (a) run_images.push_back(target);
        if (pace_frame) {
            pacing_probe->started(slot, pace_seconds());
            std::lock_guard lock(pace_mutex);
            pacing_probe->enqueue(image, probe_frame, slot);
            pace_next.store(pacing_probe->next_issue(), std::memory_order_relaxed);
            pace_waiting.store(true, std::memory_order_relaxed);
        }
    }
    // Which run was the last is known only now: the held image goes back in
    // a list of its own, before the new frame's.
    if (pace_frame && held_taken) {
        if (std::exchange(restore_pending, false)) graphics->queue().waitForCommandFence(restore_fence.get());
        run_restore->begin();
        color_copy(*run_restore, held.get(), color_now, false);
        run_restore->end();
        graphics->queue().executeCommandLists(run_restore.get(), restore_fence.get());
        restore_pending = true;
    }
    if (!done) {
        ++log.unused;
        return;
    }
    ++log.run_frames;
    log.runs += done;
    log.before += before.size() * done;
    log.after += after.size() * done;
}

// Readbacks of same-sized BGRA images (the frame's and the blend images), in
// one list of their own, waited for: rows top first, 4 bytes a pixel.
std::vector<std::vector<uint8_t>> NativePresentation::Impl::read_textures(
    const std::vector<plume::RenderTexture*>& textures) {
    constexpr uint32_t bytes_per_pixel = 4;
    const uint32_t width = render_width, height = render_height;
    std::vector<std::vector<uint8_t>> images;
    if (!dump_list) {
        dump_list = graphics->queue().createCommandList();
        dump_fence = graphics->device().createCommandFence();
        if (!dump_list || !dump_fence) unavailable("blend dump command list");
    }
    std::vector<std::unique_ptr<plume::RenderBuffer>> buffers;
    uint64_t offset = 0, pitch = uint64_t(width) * bytes_per_pixel, size = pitch * height;
#ifdef _WIN32
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
    if (graphics->backend() == GraphicsBackend::d3d12) {
        const auto desc = static_cast<plume::D3D12Texture*>(color.get())->d3d->GetDesc();
        UINT rows = 0;
        UINT64 row_bytes = 0, total = 0;
        static_cast<plume::D3D12Device*>(&graphics->device())->d3d->GetCopyableFootprints(
            &desc, 0, 1, 0, &footprint, &rows, &row_bytes, &total);
        offset = footprint.Offset;
        pitch = footprint.Footprint.RowPitch;
        size = total;
    }
#endif
    dump_list->begin();
    for (auto* texture : textures) {
        buffers.push_back(graphics->device().createBuffer(plume::RenderBufferDesc::ReadbackBuffer(size)));
        if (!buffers.back()) unavailable("blend dump readback buffer");
        dump_list->barriers(plume::RenderBarrierStage::COPY,
                            plume::RenderTextureBarrier(texture, plume::RenderTextureLayout::COPY_SOURCE));
        if (graphics->backend() == GraphicsBackend::vulkan) {
            VkBufferImageCopy region{};
            region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            region.imageSubresource.layerCount = 1;
            region.imageExtent = {width, height, 1};
            vkCmdCopyImageToBuffer(static_cast<plume::VulkanCommandList*>(dump_list.get())->vk,
                                   static_cast<plume::VulkanTexture*>(texture)->vk, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                   static_cast<plume::VulkanBuffer*>(buffers.back().get())->vk, 1, &region);
        }
#ifdef _WIN32
        else {
            D3D12_TEXTURE_COPY_LOCATION destination{};
            destination.pResource = static_cast<plume::D3D12Buffer*>(buffers.back().get())->d3d;
            destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            destination.PlacedFootprint = footprint;
            D3D12_TEXTURE_COPY_LOCATION source{};
            source.pResource = static_cast<plume::D3D12Texture*>(texture)->d3d;
            source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            static_cast<plume::D3D12CommandList*>(dump_list.get())->d3d->CopyTextureRegion(
                &destination, 0, 0, 0, &source, nullptr);
        }
#endif
    }
    // The frame's image goes back to where the present left it.
    dump_list->barriers(plume::RenderBarrierStage::GRAPHICS,
                        plume::RenderTextureBarrier(color.get(), plume::RenderTextureLayout::COLOR_WRITE));
    dump_list->end();
    graphics->queue().executeCommandLists(dump_list.get(), dump_fence.get());
    graphics->queue().waitForCommandFence(dump_fence.get());
    for (auto& buffer : buffers) {
        const auto* mapped = static_cast<const uint8_t*>(buffer->map());
        if (!mapped) unavailable("mapped blend dump buffer");
        std::vector<uint8_t> image(size_t(width) * height * bytes_per_pixel);
        for (uint32_t y = 0; y < height; ++y)
            std::memcpy(image.data() + size_t(y) * width * bytes_per_pixel, mapped + offset + size_t(y) * pitch,
                        size_t(width) * bytes_per_pixel);
        buffer->unmap();
        images.push_back(std::move(image));
    }
    return images;
}

// The frame after a blended one has been submitted: the real frame the runs
// started from (held), the runs' images and the real frame they lead to, as
// <present>-a-real.bmp, <present>-b<run>-t<t>.bmp and <present>-c-real.bmp.
void NativePresentation::Impl::dump_blend() {
    blend_dump.due = false;
    if (!held || blend_dump.t.empty() || blend_dump.t.size() != run_images.size()) return;
    wait_runs();
    std::vector<plume::RenderTexture*> textures{held.get()};
    for (auto* image : run_images) textures.push_back(image);
    textures.push_back(color.get());
    const auto images = read_textures(textures);
    const std::filesystem::path folder(blend_dump_folder());
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    const auto write = [&](const std::string& name, const std::vector<uint8_t>& pixels) {
        std::ofstream out(folder / name, std::ios::binary);
        const uint32_t size = uint32_t(pixels.size());
        const auto u16 = [&](uint16_t v) { out.put(char(v)); out.put(char(v >> 8)); };
        const auto u32 = [&](uint32_t v) { u16(uint16_t(v)); u16(uint16_t(v >> 16)); };
        out.put('B'); out.put('M'); u32(54 + size); u32(0); u32(54);
        u32(40); u32(render_width); u32(uint32_t(-int32_t(render_height))); u16(1); u16(32);
        u32(0); u32(size); u32(2835); u32(2835); u32(0); u32(0);
        out.write(reinterpret_cast<const char*>(pixels.data()), std::streamsize(size));
    };
    char name[64];
    const auto number = static_cast<unsigned long long>(blend_dump.present);
    std::snprintf(name, sizeof name, "%06llu-a-real.bmp", number);
    write(name, images.front());
    for (size_t run = 0; run < blend_dump.t.size(); ++run) {
        std::snprintf(name, sizeof name, "%06llu-b%zu-t%.3f.bmp", number, run + 1, blend_dump.t[run]);
        write(name, images[run + 1]);
    }
    std::snprintf(name, sizeof name, "%06llu-c-real.bmp", number);
    write(name, images.back());
    ++blend_dump.written;
    std::fprintf(stderr, "INTERP_BLEND_DUMP present=%llu images=%zu folder=%s\n", number, images.size(),
                 folder.string().c_str());
}

// Every 5 s of racing: INTERP_KEEP frames= kept= runs= lag_ms= wait_ms=
// gpu_ms= before= after= unused= (race frames presented, how many were kept,
// runs in all, from a kept frame's submission to its first run, waiting for
// the run before, a run's GPU time, state changes before and after a run, and
// kept frames that never ran).
void NativePresentation::Impl::log_keep() {
    using clock = std::chrono::steady_clock;
    auto& log = keep_log;
    const auto now = clock::now();
    if (log.since == clock::time_point{}) log.since = now;
    if (now - log.since < std::chrono::seconds(5)) return;
    const auto per = [](double value, uint64_t count) { return count ? value / double(count) : 0.0; };
    std::fprintf(stderr,
                 "INTERP_KEEP frames=%llu kept=%llu runs=%llu lag_ms=%.3f wait_ms=%.3f gpu_ms=%.3f before=%.1f after=%.1f unused=%llu\n",
                 static_cast<unsigned long long>(log.frames), static_cast<unsigned long long>(log.kept),
                 static_cast<unsigned long long>(log.runs), per(log.lag_ms, log.run_frames), per(log.wait_ms, log.runs),
                 per(log.gpu_ms, log.timed), per(double(log.before), log.runs), per(double(log.after), log.runs),
                 static_cast<unsigned long long>(log.unused));
    log = {};
    log.since = now;
    if (!blending) return;
    // INTERP_BLEND frames= measured= pair_rate= draws= pair_ms= considered=
    // blended= <reasons> runs= written= patch_ms=: race frames handed over,
    // those with a race frame before them and how many of its draws paired,
    // draws a frame, the pairing's time, kept frames that could run and
    // those that ran blended, why the others did not, and per run the draws
    // written and the time to write them.
    auto& blend = blend_log;
    std::fprintf(stderr, "INTERP_BLEND frames=%llu measured=%llu pair_rate=%.4f draws=%.0f pair_ms=%.3f considered=%llu blended=%llu",
                 static_cast<unsigned long long>(blend.frames), static_cast<unsigned long long>(blend.measured),
                 per(blend.pair_rate, blend.measured), per(double(blend.draws), blend.frames),
                 per(blend.pair_ms, blend.frames), static_cast<unsigned long long>(blend.considered),
                 static_cast<unsigned long long>(blend.blended));
    for (size_t r = 1; r < blend.reasons.size(); ++r)
        if (blend.reasons[r])
            std::fprintf(stderr, " %s=%llu", sfr::interp::reason_name(sfr::interp::Reason(r)),
                         static_cast<unsigned long long>(blend.reasons[r]));
    std::fprintf(stderr, " runs=%llu written=%.1f patch_ms=%.3f\n", static_cast<unsigned long long>(blend.runs),
                 per(double(blend.written), blend.runs), per(blend.patch_ms, blend.runs));
    blend = {};
}

bool NativePresentation::Impl::present_frame(bool queued) {
    probe_arrive();
    if (queued) replay_frame();
    // SFR_INTERP_PRESENT: a race frame on a display faster than 61 Hz goes
    // through the pacer; any other frame is presented at once, and what was
    // still waiting is not shown. Vulkan's swap chain with VSync on (FIFO)
    // is left alone: presenting ahead filled its queue and the present
    // thread waited for images (measured), so it shows real frames only.
    pace_frame = false;
    if (pace_present && pacing_probe) {
        pace_sample_display();
        const bool d3d12 = graphics->backend() == GraphicsBackend::d3d12;
        // The swap chain's mode can change when it is resized: D3D12 presents
        // a refresh ahead (pace_show), Vulkan without VSync at the image's
        // refresh.
        pacing_probe->presenting(d3d12);
        const bool idle = !swap_chain || pacing_probe->real_only() || (!d3d12 && swap_chain->isVsyncEnabled());
        pace_idle.store(idle, std::memory_order_relaxed);
        if (queued && probe_racing && !idle)
            pace_frame = true;
        else
            pace_stop();
    }
    // SFR_INTERP_KEEP: the frame kept last time runs again before this one is
    // submitted; this one is kept if it is a whole race frame.
    bool keep = false;
    if (third_list) {
        if (queued) {
            if (blending) blend_arrive();
            if (pace_frame) {
                // His time_images: blended images only for a pair his policy
                // takes; the real one keeps to its display time either way.
                pace_state = present_state;
                const bool blend = kept.valid && blend_kept && blend_current && blend_kept == blend_last &&
                                   blend_reason == sfr::interp::Reason::blend;
                pace_plan = pacing_probe->plan(pace_seconds(), blend, true);
            }
            run_kept();
        } else {
            kept.valid = false;  // a present on the guest's thread: the lists do not turn as kept frames need
        }
        // SFR_INTERP_BLEND: this frame is the one the next pairs with.
        if (blending) {
            blend_last = queued ? std::move(blend_current) : nullptr;
            blend_current.reset();
            blend_kept.reset();
        }
        keep = queued && probe_racing && !frame_broken && list_begun &&
               !(pace_present && pace_idle.load(std::memory_order_relaxed));
        frame_broken = false;
        if (queued && probe_racing) ++keep_log.frames;
    }
    const auto send_queued = [this] {
        end_list();
        run_list_now();
        swap_lists();
    };
    // No image: the frame's draws stay in the open list for the next present,
    // but a queued frame's list has to go, as the next one begins its own.
    const auto refused = [&] {
        if (queued) send_queued();
        return false;
    };
    uint32_t texture_index = 0;
    plume::RenderCommandSemaphore* acquired_signal = nullptr;
    plume::RenderCommandSemaphore* rendered_signal = nullptr;
    plume::RenderTexture* swap_texture = nullptr;
    // Paced, the real image is copied into one of the pool's, which is shown
    // later; nothing of the window is touched here.
    uint32_t real_image = ~0u;
    if (pace_frame) {
        for (uint32_t i = 0; i < pace_plan.count && real_image == ~0u; ++i)
            if (pace_plan.slots[i].real) real_image = pace_take_image();
    } else {
    if (!acquired.empty()) {
        acquired_signal = acquired[next_acquired].get();
        next_acquired = (next_acquired + 1) % uint32_t(acquired.size());
    }
    if (!swap_chain->acquireTexture(acquired_signal, &texture_index)) {
#ifdef __ANDROID__
        std::cerr << "NATIVE_PRESENTATION acquire_refused result=" << swap_chain_result(false)
                  << " rebuild=1\n";
        rebuild_swap_chain = true;  // the surface went away
        return refused();
#endif
        if (++acquire_failures <= 8) {
            std::cerr << "NATIVE_PRESENTATION acquire_refused attempt=" << acquire_failures
                      << " result=" << swap_chain_result(false) << '\n';
#ifdef SFR_IOS
            if (acquire_failures > 4) {
                rebuild_swap_chain = true;  // a new size did not help: a new surface
                return refused();
            }
#endif
            resize_swap_chain = true;
            return refused();
        }
        throw std::runtime_error(with_result("failed to acquire native presentation texture", swap_chain_result(false)));
    }
    acquire_failures = 0;
    if (texture_index >= swap_chain->getTextureCount() ||
        (acquired_signal && texture_index >= rendered.size()))
        throw std::runtime_error("acquired native presentation image index is out of range");
    if (acquired_signal) rendered_signal = rendered[texture_index].get();
    swap_texture = swap_chain->getTexture(texture_index);
    if (!swap_texture)
        throw std::runtime_error("acquired native presentation texture is unavailable");
#ifdef _WIN32
    if (graphics->backend() == GraphicsBackend::d3d12 && !static_cast<plume::D3D12Texture*>(swap_texture)->d3d)
        throw std::runtime_error("acquired native presentation texture is unavailable");
#endif
    }
    // Paced, the frame's GPU time is measured when the last measurement has
    // been read.
    const bool stamp = pace_frame && frame_timer && read_frame_timer();
    const auto record = [&](bool end_stamp) {
        if (present_state.capture) record_capture();
        if (!pace_frame) record_present(swap_texture, texture_index, queued);
        else if (real_image != ~0u) record_real(real_image);
        if (end_stamp) command_list->writeTimestamp(frame_timer.get(), 1);
    };

    // The copy to the swap-chain texture follows the frame's draws in their
    // own list; pipelined, the frame is submitted without waiting for it.
    if (!queued) {
        if (pipelined()) ensure_open();
        else {
            flush();
            begin_list();
        }
    }
    if (keep) {
        // The frame's draws end its list, which is kept; the copy to the
        // window and the overlays go into a list of their own, and the two
        // are submitted together. The kept textures' states are noted where
        // the frame's list leaves them and where the present leaves them.
        end_list();
        kept.textures = sfr::interp::kept_textures(first_states);
        for (auto& texture : kept.textures) texture.last = tracked_state(texture.resource);
        auto& present = present_lists[present_index];
        present_index ^= 1;
        std::swap(command_list, present);
        command_list->begin();
        record(stamp);
        command_list->end();
        std::swap(command_list, present);
        for (auto& texture : kept.textures) texture.now = tracked_state(texture.resource);
        if (stamp) {
            stamp_list->begin();
            stamp_list->resetQueryPool(frame_timer.get(), 0, 2);
            stamp_list->writeTimestamp(frame_timer.get(), 0);
            stamp_list->end();
            frame_timed = true;
        }
        const plume::RenderCommandList* stamped[] = {stamp_list.get(), command_list.get(), present.get()};
        const plume::RenderCommandList* const* lists = stamp ? stamped : stamped + 1;
        graphics->queue().executeCommandLists(const_cast<const plume::RenderCommandList**>(lists), stamp ? 3 : 2,
                                              acquired_signal ? &acquired_signal : nullptr,
                                              acquired_signal ? 1 : 0, rendered_signal ? &rendered_signal : nullptr,
                                              rendered_signal ? 1 : 0, fence.get());
        wait_semaphore = signal_semaphore = nullptr;
        swap_lists();
        kept.valid = true;
        kept.list = spare_list.get();
        if (blending) blend_kept = blend_last;
        kept.submitted = std::chrono::steady_clock::now();
        ++keep_log.kept;
    } else {
        record(false);
        wait_semaphore = acquired_signal;
        signal_semaphore = rendered_signal;
        if (queued) send_queued();
        else {
            end_list();
            if (pipelined()) {
                submit();
                open = false;
                for (auto& callback : after_flush) callback(false);
            } else {
                execute();
            }
        }
    }
    capture_presents.fetch_add(1, std::memory_order_release);
    if (blend_dump.due) dump_blend();
    if (third_list && probe_racing) log_keep();
    if (pace_frame) {
        // His real slot: admitted once its list is submitted, and shown at
        // its time; a frame without one (the next frame reaches the same
        // refresh) is never shown, but the next starts from it.
        const double now = pace_seconds();
        pacing_probe->real_submitted(now);
        for (uint32_t i = 0; i < pace_plan.count; ++i) {
            auto slot = pace_plan.slots[i];
            if (!slot.real) continue;
            if (real_image == ~0u) {
                pacing_probe->slot_lost();
            } else if (!pacing_probe->admit(slot, now, false)) {
                pace_free(real_image);
            } else {
                pacing_probe->real_queued(slot);
                std::lock_guard lock(pace_mutex);
                pacing_probe->enqueue(real_image, probe_frame, slot);
                pace_next.store(pacing_probe->next_issue(), std::memory_order_relaxed);
                pace_waiting.store(true, std::memory_order_relaxed);
            }
            real_image = ~0u;
            break;
        }
        if (real_image != ~0u) pace_free(real_image);
        pace_tick();
        return true;
    }
    if (!swap_chain->present(texture_index, rendered_signal ? &rendered_signal : nullptr, rendered_signal ? 1 : 0)) {
#ifdef __ANDROID__
        std::cerr << "NATIVE_PRESENTATION present_refused result=" << swap_chain_result(true)
                  << " rebuild=1\n";
        rebuild_swap_chain = true;
        return false;
#endif
        // Made again next frame (the window is still shown below: a hidden
        // one may be what refuses).
        if (!present_refused())
            throw std::runtime_error(with_result("failed to present native swap-chain texture", swap_chain_result(true)));
    } else {
        present_failures = 0;
        suboptimal_kept = false;
    }
    return true;
}

void NativePresentation::wait_for_present() { impl_->wait_for_present(); }
void NativePresentation::note_race_frame(bool racing) { impl_->probe_racing_next = racing; }
bool NativePresentation::wants_race_frames() {
    return sfr::pacing::probe_enabled() || Impl::replay_count() != 0 || Impl::keep_count() != 0;
}
bool NativePresentation::keeps_frames() { return Impl::keep_count() != 0; }

interp::LiveFrame* NativePresentation::blend_frame() {
    auto& impl = *impl_;
    if (!impl.blending || (impl.pace_present && impl.pace_idle.load(std::memory_order_relaxed))) return nullptr;
    if (!impl.blend_recording) {
        // Sized as the last frame was: a race frame then grows nothing.
        impl.blend_recording = std::make_shared<interp::LiveFrame>();
        auto& frame = *impl.blend_recording;
        const size_t draws = impl.blend_reserve_draws.load(std::memory_order_relaxed);
        frame.keys.reserve(draws);
        frame.matrices.reserve(draws);
        frame.draws.reserve(draws);
        frame.values.reserve(impl.blend_reserve_values.load(std::memory_order_relaxed));
    }
    return impl.blend_recording.get();
}

void NativePresentation::present(uint32_t area_width, uint32_t area_height, float display_aspect) {
    impl_->refuse_during_gpu_wait();
    if (!impl_->resize_script.empty()) impl_->run_resize_script();
    impl_->emit_deferred_clear();
    // The first frame shows the window, and the achievement notification or page
    // (screen_overlay.h) uploads textures: those stay on this thread.
    const bool layers_shown = screen_layers_shown();
    const bool async = impl_->present_async_enabled() && impl_->shown && !layers_shown;
    if (async) impl_->wait_for_present();
    else impl_->drain();
    // The present thread is done with the last frame: this one's race flag
    // (the pacing probe and SFR_INTERP_REPLAY read it there).
    impl_->probe_racing = impl_->probe_racing_next;
    if (sfr::pacing::probe_enabled()) {
        if (!impl_->pacing_probe) {
            impl_->pacing_probe = std::make_unique<sfr::pacing::PacingProbe>();
            // Its present model is set again every frame (present_frame).
            if (impl_->pace_present)
                impl_->pacing_probe->presenting(impl_->graphics->backend() == GraphicsBackend::d3d12);
        }
        impl_->probe_query_display();
        ++impl_->probe_frame;
    }

#if defined(__ANDROID__) || defined(SFR_IOS)
    // Back from the background: draw into the new surface, or skip the frame.
    if ((impl_->rebuild_swap_chain || !impl_->swap_chain) && !impl_->rebuild_surface()) return;
#endif
    // The window was resized (or went full screen): the swap chain follows
    // once nothing in flight still uses its textures.
    if (impl_->swap_chain->needsResize() || std::exchange(impl_->resize_swap_chain, false)) {
        impl_->pace_stop();
        impl_->flush();
        impl_->wait_presentation_queue();
        const auto pace_lock = impl_->pace_settle();
        impl_->blit_targets.clear();
        const std::pair old_size{impl_->swap_chain->getWidth(), impl_->swap_chain->getHeight()};
        if (!impl_->swap_chain->resize()) {
#ifdef __ANDROID__
            // The surface was lost (VK_ERROR_SURFACE_LOST_KHR on phones when
            // the window changes): make it again from the window next frame.
            impl_->rebuild_swap_chain = true;
            return;
#endif
            // A minimized window has no size to resize to (Plume refuses 0x0):
            // skip the frame and resize once it is back. Minimizing the game
            // used to close it on D3D12.
#ifdef _WIN32
            RECT client{};
            const bool minimized = IsIconic(impl_->window) ||
                (GetClientRect(impl_->window, &client) && (client.right <= 0 || client.bottom <= 0));
#else
            int window_width = 0, window_height = 0;
            SDL_GetWindowSize(impl_->window, &window_width, &window_height);
            const bool minimized = (SDL_GetWindowFlags(impl_->window) & SDL_WINDOW_MINIMIZED) ||
                window_width <= 0 || window_height <= 0;
#endif
            if (minimized) {
                impl_->resize_swap_chain = true;
                std::this_thread::sleep_for(std::chrono::milliseconds(16));  // no frame to pace by
                return;
            }
            // Dragging the window edge can leave a size the surface refuses
            // for a moment (it changes again before the swap chain is made):
            // try again next frame, and give up only if it keeps failing.
            if (sfr::failure_within_limit(impl_->resize_failures)) {
                std::cerr << "NATIVE_PRESENTATION resize_refused attempt=" << impl_->resize_failures << '\n';
                impl_->resize_swap_chain = true;
                return;
            }
#ifdef SFR_IOS
            impl_->rebuild_swap_chain = true;  // a new surface on the same layer, next frame
            return;
#endif
            throw std::runtime_error("failed to resize the native swap chain");
        }
        impl_->resize_failures = 0;
        // The window did change size: that is why the presents before this were
        // refused, so they do not count towards giving up. A queued present
        // meets this at every step of a window being dragged.
        if (old_size != std::pair{impl_->swap_chain->getWidth(), impl_->swap_chain->getHeight()})
            impl_->acquire_failures = impl_->present_failures = 0;
        impl_->rebuild_swap_chain_sync();
        if (impl_->blit_pipeline) impl_->build_blit_targets();
        std::cerr << "NATIVE_PRESENTATION resized images=" << impl_->swap_chain->getTextureCount()
                  << " size=" << impl_->swap_chain->getWidth() << 'x' << impl_->swap_chain->getHeight() << '\n';
    }
#ifndef _WIN32
    // Wayland maps a window only once it is shown, and a frame presented
    // into a window not yet mapped is never shown on screen: Mesa's Wayland
    // swap chain then waited for it for good, and the game stopped at its
    // first frame. There the window is shown first; elsewhere after the
    // first frame, as before (no empty window flashes up).
    if (!impl_->shown && impl_->wayland) impl_->show_window();
#endif
    const bool part = area_width && area_height && area_width <= impl_->width &&
                      area_height <= impl_->height && (area_width != impl_->width || area_height != impl_->height);
    impl_->presented_area = part ? std::pair{area_width, area_height} : std::pair{impl_->width, impl_->height};
    impl_->presented_aspect = part ? display_aspect : 0.0f;
    const auto [shown_width, shown_height] = impl_->presented_area;
    // Scaled into the window keeping its shape, the rest black; a straight
    // copy when the window is exactly the framebuffer and supports transfers.
    const uint32_t out_width = impl_->swap_chain->getWidth(), out_height = impl_->swap_chain->getHeight();
    // Live window shape (aspect_settings.h visible_width): a window narrower
    // than a wide frame shows its middle, so a window made narrower while
    // the game runs keeps the picture's height and loses the sides, as a
    // frame made for it would (the race is hor+). The frame keeps its size.
    // `fit` is the frame's width the window is fitted to: what a part of the
    // frame is sized by too, so a 16:9 menu fills the window's height as the
    // race does. Only a picture shown at the frame's own shape is cropped
    // (the whole frame, or the race's layout stretched over it, as a console
    // does): a part with a shape of its own (a 16:9 screen, a two-player
    // split) is shown whole, black at its sides as before.
    const uint32_t fit = impl_->crop_to_window.load(std::memory_order_relaxed)
        ? sfr::aspect::visible_width(out_width, out_height, impl_->width, impl_->height) : impl_->width;
    const bool cropped = fit < impl_->width && !(part && display_aspect > 0.0f);
    const uint32_t visible = cropped ? fit : impl_->width;
    impl_->shown_width.store(visible, std::memory_order_relaxed);
    // A copy moves bytes, so only into a swap chain of the framebuffer's own
    // channel order: Android's is RGBA, and copying the BGRA frame there
    // swapped red and blue (a 1920x1080 screen at render scale 150%).
    const bool can_copy = swap_chain_format == plume::RenderFormat::B8G8R8A8_UNORM &&
        (impl_->graphics->backend() != GraphicsBackend::vulkan ||
         (static_cast<plume::VulkanSwapChain*>(impl_->swap_chain.get())->createInfo.imageUsage & VK_IMAGE_USAGE_TRANSFER_DST_BIT));
    // The Pause Gesture's gauge and the touch controls are drawn by the blit
    // too, so they take the blit.
    const float pause = pause_gauge();
    const bool touch_shown = touch_controls_active();
    // The frame-rate readout (Issue #236), counted at each present.
    const bool fps_shown = fps_overlay_enabled();
    if (fps_shown)
        impl_->fps.presented(std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count());
    // While the Avatar's model loads, the frame is drawn (not copied) so a
    // line can be written over it.
    const uint32_t model_loading = impl_->model_overlay.load(std::memory_order_relaxed);
    // So is it while an Avatar races without a model (avatar_notice.h).
    std::string model_line;
    if (model_loading != ~0u) model_line = "LOADING AVATAR MODEL " + std::to_string(model_loading / 10) + "%";
    else {
        const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        std::lock_guard lock(impl_->avatar_notice_lock);
        model_line = impl_->avatar_notice.line(now);
    }
    // "SCREENSHOT SAVED" for a moment (screenshot.h): drawn over the frame
    // after it is copied, so never in a screenshot.
    if (model_line.empty()) model_line = sfr::screenshot::current_line();
    // The button prompts under the game's pose figures (Issue #284,
    // control_prompts.h), drawn after the blit.
    const std::vector<prompts::Sighting> sightings = prompts::enabled() ? prompts::take_sightings() : std::vector<prompts::Sighting>{};
    const bool stretch = !can_copy || part || cropped || out_width != impl_->render_width || out_height != impl_->render_height ||
                         pause > 0.0f || touch_shown || fps_shown || !model_line.empty() || layers_shown || !sightings.empty();
    // What to show is decided here; record_present puts it in the frame's list
    // and present_frame submits and shows it, on either thread.
    auto& frame = impl_->present_state;
    impl_->hand_on_captures();
    {
        // One a present refused (no image) still waits in the frame.
        std::lock_guard lock(impl_->capture_mutex);
        if (!frame.capture && impl_->capture_wanted) {
            frame.capture = std::move(impl_->capture_wanted);
            impl_->capture_wanted = nullptr;
        }
    }
    if (frame.capture) {
        const auto shown = impl_->render_rectangle({0, 0, int32_t(shown_width), int32_t(shown_height)});
        frame.area_width = uint32_t(shown.right);
        frame.area_height = uint32_t(shown.bottom);
        frame.shape = impl_->presented_aspect;
    }
    frame.stretch = stretch;
    frame.width = out_width;
    frame.height = out_height;
    frame.prompts.clear();
    frame.notice.clear();
    if (stretch) {
        impl_->build_blit();
        // The window keeps the framebuffer's shape, not the shown part's: a
        // console stretches the title's back buffer over the whole display,
        // so the 880x720 the loading screens set fills the same 16:9 area the
        // rest of the game does. Keeping its own shape made the loading
        // screens narrower than the game, very visibly so on a 20:9 phone.
        // The part keeps the size it has inside the whole framebuffer as that
        // is scaled into the window (the same as frames presented whole, so a
        // window of another shape than the framebuffer does not make it jump),
        // never more than the window holds (plain_race_loading.h).
        const auto shown_view = plain_loading::present_view(out_width, out_height, fit, impl_->height, part,
                                                            display_aspect,
                                                            impl_->corner_anchor.load(std::memory_order_relaxed));
        const float view_width = shown_view.width, view_height = shown_view.height;
        const plume::RenderViewport& viewport = frame.viewport = plume::RenderViewport(shown_view.x, shown_view.y, view_width, view_height);
        // The shown part of the framebuffer (all of it when the game names no
        // area: 0 here would sample its corner texel over the whole window).
        const auto shown = impl_->render_rectangle({0, 0, int32_t(shown_width), int32_t(shown_height)});
        // The area as floats, then the touch controls as half floats (blit.hlsl).
        auto& constants = frame.constants;
        constants.fill(0);
        const float area[2] = {float(shown.right) / float(impl_->render_width),
                               float(shown.bottom) / float(impl_->render_height)};
        // Cropped, the blit samples the middle: from its left edge (the
        // origin word, blit.hlsl), its width.
        float blit_area[2] = {area[0], area[1]}, origin = 0.0f;
        // The whole frame as placed in the window, past its edges when
        // cropped: the mouse pointer and the button prompts are the frame's.
        float frame_view[4] = {shown_view.x, shown_view.y, view_width, view_height};
        if (cropped) {
            const float kept = float(visible) / float(impl_->width);
            origin = area[0] * (1.0f - kept) * 0.5f;
            blit_area[0] = area[0] * kept;
            const float whole = view_width * float(impl_->width) / float(visible);
            frame_view[0] = shown_view.x - (whole - view_width) * 0.5f;
            frame_view[2] = whole;
        }
        std::memcpy(constants.data(), blit_area, sizeof blit_area);
        // The controls keep their shape in an image of any aspect (Issue #443,
        // touch_controls.h): the touch reader lays them out for this viewport.
        const float image_aspect = touch_image_aspect(viewport.width, viewport.height);
#ifdef _WIN32
        // No touch reader here: SFR_TOUCH_CONTROLS=1 shows them at rest.
        TouchOverlay overlay = touch_shown ? touch_overlay_at_rest(image_aspect) : TouchOverlay{};
#else
        TouchOverlay overlay = touch_shown ? touch_overlay() : TouchOverlay{};
#endif
        overlay.readout = fps_readout_word(fps_shown, impl_->fps.value(), fps_overlay_inset()) |
                          (touch_names_shown() ? 0u : touch_names_hidden_bit);
        // START's circle becomes the gauge: state 3 plus how far.
        if (pause > 0.0f) overlay.circle[TouchControls::start] = {touch_anchor_x(0.075f, image_aspect), 0.86f, 0.05f,
                                                               3.0f + (std::min)(pause, 1.0f)};
        const auto touch_words = pack_touch_overlay(overlay);
        std::copy(touch_words.begin(), touch_words.end(), constants.begin() + 2);
        std::memcpy(constants.data() + 2 + blit_origin_word, &origin, sizeof origin);
        impl_->touch_view = {viewport.x, viewport.y, viewport.width, viewport.height, float(out_width), float(out_height)};
        set_pointer_view(frame_view[0], frame_view[1], frame_view[2], frame_view[3], float(out_width), float(out_height));
        if (!sightings.empty()) {
            // Pixel art of solid rectangles (control_prompts.h), cleared a
            // colour at a time in small batches like the line below.
            const float* view = frame_view;
            const int w = int(out_width), h = int(out_height);
            std::vector<plume::RenderRect> batch;
            for (const prompts::Sighting& sighting : sightings) {
                const auto bindings = prompts::bindings(sighting.player);
                const auto pieces = prompts::prompt_pieces(sighting.action, prompts::device(sighting.player, touch_shown),
                                                           bindings ? *bindings : default_bindings(sighting.player));
                if (pieces.empty()) continue;
                const auto at = prompts::place_prompt(sighting, prompts::prompt_size(pieces), view, area, w, h);
                auto rects = prompts::prompt_rectangles(pieces, at.x, at.y, at.unit);
                std::stable_sort(rects.begin(), rects.end(),
                                 [](const prompts::Rect& a, const prompts::Rect& b) { return a.colour < b.colour; });
                for (size_t begin = 0; begin < rects.size();) {
                    const uint32_t colour = rects[begin].colour;
                    batch.clear();
                    size_t end = begin;
                    for (; end < rects.size() && rects[end].colour == colour; ++end) {
                        const plume::RenderRect r{std::clamp(rects[end].left, 0, w), std::clamp(rects[end].top, 0, h),
                                                  std::clamp(rects[end].right, 0, w), std::clamp(rects[end].bottom, 0, h)};
                        if (r.left < r.right && r.top < r.bottom) batch.push_back(r);
                    }
                    begin = end;
                    const plume::RenderColor value(float((colour >> 16) & 0xFF) / 255.0f, float((colour >> 8) & 0xFF) / 255.0f,
                                                   float(colour & 0xFF) / 255.0f, 1.0f);
                    frame.prompts.add(value, batch);
                }
            }
        }
        if (!model_line.empty()) {
            // "LOADING AVATAR MODEL 45%" in the frame's lower left corner, on a
            // dark band, so a model that takes seconds does not look like a hang;
            // or why an Avatar races with nothing drawn for it.
            const std::string& line = model_line;
            const int px = (std::max)(2, int(view_height / 180.0f));
            const int x = int(viewport.x) + 4 * px, y = int(viewport.y + view_height) - 13 * px;
            const int w = int(out_width), h = int(out_height);
            std::vector<plume::RenderRect> pixels;
            glyph_rectangles(pixels, line, x, y, px, w, h);
            const plume::RenderRect band{std::clamp(x - 2 * px, 0, w), std::clamp(y - 2 * px, 0, h),
                                         std::clamp(x + int(line.size()) * 6 * px + px, 0, w), std::clamp(y + 9 * px, 0, h)};
            if (band.left < band.right && band.top < band.bottom)
                frame.notice.add(plume::RenderColor(0.02f, 0.03f, 0.06f, 1.0f), {&band, 1});
            frame.notice.add(plume::RenderColor(0.90f, 0.95f, 1.0f, 1.0f), pixels);
        }
    } else {
        set_pointer_view(0.0f, 0.0f, float(out_width), float(out_height), float(out_width), float(out_height));
    }
    if (async) {
        impl_->ensure_open_async();
        // The frame before has been submitted (wait_for_present): once the GPU
        // is done with it, its list is the next one recorded.
        impl_->wait_in_flight();
        for (auto& callback : impl_->before_submit) callback();
        // SFR_INTERP_BLEND: the frame's draws go with it to the present
        // thread, which is done with the last frame's (wait_for_present).
        if (impl_->blending) {
            ++impl_->blend_presents;
            if (auto* frame = impl_->blend_recording.get()) {
                frame->racing = impl_->probe_racing;
                frame->number = impl_->blend_presents;
            }
            impl_->blend_handoff = std::move(impl_->blend_recording);
        }
        impl_->enqueue_list_work([](Impl& impl) { impl.present_frame(true); });
        impl_->present_entry.store(impl_->queue_tail.load(std::memory_order_relaxed), std::memory_order_release);
        impl_->open = false;
        for (auto& callback : impl_->after_flush) callback(false);
    } else {
        impl_->blend_recording.reset();  // shown on this thread: no run follows it
        if (!impl_->present_frame(false)) return;
    }
    if (!impl_->shown) impl_->show_window();
    // A window of another size settled: the frame's targets follow it.
    impl_->follow_window(out_width, out_height);
}

void NativePresentation::Impl::show_window() {
#ifdef _WIN32
    ShowWindow(window, SW_SHOWNORMAL);
    UpdateWindow(window);
    // Come to the front: the launcher allowed this process to take the
    // foreground, and a game that opens behind other windows is easy to miss.
    SetForegroundWindow(window);
#else
    SDL_ShowWindow(window);
#endif
    if (start_fullscreen) set_fullscreen(window, true);
    shown = true;
}

// Small built-in 5x7 glyphs keep the startup screen independent of font
// files, guest shaders, game assets, and the shader pack being prepared.
// Each is five columns, bit 0 the top row; null for a space or anything else.
namespace {
const uint8_t* glyph(char c) {
    static constexpr uint8_t letters[26][5] = {
        {126,17,17,17,126},{127,73,73,73,54},{62,65,65,65,34},{127,65,65,34,28},
        {127,73,73,73,65},{127,9,9,9,1},{62,65,73,73,122},{127,8,8,8,127},
        {0,65,127,65,0},{32,64,65,63,1},{127,8,20,34,65},{127,64,64,64,64},
        {127,2,12,2,127},{127,4,8,16,127},{62,65,65,65,62},{127,9,9,9,6},
        {62,65,81,33,94},{127,9,25,41,70},{70,73,73,73,49},{1,1,127,1,1},
        {63,64,64,64,63},{31,32,64,32,31},{63,64,56,64,63},{99,20,8,20,99},
        {7,8,112,8,7},{97,81,73,69,67}};
    static constexpr uint8_t digits[10][5] = {
        {62,81,73,69,62},{0,66,127,64,0},{66,97,81,73,70},{33,65,69,75,49},
        {24,20,18,127,16},{39,69,69,69,57},{60,74,73,73,48},{1,113,9,5,3},
        {54,73,73,73,54},{6,73,73,41,30}};
    static constexpr uint8_t percent[5] = {35,19,8,100,98};
    static constexpr uint8_t period[5] = {0,96,96,0,0};
    if (c >= 'A' && c <= 'Z') return letters[c - 'A'];
    if (c >= '0' && c <= '9') return digits[c - '0'];
    if (c == '%') return percent;
    if (c == '.') return period;
    return nullptr;
}

// The pixels of `text` at (x, y), each glyph pixel `scale` across, appended
// as rectangles; clipped to `width` x `height`.
void glyph_rectangles(std::vector<plume::RenderRect>& out, const std::string& text, int x, int y, int scale,
                      int width, int height) {
    for (char c : text) {
        if (const uint8_t* const columns = glyph(c))
            for (int col = 0; col < 5; ++col)
                for (int row = 0; row < 7; ++row)
                    if (columns[col] & (1 << row)) {
                        const plume::RenderRect rect{std::clamp(x + col * scale, 0, width), std::clamp(y + row * scale, 0, height),
                                                     std::clamp(x + (col + 1) * scale, 0, width),
                                                     std::clamp(y + (row + 1) * scale, 0, height)};
                        if (rect.left < rect.right && rect.top < rect.bottom) out.push_back(rect);
                    }
        x += 6 * scale;
    }
}
}

bool NativePresentation::preparation_progress(size_t completed, size_t total, bool cancelling) {
    pump_events();
#ifdef _WIN32
    if (GetForegroundWindow() == impl_->window && (GetAsyncKeyState(VK_ESCAPE) & 0x8000))
        impl_->close_requested = true;
#else
    if (SDL_GetKeyboardState(nullptr)[SDL_SCANCODE_ESCAPE]) impl_->close_requested = true;
#endif
    cancelling = cancelling || close_requested();
    const int w = int(width()), h = int(height());
    const int scale = (std::max)(1, (std::min)(w / 200, h / 110));
    const auto rectangle = [&](int x, int y, int right, int bottom) -> plume::RenderRect {
        return {std::clamp(x,0,w), std::clamp(y,0,h), std::clamp(right,0,w), std::clamp(bottom,0,h)};
    };
    const auto text = [&](const std::string& value, int y, const std::array<float,4>& color) {
        std::vector<plume::RenderRect> pixels;
        glyph_rectangles(pixels, value, (w - int(value.size()) * 6 * scale) / 2, y, scale, w, h);
        // Keep clear batches small: some D3D12 drivers fail with hundreds of
        // rectangles in one ClearRenderTargetView call.
        for (size_t offset = 0; offset < pixels.size(); offset += 16)
            clear(NativeClear{.color=true,.color_value=color},
                  std::span(pixels).subspan(offset, (std::min)(size_t(16), pixels.size() - offset)));
    };
    clear(NativeClear{.color=true,.depth=true,.stencil=true,.color_value={0.018f,0.025f,0.048f,1}});
    text(cancelling ? "CANCELLING" : "PREPARING PIPELINES", h/2-20*scale,{0.90f,0.95f,1,1});
    const int left=w/6, right=w-w/6, top=h/2;
    auto background=rectangle(left,top,right,top+4*scale);
    if (background.left < background.right && background.top < background.bottom)
        clear(NativeClear{.color=true,.color_value={0.10f,0.15f,0.22f,1}},std::span(&background,1));
    const int fill = total ? int(double(right-left)*double((std::min)(completed,total))/double(total)) : 0;
    auto bar=rectangle(left,top,left+fill,top+4*scale);
    if (bar.left < bar.right && bar.top < bar.bottom)
        clear(NativeClear{.color=true,.color_value={0.10f,0.72f,0.95f,1}},std::span(&bar,1));
    text(std::to_string(completed)+" OF "+std::to_string(total),h/2+10*scale,{0.60f,0.78f,0.9f,1});
#ifdef __ANDROID__
    text("HOLD BACK TO CANCEL",h/2+25*scale,{0.45f,0.55f,0.65f,1});
#else
    text("ESC TO CANCEL",h/2+25*scale,{0.45f,0.55f,0.65f,1});
#endif
    present();
    return !close_requested();
}

void NativePresentation::finish_preparation() {
    flush();
    clear(NativeClear{.color=true,.depth=true,.stencil=true,.color_value={0,0,0,1}});
    flush();
}

void NativePresentation::pump_events() {
#ifdef _WIN32
    // The window's own thread handles its messages (WindowThread). Windows
    // reads no touches, but SFR_TOUCH_CONTROLS=1 shows the controls at rest,
    // following the scene (hidden in movies and story scenes, Issue #274).
    if (touch_controls_enabled()) {
        static TouchControls resting;
        resting.set_options(touch_options_chosen());
        resting.set_layout(touch_layout_chosen());
        resting.update({}, 0.0f, touch_scene());
        publish_touch_controls(resting.state(), resting.overlay());
    }
#else
    // SDL keeps keyboard and controller state from these events too.
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        if (event.type == SDL_QUIT ||
            (event.type == SDL_WINDOWEVENT && event.window.event == SDL_WINDOWEVENT_CLOSE))
            impl_->close_requested = true;
        if (event.type == SDL_FINGERDOWN && impl_->brief_touches.size() < 16)
            impl_->brief_touches.push_back({int64_t(event.tfinger.fingerId), event.tfinger.x, event.tfinger.y, 6});
#if !defined(__ANDROID__) && !defined(SFR_IOS)
        // The mouse moved over the game is the Kinect hand cursor (Issue #217);
        // touches are read on their own.
        if (event.type == SDL_MOUSEMOTION && event.motion.which != SDL_TOUCH_MOUSEID) {
            int window_width = 0, window_height = 0;
            SDL_GetWindowSize(impl_->window, &window_width, &window_height);
            if (window_width > 0 && window_height > 0)
                if (const auto at = pointer_from_window(float(event.motion.x) / float(window_width),
                                                        float(event.motion.y) / float(window_height)))
                    publish_pointer((*at)[0], (*at)[1]);
        }
#endif
        if (event.type == SDL_KEYDOWN && event.key.keysym.sym == SDLK_RETURN && (event.key.keysym.mod & KMOD_ALT) &&
            !event.key.repeat)
            set_fullscreen(impl_->window, !(SDL_GetWindowFlags(impl_->window) & SDL_WINDOW_FULLSCREEN_DESKTOP));
#ifdef SFR_IOS
        // SDL does not hold this pump on iOS: the game waits here itself.
        if (event.type == SDL_APP_WILLENTERBACKGROUND) impl_->wait_in_background();
#endif
#ifdef __ANDROID__
        // SDL holds this pump while the app is paused; back in front, the
        // window has a new surface.
        if (event.type == SDL_APP_DIDENTERFOREGROUND) impl_->rebuild_swap_chain = true;
        if (event.type == SDL_KEYDOWN && event.key.keysym.scancode == SDL_SCANCODE_AC_BACK) {
            if (!event.key.repeat) impl_->back_down_ms = SDL_GetTicks();
            else impl_->close_requested = true;  // Android repeats a long press
        }
        if (event.type == SDL_KEYUP && event.key.keysym.scancode == SDL_SCANCODE_AC_BACK) impl_->back_down_ms = 0;
#endif
    }
    // Touches are read whenever the controls are on: one brings them back
    // over a connected controller (touch_controls.h).
    if (touch_controls_enabled()) impl_->read_touch_controls();
#ifdef __ANDROID__
    if (impl_->back_down_ms && SDL_GetTicks() - impl_->back_down_ms >= 1000) {
        impl_->back_down_ms = 0;
        impl_->close_requested = true;  // back to the launcher
    }
#endif
#if !defined(__ANDROID__) && !defined(SFR_IOS)
    impl_->update_window_title();
#endif
#endif
}

#if !defined(_WIN32) && !defined(__ANDROID__) && !defined(SFR_IOS)
// The window's title says how the game runs, as on Windows (window_title.cpp):
// every half second the frame rate and frame times, how often a body arrives,
// the graphics and the window's size. Set here, on the thread that pumps the
// window's events. SFR_TITLE_STATS=0 (the launcher's Performance switch)
// leaves the title alone.
void NativePresentation::Impl::update_window_title() {
    static const bool wanted = [] {
        const char* const text = std::getenv("SFR_TITLE_STATS");
        return !(text && *text == '0');
    }();
    if (!wanted || !window) return;
    using clock = std::chrono::steady_clock;
    const clock::time_point now = clock::now();
    if (!title_since.time_since_epoch().count()) {
        title_since = now;
        take_title_stats();
        return;
    }
    const double seconds = std::chrono::duration<double>(now - title_since).count();
    if (seconds < 0.5) return;
    title_since = now;
    const TitleStats stats = take_title_stats();
    static const char body = title_body_source(std::getenv("SFR_CAMERA"));
    static const std::string graphics =
        std::string(selected_graphics_backend() == GraphicsBackend::vulkan ? "Vulkan" : "D3D12") + ' ' +
        std::to_string(render_scale::parse_percent(std::getenv("SFR_RENDER_SCALE"))) + '%';
    int width = 0, height = 0;
#if SDL_VERSION_ATLEAST(2, 26, 0)
    SDL_GetWindowSizeInPixels(window, &width, &height);
#else
    SDL_GetWindowSize(window, &width, &height);  // an older system SDL: its size in points
#endif
    const std::string title =
        "Sonic Free Riders" +
        title_stats_text(stats.frames / seconds, stats.worst_frame_ms, body,
                         (body == 'k' ? stats.kinect_frames : stats.pose_estimates) / seconds,
                         stats.pose_estimates ? stats.pose_ms / stats.pose_estimates : 0.0, graphics,
                         uint32_t(std::max(width, 0)), uint32_t(std::max(height, 0)));
    SDL_SetWindowTitle(window, title.c_str());
    static bool told = false;
    if (!told) {
        told = true;
        std::cerr << "NATIVE_WINDOW_TITLE stats=1\n";
    }
}
#endif

#ifndef _WIN32
// Touches in window coordinates become game-image coordinates through the
// last blit's viewport; the accelerometer, when there is one, steers.
void NativePresentation::Impl::read_touch_controls() {
    const auto [view_x, view_y, view_width, view_height, out_width, out_height] = touch_view;
    std::vector<TouchPoint> touches;
    if (view_width > 0.0f && view_height > 0.0f) {
        touch_controls.set_aspect(touch_image_aspect(view_width, view_height));
        touch_controls.set_options(touch_options_chosen());  // the player's hidden and unnamed controls
        touch_controls.set_layout(touch_layout_chosen());    // and where they put each (Issue #443)
        for (int device = 0; device < SDL_GetNumTouchDevices(); ++device) {
            const SDL_TouchID id = SDL_GetTouchDevice(device);
            for (int index = 0; index < SDL_GetNumTouchFingers(id); ++index) {
                const SDL_Finger* finger = SDL_GetTouchFinger(id, index);
                if (!finger) continue;
                touches.push_back({int64_t(finger->id),
                                   (finger->x * out_width - view_x) / view_width,
                                   (finger->y * out_height - view_y) / view_height});
            }
        }
        // A tap already over counts as a touch of about 100 ms where it landed.
        for (BriefTouch& brief : brief_touches) {
            const bool held = std::any_of(touches.begin(), touches.end(),
                                          [&](const TouchPoint& touch) { return touch.id == brief.id; });
            if (held) { brief.reads = 0; continue; }
            touches.push_back({brief.id, (brief.x * out_width - view_x) / view_width,
                               (brief.y * out_height - view_y) / view_height});
            --brief.reads;
        }
    }
    std::erase_if(brief_touches, [](const BriefTouch& brief) { return brief.reads <= 0; });
    float tilt = 0.0f;
    float pitch = 0.0f;
    bool pitch_valid = false;
    if (!tilt_sensor_checked) {
        tilt_sensor_checked = true;
        const char* text = std::getenv("SFR_TILT");
        tilt_steer = !text || *text != '0';
        const char* lean = std::getenv("SFR_TILT_LEAN");
        tilt_lean_on = lean && *lean == '1';
        if ((tilt_steer || tilt_lean_on) && SDL_InitSubSystem(SDL_INIT_SENSOR) == 0) {
            for (int i = 0; i < SDL_NumSensors() && !tilt_sensor; ++i)
                if (SDL_SensorGetDeviceType(i) == SDL_SENSOR_ACCEL) tilt_sensor = SDL_SensorOpen(i);
        }
        std::fprintf(stderr, "TILT sensor=%s steer=%d lean=%d\n", tilt_sensor ? "accelerometer" : "none",
                     int(tilt_steer), int(tilt_lean_on));
    }
    if (tilt_sensor) {
        SDL_SensorUpdate();
        float acceleration[3]{};
        if (SDL_SensorGetData(tilt_sensor, acceleration, 3) == 0) {
            // The sensor reads in the device's portrait axes. Held in landscape
            // (its right edge up) and turned clockwise like a wheel, the reading
            // moves towards +y; flipped landscape mirrors that. Full lock at
            // 25 degrees, nothing below 5. The pitch is tilt_pitch_degrees'.
            const float magnitude = std::sqrt(acceleration[0] * acceleration[0] + acceleration[1] * acceleration[1] +
                                              acceleration[2] * acceleration[2]);
            const SDL_DisplayOrientation orientation = SDL_GetDisplayOrientation(0);
            const float side = orientation == SDL_ORIENTATION_LANDSCAPE_FLIPPED ? -1.0f : 1.0f;
            if (magnitude > 1.0f && (orientation == SDL_ORIENTATION_LANDSCAPE || orientation == SDL_ORIENTATION_LANDSCAPE_FLIPPED)) {
                if (tilt_steer) {
                    const float angle = std::asin(std::clamp(side * acceleration[1] / magnitude, -1.0f, 1.0f)) * 57.29578f;
                    const float beyond = std::max(std::abs(angle) - 5.0f, 0.0f) / 20.0f;
                    tilt = std::copysign(std::min(beyond, 1.0f), angle);
                }
                pitch = tilt_pitch_degrees(acceleration[0], acceleration[1], acceleration[2], side);
                pitch_valid = true;
            }
        }
    }
    bool kick = false;
    if (tilt_lean_on) {
        const uint32_t now = SDL_GetTicks();
        const float seconds = tilt_lean_ms ? float(now - tilt_lean_ms) / 1000.0f : 0.0f;
        tilt_lean_ms = now;
        const bool was_calibrated = tilt_lean.calibrated();
        // A held on the screen at the last read: crouching for a jump (TiltLean).
        const bool jumping = (touch_controls.state().buttons & gamepad_button::a) != 0;
        const float lean = tilt_lean.update(pitch, pitch_valid, touch_scene() == TouchScene::race, jumping, seconds);
        kick = tilt_kick.update(lean, seconds);
        if (tilt_lean.calibrated() && !was_calibrated)
            std::fprintf(stderr, "TILT lean neutral=%.1f deg\n", tilt_lean.neutral());
    }
    {
        // The achievement notification and page take taps too (screen_overlay.h).
        std::vector<ScreenTouch> shared;
        shared.reserve(touches.size());
        for (const TouchPoint& touch : touches) shared.push_back({touch.id, touch.x, touch.y});
        screen_touches(shared);
    }
    if (!touches.empty()) note_touch();
    touch_controls.update(touches, tilt, touch_scene(), kick);
    publish_touch_controls(touch_controls.state(), touch_controls.overlay());
    // The pointer finger moves the Kinect hand cursor (Issue #217).
    static bool pointing = false;
    if (const auto pointer = touch_controls.pointer()) {
        publish_pointer((*pointer)[0], (*pointer)[1], !pointing, true);
        if (!pointing) std::fprintf(stderr, "TOUCH_POINTER down x=%.3f y=%.3f\n", (*pointer)[0], (*pointer)[1]);
        pointing = true;
    } else {
        if (pointing) release_pointer();
        pointing = false;
    }
    // SFR_TOUCH_TRACE=1: each change of the pad the touches make.
    static const bool trace = [] { const char* text = std::getenv("SFR_TOUCH_TRACE"); return text && *text == '1'; }();
    if (trace) {
        static GamepadState last;
        const GamepadState now = touch_controls.state();
        if (!(now == last))
            std::fprintf(stderr, "TOUCH_PAD buttons=0x%04x lt=%u rt=%u left=%d,%d right=%d,%d\n", now.buttons,
                         unsigned(now.left_trigger), unsigned(now.right_trigger), now.thumb_lx, now.thumb_ly,
                         now.thumb_rx, now.thumb_ry);
        last = now;
    }
}
#endif

bool NativePresentation::close_requested() const noexcept { return impl_->close_requested; }
void* NativePresentation::window_handle() const noexcept { return impl_->window; }
}
