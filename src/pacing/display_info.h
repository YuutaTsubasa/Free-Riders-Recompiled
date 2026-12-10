// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// From knuckleslee's windows-core/src/live/display_info.h (PR #467): only the
// refresh range the pacer uses. His Windows queries (query_display,
// query_vblank, parse_edid_range) come with the step that runs the pacer.
#include <cstdint>

namespace sfr::pacing {
struct RefreshRange {double min_hz=0,max_hz=0;};
}
