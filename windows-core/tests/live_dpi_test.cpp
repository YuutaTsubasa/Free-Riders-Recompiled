// SPDX-License-Identifier: GPL-3.0-or-later
// B2 DPI: size math (pure) plus a smoke check of the awareness glue.
#include "live/dpi.h"
#include "live/aspect.h"
#include <cstdio>
#include <stdexcept>
#define CHECK(x) do {if(!(x))throw std::runtime_error(#x);} while(0)
using namespace core::live;
using namespace core::live::dpi;

static_assert(scale_percent(96) == 100 && scale_percent(120) == 125 && scale_percent(144) == 150 && scale_percent(192) == 200);
static_assert(scale_percent(0) == 100);
static_assert(scale_by_dpi(1920, 96, 120) == 2400 && scale_by_dpi(540, 96, 144) == 810 && scale_by_dpi(7, 96, 120) == 9);
static_assert(scale_by_dpi(100, 120, 96) == 80 && scale_by_dpi(-100, 96, 120) == -125 && scale_by_dpi(5, 0, 0) == 5);
// The reported bug: a 7680x1440 display at 125 % reads 6144x1152 to an unaware process.
static_assert(virtualized(7680, 120) == 6144 && virtualized(1440, 120) == 1152);
// Physical sizes drive the logical width: 7680x1440 -> 3840 (5.333:1), the virtualised 6144x1152 gives the same shape
// but a smaller render size; the render size must come from the physical numbers.
static_assert(wide_width(7680, 1440) == wide_width(6144, 1152));
static_assert(outer_size({7680, 1440}, {16, 39}).width == 7696 && client_size({7696, 1479}, {16, 39}).height == 1440);
// DPI change: fits -> keep the physical client; does not fit -> the suggested size.
static_assert(dpi_changed_size({2000, 900}, {1280, 720}, {16, 39}, {3840, 2100}).width == 1296);
static_assert(dpi_changed_size({2000, 900}, {7680, 1440}, {16, 39}, {3840, 2100}).width == 2000);

int main() try {
#ifdef _WIN32
    const auto level = enable_process_awareness();
    CHECK(level == enable_process_awareness());  // idempotent
    CHECK(level != Level::unaware);              // Windows 8.1+ everywhere we run
    CHECK(window_dpi(nullptr) >= 96);
    // A DPI-aware process sees the physical primary monitor size.
    MONITORINFO monitor{sizeof(monitor)};
    CHECK(GetMonitorInfoW(MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY), &monitor));
    const auto w = monitor.rcMonitor.right - monitor.rcMonitor.left, h = monitor.rcMonitor.bottom - monitor.rcMonitor.top;
    CHECK(w > 0 && h > 0);
    RECT rect{0, 0, 1280, 720};
    adjust_rect(rect, WS_OVERLAPPEDWINDOW, window_dpi(nullptr));
    CHECK(rect.right - rect.left > 1280 && rect.bottom - rect.top > 720);
    std::printf("level=%s dpi=%u primary=%dx%d\n", level_name(level), window_dpi(nullptr), int(w), int(h));
#endif
    std::puts("live_dpi ok");
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "live_dpi FAILED: %s\n", e.what());
    return 1;
}
