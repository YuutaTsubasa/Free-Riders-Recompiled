#pragma once

#include <cstdint>
#include <cmath>

// Aspect-ratio settings (widescreen beyond 16:9), read once from the
// environment the launcher hands over:
//   SFR_ASPECT_MODE = auto | original (default, also when absent)
//     auto: the logical back buffer takes the shape of the window (or of the
//       display in full screen): the race's 3D is widened (hor+), the HUD is
//       laid out per SFR_UI_ALIGN, the menus' backdrop fills the width and the
//       rest of the 16:9 screens stays in a centered 16:9 area. A window that
//       is 16:9 or narrower keeps the title's own 16:9 back buffer.
//     original: the title's own 16:9 back buffer and presentation, untouched
//       (every override below is ignored).
//   SFR_ASPECT_RATIO = <num>:<den>  (auto mode only, optional; "21:9", "32:9", "16:3")
//     the logical width comes from this ratio at the title's height,
//     even(round(720 * num / den)), whatever the window's or display's shape;
//     a window of another shape is letterboxed (black bars, proportions kept).
//     Absent or invalid: the shape of the window/display is used (auto).
//   SFR_UI_ALIGN = edge (default) | center
//     edge: the race HUD's side groups go to the left/right edges of the frame.
//     center: the whole HUD stays in the centered 16:9 area.
// Explicit overrides (auto mode only):
//   SFR_ASPECT_WIDTH=<n>  forces the logical width (1280..8192).
//   SFR_HUD_ANCHOR=0|1    HUD edge anchoring (otherwise from SFR_UI_ALIGN).
//   SFR_MENU_BG=0|1       menus' backdrop over the whole frame (default 1).
//   SFR_UI_CENTER=0|1     race HUD in the centered 16:9 area (default 1).
namespace sfr::aspect {

// The title's own layout: 2D is laid out for 1280 x 720 (16:9).
inline constexpr uint32_t title_layout_width = 1280;
inline constexpr uint32_t title_layout_height = 720;

[[nodiscard]] bool original_mode();
[[nodiscard]] bool hud_anchor();
[[nodiscard]] bool ui_center();
[[nodiscard]] bool menu_backdrop();

// The logical back-buffer width to create for a title asking for
// guest_width x guest_height (create_device and the title's own copy of the
// presentation parameters must agree). Decided once, on the first call, and
// logged; later calls with the same request answer the same.
[[nodiscard]] uint32_t logical_width(uint32_t guest_width, uint32_t guest_height);

// The calibration screens set an 880-wide view the console's scaler
// stretches to the 16:9 display.
inline constexpr uint32_t title_calibration_width = 880;
// A race resets the back buffer to the 880-wide layout the console's scaler
// stretches to 16:9 (two 440-wide halves in a split race). On a frame wider
// than 16:9 that layout is widened by the same ratio, so the stretched
// picture fills the frame: even(880 * frame width / 1280). A half of it is
// never 880 or 1280 wide (two pixels more then, at 32:9): the title copies
// its views around, and a copied half of exactly 880 or 1280 could not be
// told from the title's own whole 880 view or a 16:9 one.
[[nodiscard]] constexpr uint32_t race_layout_width(uint32_t frame_width) noexcept {
    const uint32_t width = (title_calibration_width * frame_width / title_layout_width + 1) & ~1u;
    return width / 2 == title_calibration_width || width / 2 == title_layout_width ? width + 2 : width;
}
// SFR_TWO_PLAYER_WIDE=0 keeps the two-player race at 16:9 on a wider frame.
[[nodiscard]] bool two_player_wide();
// A view the title lays out as a 16:9 screen (menus, loading, calibration),
// as opposed to one that fills a wider back buffer (a race).
[[nodiscard]] constexpr bool title_16x9_view(uint32_t view_width) noexcept {
    return view_width == title_layout_width || view_width == title_calibration_width;
}

// The aspect a scene camera of the title wants on a frame wider than 16:9
// that is drawn across the whole frame: the frame's shape (hor+). The
// exception is a frame shown as 16:9: a two-player split or Tag Race layout
// that is not widened (split_layout 880 or less, as present() shows it).
// Used where the title gives a camera a 16:9 aspect of its own (Issue #461).
[[nodiscard]] constexpr float camera_aspect(uint32_t frame_width, uint32_t frame_height,
                                            uint32_t split_layout) noexcept {
    const bool shown_16x9 = split_layout != 0 && split_layout <= title_calibration_width;
    return shown_16x9 || frame_height == 0 ? 16.0f / 9.0f : float(frame_width) / float(frame_height);
}

// The width of the centered 16:9 area of a frame logical_height tall.
[[nodiscard]] constexpr uint32_t center_width(uint32_t logical_height) noexcept {
    return (logical_height * 16 + 4) / 9;
}
// Parses "<num>:<den>" (both 1..9999, as plain digits). False when invalid.
[[nodiscard]] inline bool parse_ratio(const char* text, uint32_t& num, uint32_t& den) noexcept {
    if (!text) return false;
    uint32_t parts[2] = {0, 0};
    int index = 0;
    int digits = 0;
    for (const char* c = text; *c; ++c) {
        if (*c >= '0' && *c <= '9') {
            parts[index] = parts[index] * 10 + uint32_t(*c - '0');
            if (++digits > 4) return false;
        } else if (*c == ':' && index == 0 && digits > 0) {
            index = 1;
            digits = 0;
        } else {
            return false;
        }
    }
    if (index != 1 || digits == 0 || parts[0] == 0 || parts[1] == 0) return false;
    num = parts[0];
    den = parts[1];
    return true;
}

// The logical width of a num:den frame guest_height tall: even, never narrower
// than guest_width (a 16:9 or narrower ratio keeps the title's own width) and
// never wider than `most`.
[[nodiscard]] inline uint32_t width_for_ratio(uint32_t guest_width, uint32_t guest_height,
                                              uint32_t num, uint32_t den, uint32_t most) noexcept {
    const double exact = double(guest_height) * double(num) / double(den);
    uint32_t width = uint32_t(std::llround(exact / 2.0)) * 2u;
    if (width > most) width = most & ~1u;
    if (width < guest_width) width = guest_width;
    if (width <= center_width(guest_height) + 8) width = guest_width;
    return width;
}

// Whether a frame is wider than 16:9 (by more than rounding).
[[nodiscard]] constexpr bool wider_than_16x9(uint32_t width, uint32_t height) noexcept {
    return width > center_width(height) + 8;
}

// Whether the logical width follows a shape (the window's or the display's,
// auto mode without SFR_ASPECT_RATIO or SFR_ASPECT_WIDTH): only then does a
// window of another shape show part of the frame (visible_width). A ratio
// the player chose is kept, letterboxed. Known once logical_width is asked.
[[nodiscard]] bool follows_shape();

// The part of a frame_width x frame_height frame a window out_width x
// out_height shows (live window shape, as in the new Windows core of PR
// #467): as wide as the window's shape at the frame's height, never narrower
// than the frame's centered 16:9 area and never wider than the frame. The
// race is drawn hor+ (camera_aspect) and the 16:9 screens sit in the middle,
// so the middle of a wide frame is what a narrower frame would show: a
// window made narrower while the game runs shows the middle at the frame's
// own pixel size, instead of the whole frame shrunk into it with black above
// and below. A frame that is 16:9 or narrower is always shown whole, as is
// one the window is within rounding of.
[[nodiscard]] constexpr uint32_t visible_width(uint32_t out_width, uint32_t out_height, uint32_t frame_width,
                                               uint32_t frame_height) noexcept {
    if (!out_width || !out_height || !frame_height || !wider_than_16x9(frame_width, frame_height)) return frame_width;
    const uint32_t least = center_width(frame_height);
    const uint64_t shape = (uint64_t(frame_height) * out_width + out_height) / (2ull * out_height) * 2ull;
    if (shape + 8 >= frame_width) return frame_width;
    return shape <= least ? least : uint32_t(shape);
}

// How far (in clip space, x) a race HUD piece anchored to an edge moves out
// from the centered 16:9 area, which is layout_share of the frame's width:
// to the edge of the part the window shows, visible of frame_width
// (visible_width). The whole frame shown, that is the frame's edge
// (1 - layout_share), as before.
[[nodiscard]] constexpr float edge_shift(float layout_share, uint32_t visible, uint32_t frame_width) noexcept {
    const float shown = frame_width && visible && visible < frame_width ? float(visible) / float(frame_width) : 1.0f;
    return shown > layout_share ? shown - layout_share : 0.0f;
}

}
