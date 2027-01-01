// SPDX-License-Identifier: GPL-3.0-or-later
// B2 DPI: the process must be per-monitor-v2 DPI aware before any window / DXGI / monitor query, otherwise Windows
// virtualises every size (a 7680x1440 display at 125 % reads as 6144x1152) and the game derives W and the render size
// from the wrong numbers. All sizes in the live backend are physical pixels. The math below is pure (unit tested);
// the Windows glue resolves newer APIs dynamically so older Windows keeps working.
#pragma once
#include <cstdint>
#include <cstdio>
#ifdef _WIN32
#include <Windows.h>
#endif

namespace core::live::dpi {
inline constexpr uint32_t base_dpi = 96;

// Rounded value * to / from (e.g. a 96-dpi size at 120 dpi). Zero dpi counts as 96.
constexpr int32_t scale_by_dpi(int32_t value, uint32_t from, uint32_t to) {
    if (!from) from = base_dpi;
    if (!to) to = base_dpi;
    const int64_t n = int64_t(value) * to, d = from;
    return int32_t(n >= 0 ? (n + d / 2) / d : -((-n + d / 2) / d));
}
constexpr uint32_t scale_percent(uint32_t dpi) { return uint32_t((uint64_t(dpi ? dpi : base_dpi) * 100 + base_dpi / 2) / base_dpi); }
// What a DPI-unaware process would be told for a physical size (diagnostics: 7680 at 120 dpi -> 6144).
constexpr uint32_t virtualized(uint32_t physical, uint32_t dpi) { return uint32_t(scale_by_dpi(int32_t(physical), dpi ? dpi : base_dpi, base_dpi)); }

struct Extent { int32_t width, height; };
// Outer window size for a wanted physical client size, given the non-client frame measured at that DPI.
constexpr Extent outer_size(Extent client, Extent frame) { return {client.width + frame.width, client.height + frame.height}; }
constexpr Extent client_size(Extent outer, Extent frame) { return {outer.width - frame.width, outer.height - frame.height}; }
// WM_DPICHANGED while windowed: keep the physical client size on the new monitor when it still fits that monitor's
// work area; otherwise take the rectangle Windows suggested.
constexpr Extent dpi_changed_size(Extent suggested, Extent current_client, Extent frame, Extent monitor_work) {
    const Extent want = outer_size(current_client, frame);
    return (want.width <= monitor_work.width && want.height <= monitor_work.height) ? want : suggested;
}

#ifdef _WIN32
enum class Level { unaware, system, per_monitor, per_monitor_v2 };
inline const char* level_name(Level l) {
    switch (l) { case Level::system: return "system"; case Level::per_monitor: return "per_monitor"; case Level::per_monitor_v2: return "per_monitor_v2"; default: return "unaware"; }
}
// Idempotent; call before any window / monitor / DXGI use. Returns the level in effect afterwards.
inline Level enable_process_awareness() {
    static const Level result = [] {
        const HMODULE user = GetModuleHandleW(L"user32.dll");
        using SetCtx = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT);
        using GetThreadCtx = DPI_AWARENESS_CONTEXT(WINAPI*)();
        using Equal = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT, DPI_AWARENESS_CONTEXT);
        const auto set_ctx = user ? reinterpret_cast<SetCtx>(GetProcAddress(user, "SetProcessDpiAwarenessContext")) : nullptr;
        const auto get_ctx = user ? reinterpret_cast<GetThreadCtx>(GetProcAddress(user, "GetThreadDpiAwarenessContext")) : nullptr;
        const auto equal = user ? reinterpret_cast<Equal>(GetProcAddress(user, "AreDpiAwarenessContextsEqual")) : nullptr;
        if (set_ctx) {
            // Fails with access denied when a manifest or an earlier call already fixed the mode; query below.
            if (!set_ctx(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) set_ctx(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE);
            if (get_ctx && equal) {
                const auto now = get_ctx();
                if (equal(now, DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) return Level::per_monitor_v2;
                if (equal(now, DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE)) return Level::per_monitor;
                if (equal(now, DPI_AWARENESS_CONTEXT_SYSTEM_AWARE)) return Level::system;
                return Level::unaware;
            }
            return Level::per_monitor_v2;
        }
        // Windows 8.1 / early Windows 10: shcore per-monitor, then the legacy system-aware call.
        if (const HMODULE shcore = LoadLibraryW(L"shcore.dll")) {
            using SetAw = HRESULT(WINAPI*)(int);
            if (const auto fn = reinterpret_cast<SetAw>(GetProcAddress(shcore, "SetProcessDpiAwareness")))
                if (fn(2) == S_OK) return Level::per_monitor;
        }
        if (user) {
            using SetLegacy = BOOL(WINAPI*)();
            if (const auto fn = reinterpret_cast<SetLegacy>(GetProcAddress(user, "SetProcessDPIAware"))) if (fn()) return Level::system;
        }
        return Level::unaware;
    }();
    return result;
}
// DPI of a window's monitor, or the system DPI when window is null.
inline uint32_t window_dpi(HWND window) {
    using ForWindow = UINT(WINAPI*)(HWND);
    using ForSystem = UINT(WINAPI*)();
    if (const HMODULE user = GetModuleHandleW(L"user32.dll")) {
        if (window) if (const auto fn = reinterpret_cast<ForWindow>(GetProcAddress(user, "GetDpiForWindow"))) if (const UINT d = fn(window)) return d;
        if (const auto fn = reinterpret_cast<ForSystem>(GetProcAddress(user, "GetDpiForSystem"))) if (const UINT d = fn()) return d;
    }
    HDC dc = GetDC(nullptr);
    const int d = dc ? GetDeviceCaps(dc, LOGPIXELSX) : 0;
    if (dc) ReleaseDC(nullptr, dc);
    return d > 0 ? uint32_t(d) : base_dpi;
}
// AdjustWindowRect at a given DPI (falls back to the DPI-independent call on older Windows).
inline void adjust_rect(RECT& rect, DWORD style, uint32_t dpi) {
    using Adjust = BOOL(WINAPI*)(LPRECT, DWORD, BOOL, DWORD, UINT);
    if (const HMODULE user = GetModuleHandleW(L"user32.dll"))
        if (const auto fn = reinterpret_cast<Adjust>(GetProcAddress(user, "AdjustWindowRectExForDpi")))
            if (fn(&rect, style, FALSE, 0, dpi)) return;
    AdjustWindowRect(&rect, style, FALSE);
}
inline void log_awareness(HWND window, uint32_t client_w, uint32_t client_h) {
    const uint32_t dpi = window_dpi(window);
    std::fprintf(stderr, "LIVE dpi awareness=%s dpi=%u scale=%u%% client=%ux%u physical\n",
        level_name(enable_process_awareness()), dpi, scale_percent(dpi), client_w, client_h);
}
#endif
}  // namespace core::live::dpi
