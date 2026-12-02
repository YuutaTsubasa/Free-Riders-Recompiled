// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <optional>
#include <span>

namespace core::live {
struct RefreshRange {double min_hz=0,max_hz=0;};
// What the panel's EDID says it can do; it does not say that VRR is switched on.
std::optional<RefreshRange> parse_edid_range(std::span<const uint8_t> edid);
struct DisplayInfo {
    uint32_t refresh_numerator=0,refresh_denominator=0; // 0: Windows did not say
    std::optional<RefreshRange> vrr;
    double refresh_hz() const {return refresh_denominator?double(refresh_numerator)/double(refresh_denominator):0;}
};
// The monitor holding hwnd (an HWND). For start-up and display changes, not for every frame.
DisplayInfo query_display(void* hwnd) noexcept;
// Seconds on the QPC clock. Cheap enough for about once a second on the render thread.
struct VblankTime {double period_seconds=0,last_seconds=0;};
std::optional<VblankTime> query_vblank() noexcept;
}
