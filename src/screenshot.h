#pragma once
// Screenshots a player takes (knuckleslee's async screenshots, PR #467): a
// key, or a pad's Share / Capture button where the platform reads it, saves
// the game's own picture at its render size, without the touch controls, the
// frame-rate readout or the launcher-drawn notices (those are drawn over it
// when it is shown, after it is copied). The copy is recorded into the
// frame's own command list and read back frames later on another thread,
// which also encodes and writes it: taking one does not wait for the GPU
// (NativePresentation::request_capture).
//
// Settings (the launcher's, "Screenshots"; read by guest_graphics_hooks.cpp):
//   SFR_SCREENSHOT_KEY     a key name (input_bindings.h: "F12", "P"), "none"
//                          for none; F12 when unset
//   SFR_SCREENSHOT_PAD     1: the pad's Share / Capture button too (SDL's
//                          misc button: Linux, macOS)
//   SFR_SCREENSHOT_DIR     the folder; unset: default_directory()
//   SFR_SCREENSHOT_FORMAT  png (unset) or jpeg
// The test path SFR_SCREENSHOT (every Nth frame as a BMP) is separate.
#include <cstdint>
#include <ctime>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sfr::screenshot {

enum class Format { png, jpeg };
const char* extension(Format format);
Format format_from_name(std::string_view name);  // "jpeg"/"jpg" -> jpeg, else png

// The user's Pictures folder, then "Free Riders Recompiled": Windows' own
// Pictures folder, $XDG_PICTURES_DIR (or ~/Pictures) on Linux, ~/Pictures on
// macOS. Empty where there is none (Android).
std::string default_directory();

// "2026-12-24_15-30-12_FreeRiders.png"; a second one in the same second gets
// "_2" before the extension, and so on.
std::string file_name(const std::tm& local, Format format, unsigned collision = 0);

// What the window shows of the framebuffer, as write_framebuffer does: the
// presented area (area_width x area_height of the render size; a loading
// screen presents part of it) stretched over the whole render size, and a
// part shown with a shape of its own (shape > 0, width / height) centred at
// that shape with black at the sides. BGRA rows from the top, in and out.
std::vector<uint8_t> shown_picture(const std::vector<uint8_t>& bgra, uint32_t width, uint32_t height,
                                   uint32_t area_width, uint32_t area_height, float shape);

// The file's bytes.
std::vector<uint8_t> encode(Format format, const std::vector<uint8_t>& bgra, uint32_t width, uint32_t height);

// Encodes the picture and writes it into `directory` (made if missing) under
// file_name for the local time now, taking the next free name. The file's
// UTF-8 path, or empty with `error` told why.
std::string save(Format format, const std::string& directory, const std::vector<uint8_t>& bgra, uint32_t width,
                 uint32_t height, std::string* error = nullptr);

// Whether a key or button went down since the last call (one shot a press).
struct Trigger {
    bool was_down = false;
    bool pressed(bool down) {
        const bool fresh = down && !was_down;
        was_down = down;
        return fresh;
    }
};

// The line drawn for a moment after a shot is saved (or failed), for the
// presentation's notice: empty when none is due. Thread safe.
void say(std::string line, double seconds = 2.0);
std::string current_line();

}
