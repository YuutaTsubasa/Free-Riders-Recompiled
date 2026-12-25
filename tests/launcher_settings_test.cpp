#include "launcher_settings.h"
#include "render_scale.h"
#include "test_options.h"
#define SFR_VIDEO_DRIVER_RULE_ONLY
#include "video_driver.h"

#include <cstring>
#include <map>
#include <set>
#include <string_view>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

std::string value_of(const sfr::LauncherSettings& settings, const std::string& name,
                     const std::filesystem::path& directory = {}) {
    for (const auto& [key, value] : sfr::game_environment(settings, directory))
        if (key == name) return value;
    throw std::runtime_error("variable missing from the game environment");
}

bool exports(const sfr::LauncherSettings& settings, const std::string& name) {
    for (const auto& entry : sfr::game_environment(settings, {}))
        if (entry.first == name) return true;
    return false;
}

void settings_round_trip() {
    sfr::LauncherSettings settings;
    settings.window_width = 1920;
    settings.window_height = 1080;
    settings.fullscreen = true;
    settings.vsync = true;
    settings.sharp_scaling = true;
    settings.smooth_motion = true;
    settings.anisotropy = 8;
    settings.shadow_scale = 4;
    settings.motion_blur = false;
    settings.audio = false;
    settings.volume = 35;
    settings.skip_movies = true;
    settings.vertex_cache = false;
    settings.gpu_pipeline = false;
    settings.race_render_every = 2;
    settings.ui_sounds = false;
    settings.application_menu = false;
    settings.check_updates = false;
    settings.update_checked_at = 1790000000;
    settings.update_version = "0.10.70";
    settings.update_url = "https://github.com/YuutaTsubasa/Free-Riders-Recompiled/releases/download/v0.10.70/FreeRidersRecompiled-0.10.70-windows-x64.zip";
    settings.vulkan = true;
    settings.camera = "motion";
    settings.camera_device = "e2eSoft iVCam #2";
    settings.camera_mirror = true;
    settings.voice = true;
    settings.player1_device = "keyboard";
    settings.player2_device = "gamepad";
    settings.player1_gamepad = "Controller #1";
    settings.player2_gamepad = "Controller #2";
    settings.player1_keys = "a=G,b=H";
    settings.player2_keys = "a=J,b=K";
    settings.player1_pad = "a=b,b=a";
    settings.player2_pad = "a=x,x=a";
    settings.image_directory = std::filesystem::path(u8"C:/遊戲/image");
    settings.asset_directory = "D:/assets";
    settings.fps_inset = 7;
    settings.touch_labels = false;
    const auto read = sfr::parse_launcher_settings(sfr::format_launcher_settings(settings));
    require(read.window_width == 1920 && read.window_height == 1080, "window size survives a round trip");
    require(read.fullscreen && read.vsync && !read.audio && read.volume == 35, "display and sound survive a round trip");
    require(read.sharp_scaling && !sfr::LauncherSettings{}.sharp_scaling,
            "sharp scaling survives a round trip and is off by default");
    require(read.smooth_motion && !sfr::LauncherSettings{}.smooth_motion && value_of(read, "SFR_INTERP_PRESENT") == "1" &&
                value_of(sfr::LauncherSettings{}, "SFR_INTERP_PRESENT") == "0" && value_of(read, "SFR_INTERP_KEEP").empty(),
            "smooth motion survives a round trip, is off by default, and clears the experiments' switches");
    {
        const sfr::LauncherSettings defaults;
        require(read.anisotropy == 8 && read.shadow_scale == 4 && !read.motion_blur && value_of(read, "SFR_ANISOTROPY") == "8" &&
                    value_of(read, "SFR_SHADOW_SCALE") == "4" && value_of(read, "SFR_MOTION_BLUR") == "0",
                "the quality options survive a round trip and reach the game");
        require(defaults.anisotropy == 0 && defaults.shadow_scale == 0 && defaults.motion_blur &&
                    value_of(defaults, "SFR_ANISOTROPY") == "0" && value_of(defaults, "SFR_SHADOW_SCALE") == "0" &&
                    value_of(defaults, "SFR_MOTION_BLUR") == "1",
                "the quality options default to the game's own look");
        const auto odd = sfr::parse_launcher_settings("anisotropy=3\nshadow_scale=3\n");
        require(odd.anisotropy == 0 && odd.shadow_scale == 0, "an anisotropy or shadow scale that is not offered reads as the default");
    }
    require(!read.application_menu && sfr::LauncherSettings{}.application_menu &&
                sfr::parse_launcher_settings("").application_menu,
            "the application menu entry is on by default and its switch survives a round trip");
    require(!read.check_updates && sfr::LauncherSettings{}.check_updates && sfr::parse_launcher_settings("").check_updates,
            "checking for updates is on by default and its switch survives a round trip");
    require(read.update_checked_at == 1790000000 && read.update_version == "0.10.70" && read.update_url == settings.update_url,
            "the last update check's answer survives a round trip");
    require(sfr::parse_launcher_settings("update_checked_at=-5\nupdate_checked_at=12x\n").update_checked_at == 0,
            "an unreadable update check time is ignored");
    require(read.skip_movies && !read.vertex_cache && !read.gpu_pipeline && read.race_render_every == 2 && !read.ui_sounds && read.vulkan,
            "advanced settings survive a round trip");
    require(read.camera == "motion" && read.camera_device == "e2eSoft iVCam #2" && read.camera_mirror,
            "the camera choice, name, and mirror setting survive a round trip");
    require(read.fps_inset == 7 && !read.touch_labels && value_of(read, "SFR_FPS_OVERLAY_INSET") == "7",
            "the FPS counter's inset and the touch buttons' names survive a round trip");
    require(read.player1_device == settings.player1_device && read.player2_device == settings.player2_device &&
            read.player1_gamepad == settings.player1_gamepad && read.player2_gamepad == settings.player2_gamepad &&
            read.player1_keys == settings.player1_keys && read.player2_keys == settings.player2_keys &&
            read.player1_pad == settings.player1_pad && read.player2_pad == settings.player2_pad,
            "both players' controls survive a round trip alongside camera and pipeline settings");
    require(value_of(read, "SFR_CAMERA") == "motion" && value_of(read, "SFR_CAMERA_DEVICE") == settings.camera_device &&
            value_of(read, "SFR_CAMERA_MIRROR") == "1" && value_of(read, "SFR_VOICE") == "1" && read.voice &&
            value_of(read, "SFR_GPU_PIPELINE") == "0" &&
            value_of(read, "SFR_PLAYER1_INPUT") == settings.player1_device &&
            value_of(read, "SFR_PLAYER2_PAD") == settings.player2_pad,
            "camera, pipeline, and custom controls reach the game together");
    require(read.image_directory == settings.image_directory && read.asset_directory == settings.asset_directory,
            "non-ASCII directories survive a round trip");
}

void game_language_settings() {
    for (const char* code : {"auto", "en", "ja", "de", "fr", "es", "it"}) {
        const auto loaded = sfr::parse_launcher_settings(std::string("language=zh-TW\ngame_language=") + code + "\n");
        const auto saved = sfr::parse_launcher_settings(sfr::format_launcher_settings(loaded));
        require(saved.game_language == code && saved.language == "zh-TW" &&
                value_of(saved, "SFR_GAME_LANGUAGE") == code,
                "game language persists and reaches the runtime independently of launcher language");
    }
    for (const char* text : {"", "language=en\n", "game_language=invalid\n", "game_language=ES\n"})
        require(value_of(sfr::parse_launcher_settings(text), "SFR_GAME_LANGUAGE") == "auto",
                "legacy or invalid game language explicitly resets an inherited override");
}

void voice_language_settings() {
    for (const char* code : {"auto", "en", "ja"}) {
        const auto loaded = sfr::parse_launcher_settings(std::string("game_language=ja\nvoice_language=") + code + "\n");
        const auto saved = sfr::parse_launcher_settings(sfr::format_launcher_settings(loaded));
        require(saved.voice_language == code && saved.game_language == "ja" &&
                value_of(saved, "SFR_VOICE_LANGUAGE") == code,
                "voice language persists and reaches the runtime apart from the game language");
    }
    for (const char* text : {"", "voice_language=de\n", "voice_language=EN\n"})
        require(value_of(sfr::parse_launcher_settings(text), "SFR_VOICE_LANGUAGE") == "auto",
                "a missing or unknown voice language follows the game");
}

void graphics_backend_settings() {
    for (const char* text : {"", "vulkan=invalid\n", "window_width=1920\n"})
        require(value_of(sfr::parse_launcher_settings(text), "SFR_GRAPHICS") == "vulkan",
                "new, missing and invalid backend settings default to Vulkan");
    for (const char* text : {"vulkan=0\n", "vulkan=false\n", "vulkan=1\n", "vulkan=true\n"}) {
        const auto loaded = sfr::parse_launcher_settings(text);
        const auto saved = sfr::parse_launcher_settings(sfr::format_launcher_settings(loaded));
        const bool vulkan = std::string(text).find('0') == std::string::npos &&
                            std::string(text).find("false") == std::string::npos;
        require(saved.vulkan == vulkan &&
                value_of(saved, "SFR_GRAPHICS") == (vulkan ? "vulkan" : "d3d12"),
                "existing explicit backend choices survive load/save and reach the game");
    }
}

void kinect_tuning_settings() {
    // The v2 smoothing switch, lean sensitivity, crouch depth and the v2
    // depth switch are gone (the game smooths a real Kinect's skeletons once,
    // as the title asks): an old settings.ini with them still loads, the old
    // keys are ignored, not saved again, and nothing is exported for them.
    require(!exports(sfr::LauncherSettings{}, "SFR_KINECT_SMOOTH"), "the launcher never sets the backends' smoothing");
    for (const char* text : {"kinect_smooth=0\ncamera=kinect_v2\n", "kinect_smooth=1\ncamera=kinect_v2\n",
                             "kinect_v2_depth=1\nkinect_lean=60\nkinect_crouch_cm=20\ncamera=kinect_v2\nkinect_smooth=0\n"}) {
        const auto old = sfr::parse_launcher_settings(text);
        require(old.camera == "kinect_v2", "old Kinect keys leave the rest alone");
        const std::string saved = sfr::format_launcher_settings(old);
        for (const char* key : {"kinect_smooth", "kinect_v2_depth", "kinect_lean", "kinect_crouch_cm"})
            require(saved.find(key) == std::string::npos, "an old Kinect key is not saved again");
        for (const char* name : {"SFR_KINECT_SMOOTH", "SFR_KINECT_V2_DEPTH", "SFR_KINECT_LEAN_SCALE", "SFR_KINECT_CROUCH_DEPTH"})
            require(!exports(old, name), "no removed Kinect switch reaches the game");
    }
}

void runtime_render_scale() {
    namespace rs = sfr::render_scale;
    bool valid = false;
    require(rs::parse_percent(nullptr) == 100 && rs::parse_percent("") == 100, "no SFR_RENDER_SCALE is 100%");
    require(rs::parse_percent("167", &valid) == 167 && valid, "any whole percent is accepted");
    require(rs::parse_percent("10") == 25 && rs::parse_percent("900") == 800 && rs::parse_percent("99999999999") == 100,
            "percents are clamped to 25..800, absurd numbers ignored");
    require(rs::parse_percent("1.5", &valid) == 100 && !valid && rs::parse_percent("-50") == 100,
            "malformed values fall back to 100%");
    require(rs::fit_percent(800, 1280, 720) == 640 && rs::fit_percent(400, 4096, 720) == 200 &&
            rs::fit_percent(150, 1720, 720) == 150, "the percent is lowered only past 8192 pixels");
    require(rs::scaled_extent(1720, 201) == 3458 && rs::scaled_extent(720, 167) == 1202 &&
            rs::scaled_extent(19, 75) == 14 && rs::scaled_extent(2, 25) == 2,
            "even sides stay even, odd ones round to the nearest pixel");
}
void aspect_settings() {
    const sfr::LauncherSettings defaults;
#ifdef __ANDROID__
    require(defaults.aspect_ratio == "16:9", "a phone keeps the original picture");
#else
    require(defaults.aspect_ratio == "auto" && defaults.ui_align == "edge", "aspect defaults to auto with edge alignment");
    require(value_of(defaults, "SFR_ASPECT_MODE") == "auto" && value_of(defaults, "SFR_UI_ALIGN") == "edge",
            "the aspect variables are always set");
    require(sfr::format_launcher_settings(defaults).find("aspect_ratio=auto\n") != std::string::npos,
            "Auto is saved");
#endif
    require(value_of(defaults, "SFR_ASPECT_RATIO").empty(), "Auto passes no ratio, the window's shape decides");
    require(value_of(defaults, "SFR_WINDOW_WIDTH") == "1280", "Auto keeps the window width the player chose");
    const auto center = sfr::parse_launcher_settings("aspect_ratio=auto\nui_align=center\n");
    require(value_of(center, "SFR_UI_ALIGN") == "center", "center alignment reaches the game in auto mode");

    const auto original = sfr::parse_launcher_settings("aspect_ratio=16:9\nui_align=center\nwindow_width=3440\nwindow_height=1440\n");
    require(value_of(original, "SFR_ASPECT_MODE") == "original" && value_of(original, "SFR_ASPECT_RATIO").empty(),
            "16:9 selects the original picture without a fixed ratio override");
    require(value_of(original, "SFR_WINDOW_WIDTH") == "3440" && value_of(original, "SFR_WINDOW_HEIGHT") == "1440",
            "original mode preserves the selected output resolution");
    const auto saved = sfr::parse_launcher_settings(sfr::format_launcher_settings(original));
    require(saved.aspect_ratio == "16:9" && saved.ui_align == "center", "hidden alignment choice is preserved");
    require(value_of(saved, "SFR_UI_ALIGN") == "edge", "original mode ignores the stored alignment");
    require(sfr::parse_launcher_settings("aspect_mode=original\n").aspect_ratio == "16:9", "old original is 16:9");
    require(sfr::parse_launcher_settings("aspect_mode=auto\n").aspect_ratio == "auto", "old auto is auto");
    require(sfr::parse_launcher_settings("aspect_ratio=auto\naspect_mode=original\n").aspect_ratio == "auto",
            "new ratio key wins over the old key");
    for (const char* ratio : {"21:9", "32:9", "48:9", "4:3"}) {
        const auto bad = sfr::parse_launcher_settings(std::string("aspect_ratio=") + ratio + "\nui_align=left\n");
        require(bad.aspect_ratio == defaults.aspect_ratio && bad.ui_align == "edge", "unsupported choices use defaults");
    }
    require(sfr::aspect_ratio_choices() == std::vector<std::string>{"auto", "16:9"}, "launcher offers only Auto and 16:9");
    const auto wide = sfr::parse_launcher_settings("aspect_ratio=auto\nwindow_width=5120\nwindow_height=1440\nui_align=center\n");
    require(value_of(wide, "SFR_WINDOW_WIDTH") == "5120" && value_of(wide, "SFR_WINDOW_HEIGHT") == "1440" &&
            value_of(wide, "SFR_ASPECT_RATIO").empty() && value_of(wide, "SFR_UI_ALIGN") == "center",
            "Auto preserves an ultrawide resolution and the chosen HUD alignment");
    const auto sizes = sfr::common_window_sizes();
    for (const auto& wide_size : {std::pair{2560u, 720u}, std::pair{2560u, 1080u}, std::pair{3440u, 1440u},
                                  std::pair{5120u, 1440u}})
        require(std::any_of(sizes.begin(), sizes.end(),
                            [&](const sfr::WindowSize& s) {
                                return s.width == wide_size.first && s.height == wide_size.second;
                            }),
                "the common window sizes include the ultrawide ones");
}

void rendering_resolution_settings() {
    const sfr::LauncherSettings defaults;
    require(defaults.resolution_scale == 0, "the resolution scale defaults to Original");
    require(sfr::format_launcher_settings(defaults).find("resolution_scale=0\n") != std::string::npos,
            "the resolution scale is saved as a percent, 0 for Original");
    const auto& choices = sfr::resolution_scale_choices();
    require(choices.size() == 13 && choices.front() == 0 && choices.back() == 300,
            "Original, then 0.25x to 3.0x in 12 steps");
    for (size_t i = 1; i < choices.size(); ++i)
        require(choices[i] == 25 * i, "the choices are every multiple of 25 from 25 to 300");
    // Original draws the game's own 720 lines whatever the output: what every
    // earlier version drew, on a 4K display or a phone alike.
    for (const char* window : {"window_width=3840\nwindow_height=2160\nfullscreen=0\n",
                               "window_width=1920\nwindow_height=1080\nfullscreen=0\n"})
        require(value_of(sfr::parse_launcher_settings(window), "SFR_RENDER_SCALE") == "100",
                "Original renders 720 lines at any output size");
    require(sfr::resolution_scale_label(25) == "0.25x" && sfr::resolution_scale_label(50) == "0.5x" &&
            sfr::resolution_scale_label(75) == "0.75x" && sfr::resolution_scale_label(100) == "1.0x" &&
            sfr::resolution_scale_label(125) == "1.25x" && sfr::resolution_scale_label(150) == "1.5x" &&
            sfr::resolution_scale_label(175) == "1.75x" && sfr::resolution_scale_label(300) == "3.0x",
            "labels show two decimals only when needed");
    require(value_of(defaults, "SFR_RENDER_SCALE") == "100",
            "without a window or desktop size 1.0x renders the title's 720 lines");

    // 1.0x draws as many lines as the window shows: the game's percent of 720.
    const struct { const char* window; const char* scale; const char* percent; uint32_t width, height; } cases[] = {
        {"window_width=3440\nwindow_height=1440\n", "100", "200", 2560, 1440},
        {"window_width=3440\nwindow_height=1440\n", "50", "100", 1280, 720},
        {"window_width=1920\nwindow_height=1080\n", "100", "150", 1920, 1080},
        {"window_width=1920\nwindow_height=1080\n", "150", "225", 2880, 1620},
        {"window_width=1280\nwindow_height=720\n", "300", "300", 3840, 2160},
        {"window_width=2560\nwindow_height=1440\n", "250", "500", 6400, 3600},
        {"window_width=5120\nwindow_height=1440\n", "100", "200", 2560, 1440},
        // The frame stays 1280x720 (16:9) whatever the window's shape; only
        // its height decides the scale. 166.7% rounds to 167.
        {"window_width=1920\nwindow_height=1200\n", "100", "167", 2138, 1202},
        // 37.5% rounds to 38, and odd sides round to even ones.
        {"window_width=960\nwindow_height=540\n", "50", "38", 486, 274},
    };
    for (const auto& c : cases) {
        const auto settings =
            sfr::parse_launcher_settings(std::string(c.window) + "aspect_ratio=16:9\nresolution_scale=" + c.scale + "\n");
        require(std::to_string(settings.resolution_scale) == c.scale, "each resolution scale is read");
        const auto saved = sfr::parse_launcher_settings(sfr::format_launcher_settings(settings));
        require(saved.resolution_scale == settings.resolution_scale, "the resolution scale survives a round trip");
        require(value_of(saved, "SFR_RENDER_SCALE") == c.percent,
                "SFR_RENDER_SCALE = round(window height * scale / 720 * 100)");
        const auto internal = sfr::internal_resolution(saved);
        require(internal.width == c.width && internal.height == c.height && internal.width % 2 == 0 &&
                internal.height % 2 == 0, "the internal size scales the 1280x720 frame, in even pixels");
        require(value_of(saved, "SFR_WINDOW_WIDTH") == std::to_string(saved.window_width),
                "the resolution scale does not change the window size");
    }

    // Full screen scales the display, not the window.
    auto full = sfr::parse_launcher_settings(
        "window_width=1280\nwindow_height=720\nfullscreen=1\naspect_ratio=16:9\nresolution_scale=100\n");
    sfr::apply_default_window_size(full, 3840, 2160);
    require(full.window_width == 1280 && full.window_height == 720, "a saved window size is kept");
    require(value_of(full, "SFR_RENDER_SCALE") == "300", "full screen scales the display's height");
    // 3.0x of 2160 lines asks for 900%: the most is 800%, and 1280 wide at
    // 720 lines may not exceed 8192 pixels (640%).
    full.resolution_scale = 300;
    require(value_of(full, "SFR_RENDER_SCALE") == "800", "the asked percent stays within 25..800");
    const auto big = sfr::internal_resolution(full);
    require(big.percent == 640 && big.width == 8192 && big.height == 4608, "and is lowered to fit 8192 pixels");
    full.display_width = 5120;
    full.display_height = 1440;
    const auto wide = sfr::internal_resolution(full);
    require(wide.logical_width == 1280 && wide.requested_percent == 600 && wide.percent == 600 &&
            wide.width == 7680 && wide.height == 4320, "with 16:9 a wide display still scales the 1280x720 frame");
    // Auto widens the logical frame as the game does, so the internal size
    // keeps the output's shape.
    full.aspect_ratio = "auto";
    full.display_width = 3440;
    full.display_height = 1440;
    full.resolution_scale = 100;
    const auto auto_wide = sfr::internal_resolution(full);
    require(auto_wide.logical_width == 1720 && auto_wide.width == 3440 && auto_wide.height == 1440,
            "Auto at 1.0x renders a 3440x1440 display at its own size");
    full.resolution_scale = 0;
    const auto auto_original = sfr::internal_resolution(full);
    require(auto_original.percent == 100 && auto_original.width == 1720 && auto_original.height == 720,
            "Original in Auto keeps 720 lines across the wider frame");

    // The old key (a percent of 1280x720) becomes the step that draws about
    // as many lines in the saved window; 100 was the original 720 lines.
    const struct { const char* window; const char* old; uint32_t scale; } olds[] = {
        {"window_width=1280\nwindow_height=720\n", "100", 0},
        {"window_width=1280\nwindow_height=720\n", "200", 200},
        {"window_width=1280\nwindow_height=720\n", "50", 50},
        {"window_width=1920\nwindow_height=1080\n", "150", 100},
        {"window_width=1920\nwindow_height=1080\n", "300", 200},
        {"window_width=1920\nwindow_height=1080\n", "50", 25},
        {"", "75", 75},
    };
    for (const auto& o : olds) {
        const auto old = sfr::parse_launcher_settings(std::string(o.window) + "render_scale=" + o.old + "\n");
        require(old.resolution_scale == o.scale, "an old render_scale is converted to the nearest step");
        require(sfr::format_launcher_settings(old).find("render_scale=") == std::string::npos,
                "and is not saved again");
    }
    require(sfr::parse_launcher_settings("render_scale=200\nresolution_scale=150\n").resolution_scale == 150,
            "the new key wins over the old one");
    for (const char* scale : {"", "abc", "24", "26", "49", "99", "101", "110", "130", "310", "350", "400",
                              "-50", "+50", "50.0", "50junk", "4294967296"}) {
        const auto settings = sfr::parse_launcher_settings(std::string("resolution_scale=") + scale + "\n");
        require(settings.resolution_scale == 0, "malformed or unsupported resolution scales read as Original");
    }
    require(sfr::parse_launcher_settings("resolution_scale=50\nresolution_scale=130\n").resolution_scale == 0,
            "an invalid later resolution scale resets to Original");
    sfr::LauncherSettings invalid;
    invalid.resolution_scale = 130;
    require(sfr::format_launcher_settings(invalid).find("resolution_scale=0\n") != std::string::npos &&
            value_of(invalid, "SFR_RENDER_SCALE") == "100",
            "unsupported in-memory settings serialize and launch as Original");
}

void window_size_defaults_to_the_desktop() {
    sfr::LauncherSettings fresh;
    require(fresh.window_width == 0 && fresh.window_height == 0, "no window size is chosen at first");
    require(value_of(fresh, "SFR_WINDOW_WIDTH") == "1280" && value_of(fresh, "SFR_WINDOW_HEIGHT") == "720",
            "without a desktop size the game gets 1280x720");
    sfr::apply_default_window_size(fresh, 3440, 1440);
    require(fresh.window_width == 3440 && fresh.window_height == 1440, "an unset window takes the desktop size");
    require(value_of(fresh, "SFR_RENDER_SCALE") == "100", "and Original still renders 720 lines");
    fresh.resolution_scale = 100;
    require(value_of(fresh, "SFR_RENDER_SCALE") == "200", "while 1.0x renders the desktop's lines");
    const auto saved = sfr::parse_launcher_settings(sfr::format_launcher_settings(fresh));
    require(saved.window_width == 3440 && saved.window_height == 1440, "the filled-in size is saved");
    auto chosen = sfr::parse_launcher_settings("fullscreen=0\nwindow_width=1600\nwindow_height=900\n");
    sfr::apply_default_window_size(chosen, 3440, 1440);
    require(chosen.window_width == 1600 && chosen.window_height == 900, "an explicit window size is kept");
    auto partial = sfr::parse_launcher_settings("fullscreen=0\nwindow_width=1600\n");
    sfr::apply_default_window_size(partial, 2560, 1440);
    require(partial.window_width == 2560 && partial.window_height == 1440, "half a size is not a choice");
    auto unknown = sfr::parse_launcher_settings("");
    sfr::apply_default_window_size(unknown, 0, 0);
    require(unknown.window_width == 1280 && unknown.window_height == 720, "an unknown desktop leaves 1280x720");
}

void custom_window_size() {
    require(sfr::is_listed_window_size(1920, 1080, 3440, 1440), "a common size is listed");
    require(sfr::is_listed_window_size(3440, 1440, 3440, 1440), "the desktop size is listed");
    require(!sfr::is_listed_window_size(3000, 1300, 1920, 1080), "an unlisted size is custom");
    require(!sfr::is_listed_window_size(1280, 721, 1920, 1080), "one pixel off is custom");
    uint32_t value = 777;
    require(sfr::parse_window_dimension("1920", value) && value == 1920, "digits are read");
    require(sfr::parse_window_dimension("0001600", value) && value == 1600, "leading zeros are fine");
    require(sfr::parse_window_dimension("5", value) && value == 160, "a small value is raised to 160");
    require(sfr::parse_window_dimension("20000", value) && value == 16384, "a large value is lowered to 16384");
    require(sfr::parse_window_dimension("99999999999999999999", value) && value == 16384, "an enormous value cannot overflow");
    value = 777;
    for (const char* text : {"", " ", "12a", "-5", "1e3", "19 20", "+7"})
        require(!sfr::parse_window_dimension(text, value) && value == 777, "empty or non-numeric text is ignored");
    auto custom = sfr::parse_launcher_settings("fullscreen=0\nwindow_width=3000\nwindow_height=1300\n");
    sfr::apply_default_window_size(custom, 1920, 1080);
    require(custom.window_width == 3000 && custom.window_height == 1300, "a custom size persists through the existing keys");
    require(!sfr::is_listed_window_size(custom.window_width, custom.window_height, 1920, 1080),
            "and is custom again on the next launch");
    require(sfr::internal_resolution(custom).output_height == 1300, "the scale follows the custom size");
}

// Issue #284: the button prompts under the game's pose pictures.
void button_prompt_settings() {
    sfr::LauncherSettings defaults;
    require(defaults.button_prompts && value_of(defaults, "SFR_BUTTON_PROMPTS") == "1", "prompts are on by default");
    auto off = defaults;
    off.button_prompts = false;
    require(value_of(off, "SFR_BUTTON_PROMPTS") == "0", "turned off, the game is told so");
    require(!sfr::parse_launcher_settings(sfr::format_launcher_settings(off)).button_prompts, "off survives a round trip");
    require(sfr::parse_launcher_settings("").button_prompts, "an older settings file shows them");
}

// Issue #274: the Kinect's figure, sensor icon and microphone bar.
void hide_kinect_ui_settings() {
    sfr::LauncherSettings defaults;
    require(defaults.hide_kinect_ui && value_of(defaults, "SFR_HIDE_KINECT_UI") == "1",
            "without a camera the Kinect's indicators are hidden by default");
    auto voice = defaults;
    voice.voice = true;
    require(value_of(voice, "SFR_HIDE_KINECT_UI") == "player", "voice commands keep the microphone bar");
    for (const char* camera : {"motion", "kinect", "kinect_v2"}) {
        auto with_camera = defaults;
        with_camera.camera = camera;
        require(value_of(with_camera, "SFR_HIDE_KINECT_UI").empty(), "a camera always shows them");
    }
    auto shown = defaults;
    shown.hide_kinect_ui = false;
    require(value_of(shown, "SFR_HIDE_KINECT_UI").empty(), "turned off, they are shown");
    const auto read = sfr::parse_launcher_settings(sfr::format_launcher_settings(shown));
    require(!read.hide_kinect_ui, "turned off survives a round trip");
    require(sfr::parse_launcher_settings(sfr::format_launcher_settings(defaults)).hide_kinect_ui,
            "on survives a round trip");
    require(sfr::parse_launcher_settings("").hide_kinect_ui, "an older settings file hides them");
    require(sfr::parse_launcher_settings("hide_kinect_ui=0\n").hide_kinect_ui == false &&
                sfr::parse_launcher_settings("hide_kinect_ui=1\n").hide_kinect_ui,
            "the key reads both ways");
}

void title_stats_settings() {
    const sfr::LauncherSettings defaults;
    require(defaults.title_stats && value_of(defaults, "SFR_TITLE_STATS") == "1" &&
                sfr::format_launcher_settings(defaults).find("title_stats=1\n") != std::string::npos,
            "the title shows the performance by default");
    const auto off = sfr::parse_launcher_settings("title_stats=0\n");
    require(!off.title_stats && value_of(off, "SFR_TITLE_STATS") == "0" &&
                sfr::format_launcher_settings(off).find("title_stats=0\n") != std::string::npos,
            "turned off, the title is left alone and it stays off");
    // The in-game frame-rate counter (Issue #236): off unless chosen.
    require(!defaults.fps_overlay && value_of(defaults, "SFR_FPS_OVERLAY") == "0" &&
                sfr::format_launcher_settings(defaults).find("fps_overlay=0\n") != std::string::npos,
            "the in-game FPS counter is off by default");
    const auto fps = sfr::parse_launcher_settings("fps_overlay=1\n");
    require(fps.fps_overlay && value_of(fps, "SFR_FPS_OVERLAY") == "1" &&
                sfr::format_launcher_settings(fps).find("fps_overlay=1\n") != std::string::npos,
            "turned on, the counter is exported and stays on");
    // The achievement notification (Issue #288): on unless turned off.
    require(defaults.achievement_notifications && value_of(defaults, "SFR_ACHIEVEMENT_NOTIFICATIONS") == "1" &&
                sfr::format_launcher_settings(defaults).find("achievement_notifications=1\n") != std::string::npos,
            "the achievement notification is on by default");
    const auto quiet = sfr::parse_launcher_settings("achievement_notifications=0\n");
    require(!quiet.achievement_notifications && value_of(quiet, "SFR_ACHIEVEMENT_NOTIFICATIONS") == "0" &&
                sfr::format_launcher_settings(quiet).find("achievement_notifications=0\n") != std::string::npos,
            "turned off, the notification stays off and the game is told");
    // Super Sonic on his board (Issue #379): off, so the original flying form, unless chosen.
    require(!defaults.super_sonic_stay_on_board && value_of(defaults, "SFR_SUPER_SONIC_STAY_ON_BOARD") == "0" &&
                sfr::format_launcher_settings(defaults).find("super_sonic_stay_on_board=0\n") != std::string::npos,
            "Super Sonic keeps the flying form by default");
    const auto board = sfr::parse_launcher_settings("super_sonic_stay_on_board=1\n");
    require(board.super_sonic_stay_on_board && value_of(board, "SFR_SUPER_SONIC_STAY_ON_BOARD") == "1" &&
                sfr::format_launcher_settings(board).find("super_sonic_stay_on_board=1\n") != std::string::npos,
            "turned on, Super Sonic stays on the board and the game is told");
    // All types on the board (Issue #393): off by default, and only with stay on the board.
    require(!defaults.super_sonic_all_types && value_of(defaults, "SFR_SUPER_SONIC_ALL_TYPES") == "0" &&
                sfr::format_launcher_settings(defaults).find("super_sonic_all_types=0\n") != std::string::npos,
            "Super Sonic keeps the gear's types by default");
    const auto all = sfr::parse_launcher_settings("super_sonic_stay_on_board=1\nsuper_sonic_all_types=1\n");
    require(all.super_sonic_all_types && value_of(all, "SFR_SUPER_SONIC_ALL_TYPES") == "1" &&
                sfr::format_launcher_settings(all).find("super_sonic_all_types=1\n") != std::string::npos,
            "turned on with stay on the board, Super Sonic gets all types and the game is told");
    const auto alone = sfr::parse_launcher_settings("super_sonic_all_types=1\n");
    require(alone.super_sonic_all_types && value_of(alone, "SFR_SUPER_SONIC_ALL_TYPES") == "0",
            "without stay on the board, the game is not told to give all types");
    // CPU difficulty (Issue #420): Normal, the original game, by default; the four levels are kept and
    // passed on, anything else reads as Normal.
    require(defaults.cpu_difficulty == "normal" && value_of(defaults, "SFR_CPU_DIFFICULTY") == "normal" &&
                sfr::format_launcher_settings(defaults).find("cpu_difficulty=normal\n") != std::string::npos,
            "the computer racers are the original ones by default");
    for (const char* level : {"newbie", "easy", "normal", "hard"}) {
        const auto chosen = sfr::parse_launcher_settings(std::string("cpu_difficulty=") + level + "\n");
        require(chosen.cpu_difficulty == level && value_of(chosen, "SFR_CPU_DIFFICULTY") == level &&
                    sfr::format_launcher_settings(chosen).find(std::string("cpu_difficulty=") + level + "\n") !=
                        std::string::npos,
                "a chosen CPU difficulty is saved and the game is told");
    }
    const auto unknown = sfr::parse_launcher_settings("cpu_difficulty=insane\n");
    require(unknown.cpu_difficulty == "normal" && value_of(unknown, "SFR_CPU_DIFFICULTY") == "normal",
            "an unknown CPU difficulty reads as Normal");
    // Plain race loading screen (Issue #365): off by default, the original loading screen; on is saved and
    // passed on, off exports the name with no value, which the game reads as off.
    require(!defaults.plain_race_loading && value_of(defaults, "SFR_PLAIN_RACE_LOADING").empty() &&
                sfr::format_launcher_settings(defaults).find("plain_race_loading=0\n") != std::string::npos,
            "the race loading screen is the original by default");
    const auto plain = sfr::parse_launcher_settings("plain_race_loading=1\n");
    require(plain.plain_race_loading && value_of(plain, "SFR_PLAIN_RACE_LOADING") == "1" &&
                sfr::format_launcher_settings(plain).find("plain_race_loading=1\n") != std::string::npos,
            "a plain race loading screen is saved and the game is told");
}

void race_frameskip_settings() {
    const sfr::LauncherSettings defaults;
    require(defaults.race_frameskip == "auto" && value_of(defaults, "SFR_RACE_FRAMESKIP") == "1" &&
                sfr::format_launcher_settings(defaults).find("race_frameskip=auto\n") != std::string::npos,
            "frame skipping is Auto by default");
    require(value_of(defaults, "SFR_TEST_RACE_SKIP_SLOW").empty(),
            "the experiment's old switch is removed, so an inherited one cannot override the choice");
    for (const auto& [name, env] : {std::pair{"auto", "1"}, std::pair{"always", "2"}, std::pair{"off", "0"}}) {
        const auto read = sfr::parse_launcher_settings(std::string("race_frameskip=") + name + "\n");
        const auto saved = sfr::parse_launcher_settings(sfr::format_launcher_settings(read));
        require(read.race_frameskip == name && saved.race_frameskip == name,
                "each frame skipping choice survives a round trip");
        require(value_of(saved, "SFR_RACE_FRAMESKIP") == env, "each frame skipping choice reaches the game");
    }
    for (const char* text : {"race_frameskip=2\n", "race_frameskip=ALWAYS\n", "race_frameskip=\n", "race_frameskip=on\n"})
        require(sfr::parse_launcher_settings(text).race_frameskip == "auto", "an unknown frame skipping value keeps Auto");
    sfr::LauncherSettings odd;
    odd.race_frameskip = "sometimes";
    require(value_of(odd, "SFR_RACE_FRAMESKIP") == "1" &&
                sfr::format_launcher_settings(odd).find("race_frameskip=auto\n") != std::string::npos,
            "a value off the list is written and exported as Auto");
}

// The Test options table (test_options.h) is well formed.
void test_option_table() {
    const auto options = sfr::test_options();
    require(!options.empty(), "the table lists test options");
    std::set<std::string_view> variables;
    for (const auto& option : options) {
        require(std::string_view(option.variable).starts_with("SFR_"), "each option is a game variable");
        require(variables.insert(option.variable).second, "each variable is listed once");
        require(sfr::find_test_option(option.variable) == &option, "each option is found by its variable");
        require(option.platforms != 0 && (option.platforms & ~sfr::test_platform::all) == 0,
                "each option is shown somewhere");
        require(int(option.group) >= 0 && size_t(option.group) < std::size(sfr::test_group_names),
                "each option has a section");
        for (int language = 0; language < 2; ++language) {
            require(option.label[language] && *option.label[language], "each option is named in both languages");
            require(option.hint[language] && *option.hint[language], "each option is explained in both languages");
        }
        require(std::string_view(option.hint[0]).starts_with("For testing"), "each hint says it is for testing");
        require(std::string_view(option.hint[1]).starts_with("測試用"), "each Chinese hint says it is for testing");
        require(!option.choices.empty(), "each option has a choice besides Default");
        std::set<std::string_view> values;
        for (const auto& choice : option.choices) {
            require(choice.value && *choice.value, "a choice sets a value (Default is the one that sets none)");
            require(values.insert(choice.value).second, "an option's values differ");
            require(sfr::find_test_choice(option, choice.value) == &choice, "each choice is found by its value");
            for (int language = 0; language < 2; ++language)
                require(choice.label[language] && *choice.label[language], "each choice is named in both languages");
        }
        require(!sfr::find_test_choice(option, "") && !sfr::find_test_choice(option, "default"),
                "Default is not a choice with a value");
    }
    require(!sfr::find_test_option("SFR_NOT_AN_OPTION"), "an unknown variable is no option");
    // The switches asked of players so far are on the page.
    for (const char* variable : {"SFR_TEST_DISPATCH_LOOP", "SFR_CORE_PLAN", "SFR_STEP_WAITS_COLLISION",
                                 "SFR_TEST_NO_INVERTED_DEPTH", "SFR_MAIN_AFFINITY", "SFR_INDEX_CACHE",
                                 "SFR_PERF_HINT", "SFR_MAIN_HELPS_JOBS", "SFR_MAIN_HELPS_COLLISION"})
        require(sfr::find_test_option(variable), "a switch asked of players is a test option");
    // None is set by the launcher's own settings: the page would fight them.
    sfr::LauncherSettings defaults;
    for (const auto& [name, value] : sfr::game_environment(defaults))
        require(!sfr::find_test_option(name), "no test option is also a launcher setting");
    require(sfr::test_option_applies(*sfr::find_test_option("SFR_TEST_DISPATCH_LOOP")),
            "an option for every platform applies here");
    const auto* core_plan = sfr::find_test_option("SFR_CORE_PLAN");
    require(sfr::test_option_applies(*core_plan, sfr::test_platform::android) &&
                !sfr::test_option_applies(*core_plan, sfr::test_platform::windows),
            "the core placement is an Android option");
    const auto* hint = sfr::find_test_option("SFR_PERF_HINT");
    require(sfr::test_option_applies(*hint, sfr::test_platform::android) &&
                !sfr::test_option_applies(*hint, sfr::test_platform::windows) && sfr::find_test_choice(*hint, "1"),
            "performance hints are an Android option that turns on");
    // On by default in the game, so the page offers only Off (Issue #176).
    for (const char* name : {"SFR_CLEAR_LOAD_OPS", "SFR_DEFER_CLEARS"}) {
        const auto* option = sfr::find_test_option(name);
        require(option && sfr::test_option_applies(*option, sfr::test_platform::android) &&
                    sfr::test_option_applies(*option, sfr::test_platform::windows) &&
                    sfr::find_test_choice(*option, "0") && !sfr::find_test_choice(*option, "1"),
                "the #176 render pass options are options that turn off");
    }
}

// Linux asks SDL for Wayland, then X11 (video_driver.h, Issue #365).
void linux_video_driver_choice() {
    // Versions as SDL_VERSIONNUM gives them: 2.32.8 is 5208, 2.24.0 4400, 2.0.20 2020.
    const auto hint = [](const char* player, const char* x11, int version) {
        const char* chosen = sfr::linux_video_driver_hint(player, x11, version);
        return std::string(chosen ? chosen : "(SDL's own)");
    };
    require(hint(nullptr, nullptr, 5208) == "wayland,x11", "Wayland first, X11 after it, with a current SDL");
    require(hint("", nullptr, 4400) == "wayland,x11", "an empty SDL_VIDEODRIVER is not the player's choice");
    require(hint("x11", nullptr, 5208) == "(SDL's own)" && hint("wayland", "1", 5208) == "(SDL's own)",
            "the player's own SDL_VIDEODRIVER wins");
    require(hint(nullptr, "1", 5208) == "x11" && hint(nullptr, "1", 2020) == "x11", "the Test option asks for X11");
    require(hint(nullptr, "0", 5208) == "wayland,x11", "only On asks for X11");
    require(hint(nullptr, nullptr, 2020) == "(SDL's own)" && hint(nullptr, nullptr, 2022) == "(SDL's own)" &&
                hint(nullptr, nullptr, 4301) == "(SDL's own)",
            "SDL before 2.24 (no driver list) is left to choose, as before");
    const auto* option = sfr::find_test_option("SFR_TEST_X11");
    require(option && sfr::test_option_applies(*option, sfr::test_platform::linux_desktop) &&
                !sfr::test_option_applies(*option, sfr::test_platform::windows) &&
                !sfr::test_option_applies(*option, sfr::test_platform::android) && sfr::find_test_choice(*option, "1"),
            "Use X11 is a Linux option that turns on");
}

void test_option_settings() {
    using Environment = std::vector<std::pair<std::string, std::string>>;
    const auto exported = [](const Environment& environment, std::string_view name) -> const std::string* {
        for (const auto& [key, value] : environment)
            if (key == name) return &value;
        return nullptr;
    };
    // Default: nothing saved, nothing exported, so a player who never opens
    // the page runs the game exactly as before.
    const sfr::LauncherSettings defaults;
    require(defaults.test_options.empty(), "every test option starts at Default");
    require(sfr::format_launcher_settings(defaults).find("test_option.") == std::string::npos,
            "Default writes nothing to settings.ini");
    const auto base = sfr::game_environment(defaults);
    for (const auto& option : sfr::test_options())
        require(!exported(base, option.variable), "Default exports nothing");

    // Each choice survives settings.ini and reaches the game where it applies.
    for (const auto& option : sfr::test_options())
        for (const auto& choice : option.choices) {
            sfr::LauncherSettings settings;
            settings.test_options[option.variable] = choice.value;
            const std::string text = sfr::format_launcher_settings(settings);
            require(text.find(std::string("test_option.") + option.variable + '=' + choice.value + '\n') != std::string::npos,
                    "a chosen test option is written");
            const auto read = sfr::parse_launcher_settings(text);
            require(read.test_options == settings.test_options, "a chosen test option survives a round trip");
            const auto environment = sfr::game_environment(read);
            const std::string* value = exported(environment, option.variable);
            if (sfr::test_option_applies(option)) require(value && *value == choice.value, "a chosen test option reaches the game");
            else require(!value, "an option for another platform is not exported here");
            require(environment.size() == base.size() + (value ? 1 : 0), "a test option adds only its own variable");
        }

    // Several at once, in the table's order in the file.
    sfr::LauncherSettings several;
    several.test_options["SFR_STEP_WAITS_COLLISION"] = "0";
    several.test_options["SFR_TEST_DISPATCH_LOOP"] = "1";
    const std::string text = sfr::format_launcher_settings(several);
    require(text.find("test_option.SFR_TEST_DISPATCH_LOOP=1\n") < text.find("test_option.SFR_STEP_WAITS_COLLISION=0\n"),
            "test options are written in the table's order");
    require(sfr::parse_launcher_settings(text).test_options == several.test_options, "several test options survive");

    // What a hand-edited or older file may hold stays at Default.
    for (const char* line : {"test_option.SFR_TEST_DISPATCH_LOOP=2\n", "test_option.SFR_TEST_DISPATCH_LOOP=\n",
                             "test_option.SFR_TEST_DISPATCH_LOOP=default\n", "test_option.SFR_NOT_AN_OPTION=1\n",
                             "test_option.=1\n", "test_option.SFR_CALL_BUDGET=1\n", "test_option.SFR_TEST_NO_CLIP_DISTANCE=0\n",
                             "test_option.SFR_CORE_PLAN=45\n"})
        require(sfr::parse_launcher_settings(line).test_options.empty(), "an unknown test option or value keeps Default");
    sfr::LauncherSettings odd;
    odd.test_options["SFR_TEST_DISPATCH_LOOP"] = "7";
    odd.test_options["SFR_NOT_AN_OPTION"] = "1";
    require(sfr::format_launcher_settings(odd).find("test_option.") == std::string::npos &&
                sfr::game_environment(odd).size() == base.size(),
            "a value set in code that is no choice is neither written nor exported");

    // Reset all test options: an empty map, which is Default for each.
    several.test_options.clear();
    require(sfr::game_environment(several).size() == base.size(), "a reset exports nothing again");

    // The game's TEST_OPTIONS line.
    std::map<std::string, std::string> environment;
    const auto get = [&](const char* name) -> const char* {
        const auto found = environment.find(name);
        return found == environment.end() ? nullptr : found->second.c_str();
    };
    require(sfr::describe_test_options(get) == "TEST_OPTIONS none", "no test option says none");
    environment["SFR_STEP_WAITS_COLLISION"] = "0";
    environment["SFR_TEST_DISPATCH_LOOP"] = "1";
    environment["SFR_FRAME_METRICS"] = "";        // empty: not set
    environment["SFR_CALL_BUDGET"] = "12";        // not a test option
    require(sfr::describe_test_options(get) == "TEST_OPTIONS SFR_TEST_DISPATCH_LOOP=1 SFR_STEP_WAITS_COLLISION=0",
            "the log line lists the test options set, in the table's order");
}

void save_directory_settings() {
    const auto root = std::filesystem::temp_directory_path() / "sfr_launcher_saves_test";
    std::filesystem::remove_all(root);
    const sfr::LauncherSettings defaults;
    require(sfr::resolved_save_directory(defaults, root) == root / "save", "the saves default to save beside the launcher");
    require(sfr::format_launcher_settings(defaults).find("save_directory=\n") != std::string::npos,
            "an empty save folder is written as empty");
    const auto relative = sfr::parse_launcher_settings("save_directory=../saves\n");
    require(relative.save_directory == std::filesystem::path("../saves") &&
                sfr::resolved_save_directory(relative, root / "launcher") == root / "saves",
            "a relative save folder is from the launcher");
    const auto chosen = (root / "elsewhere").lexically_normal();
    sfr::LauncherSettings absolute;
    absolute.save_directory = chosen;
    require(sfr::resolved_save_directory(sfr::parse_launcher_settings(sfr::format_launcher_settings(absolute)), root) == chosen,
            "a chosen save folder survives a save and is used as it is");
    require(!sfr::has_game_save(chosen), "a missing folder holds no save");
    std::filesystem::create_directories(chosen / "E000C56DDFFD8EA0" / "00000001" / "SfrAllData.sav");
    require(!sfr::has_game_save(chosen), "an empty content folder is no save");
    std::ofstream(chosen / "E000C56DDFFD8EA0" / "00000001" / "SfrAllData.sav" / "SfrAllData.sav") << "x";
    require(sfr::has_game_save(chosen), "a player's SfrAllData.sav is a save");
    std::filesystem::remove_all(root);
}

void menu_steady_settings() {
    const sfr::LauncherSettings defaults;
    require(sfr::format_launcher_settings(defaults).find("menu_steady_radius=8\n") != std::string::npos &&
                sfr::format_launcher_settings(defaults).find("menu_steady_radius_v2=0\n") != std::string::npos,
            "the steadying starts at 8 mm for the webcam and Xbox 360 Kinect, off for a Kinect v2");
    for (const char* camera : {"motion", "kinect"}) {
        const auto chosen = sfr::parse_launcher_settings(std::string("camera=") + camera + "\n");
        require(value_of(chosen, "SFR_MENU_HAND_STEADY") == "1" && value_of(chosen, "SFR_MENU_STEADY_RADIUS") == "8",
                "8 mm reaches the game with the webcam and the Xbox 360 Kinect");
    }
    const auto v2 = sfr::parse_launcher_settings("camera=kinect_v2\nmenu_steady_radius=8\n");
    require(value_of(v2, "SFR_MENU_HAND_STEADY") == "0" && value_of(v2, "SFR_MENU_STEADY_RADIUS").empty(),
            "a Kinect v2 starts off, whatever the webcam's circle is");
    const auto v2_set = sfr::parse_launcher_settings("camera=kinect_v2\nmenu_steady_radius_v2=5\n");
    require(value_of(v2_set, "SFR_MENU_STEADY_RADIUS") == "5" && sfr::menu_steady_for(v2_set) == 5 &&
                v2_set.menu_steady_radius == 8,
            "a Kinect v2's own circle reaches the game and leaves the webcam's alone");
    const auto wide = sfr::parse_launcher_settings("camera=motion\nmenu_steady_radius=15\n");
    require(wide.menu_steady_radius == 15 && value_of(wide, "SFR_MENU_STEADY_RADIUS") == "15" &&
                sfr::format_launcher_settings(wide).find("menu_steady_radius=15\n") != std::string::npos,
            "a chosen circle survives a save and reaches the game");
    const auto off = sfr::parse_launcher_settings("camera=motion\nmenu_steady_radius=0\n");
    require(value_of(off, "SFR_MENU_HAND_STEADY") == "0" && value_of(off, "SFR_MENU_STEADY_RADIUS").empty(),
            "0 starts the steadying off");
    for (const char* bad : {"31", "-1", "big"})
        require(sfr::parse_launcher_settings(std::string("menu_steady_radius=") + bad + "\n").menu_steady_radius == 8,
                "an out-of-range circle keeps the default");
}

void screenshot_settings() {
    const sfr::LauncherSettings defaults;
    const std::string written = sfr::format_launcher_settings(defaults);
    require(defaults.screenshot_key == 0x7B && defaults.screenshot_pad && defaults.screenshot_directory.empty() &&
                defaults.screenshot_format == "png" && written.find("screenshot_key=F12\n") != std::string::npos &&
                written.find("screenshot_format=png\n") != std::string::npos,
            "screenshots start on F12, the Share button, the Pictures folder and PNG");
#if defined(__ANDROID__) || defined(SFR_IOS)
    require(value_of(defaults, "SFR_SCREENSHOT_KEY") == "none" && value_of(defaults, "SFR_SCREENSHOT_PAD") == "0",
            "a phone takes its own screenshots");
#else
    require(value_of(defaults, "SFR_SCREENSHOT_KEY") == "F12" && value_of(defaults, "SFR_SCREENSHOT_PAD") == "1" &&
                value_of(defaults, "SFR_SCREENSHOT_DIR").empty() && value_of(defaults, "SFR_SCREENSHOT_FORMAT") == "png",
            "the defaults reach the game");
    const auto chosen = sfr::parse_launcher_settings(
        "screenshot_key=P\nscreenshot_pad=0\nscreenshot_directory=shots\nscreenshot_format=jpeg\n");
    require(chosen.screenshot_key == 'P' && !chosen.screenshot_pad && chosen.screenshot_format == "jpeg" &&
                value_of(chosen, "SFR_SCREENSHOT_KEY") == "P" && value_of(chosen, "SFR_SCREENSHOT_PAD") == "0" &&
                value_of(chosen, "SFR_SCREENSHOT_FORMAT") == "jpeg",
            "chosen screenshot settings reach the game");
    const std::string folder = value_of(chosen, "SFR_SCREENSHOT_DIR", "launcher");
    require(!folder.empty() && folder != "shots" && folder.size() > 5 && folder.substr(folder.size() - 5) == "shots",
            "a relative folder is from the launcher");
    const std::string again = sfr::format_launcher_settings(chosen);
    require(again.find("screenshot_key=P\n") != std::string::npos && again.find("screenshot_pad=0\n") != std::string::npos &&
                again.find("screenshot_directory=shots\n") != std::string::npos &&
                again.find("screenshot_format=jpeg\n") != std::string::npos,
            "chosen screenshot settings survive a save");
    const auto none = sfr::parse_launcher_settings("screenshot_key=none\n");
    require(none.screenshot_key == 0 && value_of(none, "SFR_SCREENSHOT_KEY") == "none" &&
                sfr::format_launcher_settings(none).find("screenshot_key=none\n") != std::string::npos,
            "no screenshot key");
    const auto taken = sfr::parse_launcher_settings("screenshot_key=Q\n");  // LB's
    require(sfr::screenshot_key_taken(taken) && value_of(taken, "SFR_SCREENSHOT_KEY") == "none" &&
                !sfr::screenshot_key_taken(defaults),
            "a key the controls use is not also the screenshot key");
#endif
    // Pad swimming: the No Kinect Patch's unless the original is chosen.
    require(defaults.pad_swimming == "no_kinect_patch" && written.find("pad_swimming=no_kinect_patch\n") != std::string::npos &&
                value_of(defaults, "SFR_PAD_SWIMMING") == "no_kinect_patch",
            "pad swimming starts as the No Kinect Patch's");
    const auto original_swim = sfr::parse_launcher_settings("pad_swimming=original\n");
    require(original_swim.pad_swimming == "original" && value_of(original_swim, "SFR_PAD_SWIMMING") == "original" &&
                sfr::parse_launcher_settings(sfr::format_launcher_settings(original_swim)).pad_swimming == "original",
            "original pad swimming reaches the game and survives a save");
    require(sfr::parse_launcher_settings("pad_swimming=fast\n").pad_swimming == "no_kinect_patch",
            "an unknown pad swimming keeps the default");
    // Photo mode: off unless chosen, and never on a phone.
    require(!defaults.photo_mode && written.find("photo_mode=0\n") != std::string::npos &&
                value_of(defaults, "SFR_PHOTO_MODE") == "0",
            "photo mode starts off");
    const auto photo = sfr::parse_launcher_settings("photo_mode=1\n");
#if defined(__ANDROID__) || defined(SFR_IOS)
    require(photo.photo_mode && value_of(photo, "SFR_PHOTO_MODE") == "0", "a phone has no photo key");
#else
    require(photo.photo_mode && value_of(photo, "SFR_PHOTO_MODE") == "1" &&
                sfr::format_launcher_settings(photo).find("photo_mode=1\n") != std::string::npos,
            "photo mode chosen reaches the game and survives a save");
    // F9 is photo mode's: with it on, a screenshot key on F9 gives way...
    const auto shot_f9 = sfr::parse_launcher_settings("screenshot_key=F9\n");
    const auto shot_f9_photo = sfr::parse_launcher_settings("screenshot_key=F9\nphoto_mode=1\n");
    require(!sfr::screenshot_key_taken(shot_f9) && value_of(shot_f9, "SFR_SCREENSHOT_KEY") == "F9" &&
                sfr::screenshot_key_taken(shot_f9_photo) && sfr::screenshot_key_is_photo_key(shot_f9_photo) &&
                value_of(shot_f9_photo, "SFR_SCREENSHOT_KEY") == "none" &&
                value_of(shot_f9_photo, "SFR_PHOTO_MODE") == "1" &&
                sfr::format_launcher_settings(shot_f9_photo).find("screenshot_key=F9\n") != std::string::npos,
            "photo mode keeps F9 from the screenshot key, which is kept for when it is off");
    // ...and a control on F9 keeps it: then the game gets no photo mode.
    const auto control_f9 = sfr::parse_launcher_settings("player1_keys=a=F9\n");
    const auto control_f9_photo = sfr::parse_launcher_settings("player1_keys=a=F9\nphoto_mode=1\n");
    require(sfr::controls_use_key(control_f9, sfr::photo_mode_key) && !sfr::photo_key_taken(control_f9) &&
                sfr::photo_key_taken(control_f9_photo) && control_f9_photo.photo_mode &&
                value_of(control_f9_photo, "SFR_PHOTO_MODE") == "0" && !sfr::photo_key_taken(photo) &&
                !sfr::controls_use_key(defaults, sfr::photo_mode_key),
            "a control on F9 keeps it, and photo mode stays off");
    // Both on F9: the control has it, so the reason is the control's.
    const auto both_f9 = sfr::parse_launcher_settings("player1_keys=a=F9\nscreenshot_key=F9\nphoto_mode=1\n");
    require(sfr::screenshot_key_taken(both_f9) && sfr::photo_key_taken(both_f9) &&
                value_of(both_f9, "SFR_SCREENSHOT_KEY") == "none" && value_of(both_f9, "SFR_PHOTO_MODE") == "0",
            "a control on F9 keeps it from both");
#endif
    const auto bad = sfr::parse_launcher_settings("screenshot_key=Nope\nscreenshot_format=bmp\n");
    require(bad.screenshot_key == 0x7B && bad.screenshot_format == "png", "unknown values keep the defaults");
}

void menu_cursor_settings() {
    const sfr::LauncherSettings defaults;
    require(defaults.mouse_cursor_smoothing == -1 && defaults.body_cursor_smoothing == -1 &&
                value_of(defaults, "SFR_MOUSE_CURSOR_SMOOTHING").empty() && value_of(defaults, "SFR_BODY_CURSOR_SMOOTHING").empty() &&
                sfr::format_launcher_settings(defaults).find("mouse_cursor_smoothing=game\n") != std::string::npos &&
                sfr::format_launcher_settings(defaults).find("body_cursor_smoothing=game\n") != std::string::npos,
            "the menu cursor starts as the game's own, for the mouse and for a body");
    const auto mouse = sfr::parse_launcher_settings("mouse_cursor_smoothing=20\n");
    require(mouse.mouse_cursor_smoothing == 20 && value_of(mouse, "SFR_MOUSE_CURSOR_SMOOTHING") == "20" &&
                sfr::format_launcher_settings(mouse).find("mouse_cursor_smoothing=20\n") != std::string::npos,
            "a chosen mouse smoothing survives a save and reaches the game");
    require(sfr::parse_launcher_settings("mouse_cursor_smoothing=0\n").mouse_cursor_smoothing == 0 &&
                value_of(sfr::parse_launcher_settings("mouse_cursor_smoothing=0\n"), "SFR_MOUSE_CURSOR_SMOOTHING") == "0",
            "0 is the cursor at the pointer");
    for (const char* bad : {"101", "-1", "soft"})
        require(sfr::parse_launcher_settings(std::string("mouse_cursor_smoothing=") + bad + "\n").mouse_cursor_smoothing == -1,
                "an out-of-range mouse smoothing keeps the game's own");
    require(sfr::parse_launcher_settings("mouse_cursor_smoothing=30\nmouse_cursor_smoothing=game\n").mouse_cursor_smoothing == -1,
            "game goes back to the game's own");
    const auto body = sfr::parse_launcher_settings("camera=kinect\nbody_cursor_smoothing=40\n");
    require(body.body_cursor_smoothing == 40 && value_of(body, "SFR_BODY_CURSOR_SMOOTHING") == "40" &&
                sfr::format_launcher_settings(body).find("body_cursor_smoothing=40\n") != std::string::npos,
            "a body's cursor smoothing survives a save and reaches the game with a camera");
    require(value_of(sfr::parse_launcher_settings("camera=off\nbody_cursor_smoothing=40\n"), "SFR_BODY_CURSOR_SMOOTHING").empty(),
            "no camera, no body cursor");
    require(sfr::parse_launcher_settings("body_cursor_smoothing=101\n").body_cursor_smoothing == -1,
            "an out-of-range body smoothing keeps the game's own");
}

void kinect_v2_view_settings() {
    const sfr::LauncherSettings defaults;
    require(defaults.kinect_v2_view == "ideal" && value_of(defaults, "SFR_KINECT_V2_DEPTH_VIEW").empty(),
            "the view only reaches the game with a Kinect v2 chosen");
    auto chosen = sfr::parse_launcher_settings("camera=kinect_v2\n");
    require(value_of(chosen, "SFR_KINECT_V2_DEPTH_VIEW") == "ideal" &&
                value_of(chosen, "SFR_KINECT_V2_DEPTH_DISTANCE") == "2.50" &&
                value_of(chosen, "SFR_KINECT_V2_DEPTH_HEIGHT") == "1.00" &&
                value_of(chosen, "SFR_KINECT_V2_DEPTH_FOLLOW") == "2.00" &&
                value_of(chosen, "SFR_KINECT_V2_DEPTH_DEADBAND") == "0.15" &&
                value_of(chosen, "SFR_KINECT_V2_SKELETON_DISTANCE").empty(),
            "Recompiled is the default and sends its default tuning");
    chosen = sfr::parse_launcher_settings("camera=kinect_v2\nkinect_v2_view=fit\n");
    require(value_of(chosen, "SFR_KINECT_V2_DEPTH_VIEW") == "fit" && value_of(chosen, "SFR_KINECT_V2_DEPTH_DISTANCE").empty(),
            "Simulated sends no Recompiled tuning");
    require(sfr::parse_launcher_settings("camera=kinect_v2\nkinect_v2_view=fit\n").kinect_v2_view == "fit" &&
                sfr::format_launcher_settings(chosen).find("kinect_v2_view=fit\n") != std::string::npos,
            "a saved Simulated stays Simulated under the new default");
    chosen = sfr::parse_launcher_settings(
        "camera=kinect_v2\nkinect_v2_view=ideal\nkinect_v2_distance=300\nkinect_v2_height=95\n"
        "kinect_v2_follow=35\nkinect_v2_deadband=0\n");
    require(value_of(chosen, "SFR_KINECT_V2_DEPTH_VIEW") == "ideal" &&
                value_of(chosen, "SFR_KINECT_V2_DEPTH_DISTANCE") == "3.00" &&
                value_of(chosen, "SFR_KINECT_V2_DEPTH_HEIGHT") == "0.95" &&
                value_of(chosen, "SFR_KINECT_V2_DEPTH_FOLLOW") == "3.50" &&
                value_of(chosen, "SFR_KINECT_V2_DEPTH_DEADBAND") == "0.00" &&
                value_of(chosen, "SFR_KINECT_V2_SKELETON_DISTANCE").empty(),
            "Recompiled's tuning reaches the game in metres and seconds");
    const std::string saved = sfr::format_launcher_settings(chosen);
    require(saved.find("kinect_v2_view=ideal\n") != std::string::npos &&
                saved.find("kinect_v2_skeleton_distance") == std::string::npos,
            "the view and its tuning survive a save");
    const auto old_kinect = sfr::parse_launcher_settings("camera=kinect\n");
    require(value_of(old_kinect, "SFR_KINECT_V2_DEPTH_VIEW") == "ideal" &&
                value_of(old_kinect, "SFR_KINECT_V2_DEPTH_DISTANCE") == "2.50",
            "the Xbox 360 choice sends the v2 view too, for a v2 standing in (an old camera=kinect)");
    require(value_of(sfr::parse_launcher_settings("camera=motion\n"), "SFR_KINECT_V2_DEPTH_VIEW").empty(),
            "the webcam sends no v2 view");
    const auto picture = sfr::parse_launcher_settings("camera=picture\n");
    require(picture.camera == "off" && value_of(picture, "SFR_CAMERA").empty(),
            "a saved Picture mode, no longer offered, reads as off");
    require(sfr::parse_launcher_settings("kinect_v2_view=player\n").kinect_v2_view == "ideal",
            "an unknown view keeps the default");
    require(sfr::parse_launcher_settings("kinect_v2_distance=9000\n").kinect_v2_distance == 250,
            "an out-of-range distance keeps the default");
    // The preview's choice: the same numbers the game is handed.
    const auto choice = sfr::launcher_kinect_depth_choice(chosen);
    require(choice.view == sfr::KinectDepthChoiceView::ideal && choice.distance == 3.0f && choice.height == 0.95f &&
                choice.follow == 3.5f && choice.deadband == 0.0f && choice.skeleton_distance == 0.0f,
            "the preview gets Recompiled's tuning in metres and seconds");
    require(sfr::launcher_kinect_depth_choice(sfr::LauncherSettings{}) == sfr::KinectDepthChoice{},
            "the launcher's defaults are the preview's");
    require(sfr::launcher_kinect_depth_choice(sfr::parse_launcher_settings("kinect_v2_view=fit\n")).view ==
                    sfr::KinectDepthChoiceView::fit &&
                sfr::launcher_kinect_depth_choice(sfr::parse_launcher_settings("kinect_v2_view=sensor\n")).view ==
                    sfr::KinectDepthChoiceView::sensor,
            "Simulated and Original");
}

void motion_trace_settings() {
    const sfr::LauncherSettings defaults;
    require(!defaults.motion_trace && sfr::format_launcher_settings(defaults).find("motion_trace=0\n") != std::string::npos,
            "the motion trace defaults to off");
    require(value_of(defaults, "SFR_CAMERA_RACE_TRACE").empty(), "with the trace off the game writes no trace");
    for (const char* camera : {"kinect", "motion"}) {
        const auto traced = sfr::parse_launcher_settings(sfr::format_launcher_settings(sfr::parse_launcher_settings(
            std::string("camera=") + camera + "\nmotion_trace=1\n")));
        require(traced.motion_trace && sfr::format_launcher_settings(traced).find("motion_trace=1\n") != std::string::npos,
                "the motion trace survives a save and a load");
        require(value_of(traced, "SFR_CAMERA_RACE_TRACE") == "1", "the motion trace reaches the game for a body camera");
    }
    for (const char* camera : {"off", "picture"}) {
        const auto pad = sfr::parse_launcher_settings(std::string("camera=") + camera + "\nmotion_trace=1\n");
        require(pad.motion_trace && value_of(pad, "SFR_CAMERA_RACE_TRACE").empty(),
                "without a Kinect or the motion camera there is nothing to trace, but the choice is kept");
    }
    for (const char* flag : {"0", "false", "invalid"})
        require(!sfr::parse_launcher_settings(std::string("camera=kinect\nmotion_trace=") + flag + "\n").motion_trace,
                "false or invalid trace flags keep the trace off");
}

void camera_debug_settings() {
    const sfr::LauncherSettings defaults;
    require(sfr::format_launcher_settings(defaults).find("camera_debug=0\n") != std::string::npos,
            "the skeleton debug window defaults to off");
    for (const char* flag : {"1", "true"}) {
        const auto enabled = sfr::parse_launcher_settings(std::string("camera=motion\ncamera_debug=") + flag + "\n");
        const auto saved = sfr::format_launcher_settings(enabled);
        require(saved.find("camera_debug=1\n") != std::string::npos,
                "the debug preference survives a save");
        require(sfr::format_launcher_settings(sfr::parse_launcher_settings(saved)) == saved,
                "the debug preference survives reloading");
    }
    for (const char* flag : {"0", "false", "invalid"}) {
        const auto disabled = sfr::parse_launcher_settings(std::string("camera_debug=") + flag + "\n");
        require(sfr::format_launcher_settings(disabled).find("camera_debug=0\n") != std::string::npos,
                "false or invalid debug flags keep debugging off");
    }
    for (const char* camera : {"off", "picture", "motion"}) {
        for (const char* flag : {"0", "1"}) {
            const auto settings = sfr::parse_launcher_settings(std::string("camera=") + camera + "\ncamera_debug=" + flag + "\n");
            std::string expected = "0";
#ifdef _WIN32
            if (settings.camera == "motion" && std::string(flag) == "1") expected = "1";
#endif
            require(value_of(settings, "SFR_CAMERA_DEBUG") == expected,
                    "debugging explicitly overrides the inherited environment and requires Windows motion mode plus opt-in");
        }
    }
}

void avatar_model_settings() {
    const auto defaults = sfr::parse_launcher_settings("volume=35\n");
    require(sfr::format_launcher_settings(defaults).find("avatar_model=\n") != std::string::npos,
            "older settings default to no avatar model");
    require(value_of(defaults, "SFR_AVATAR") == "0" && value_of(defaults, "SFR_AVATAR_MODEL").empty(),
            "no selected model disables the avatar and clears an inherited model");

    const std::u8string model = u8"C:/遊戲/My Avatars/騎士 = 1.vrm";
    const std::string model_utf8(model.begin(), model.end());
    const auto selected = sfr::parse_launcher_settings("avatar_model=" + model_utf8 + "\n");
    const auto saved = sfr::format_launcher_settings(selected);
    require(saved.find("avatar_model=" + model_utf8 + "\n") != std::string::npos,
            "the selected Unicode model path with spaces is serialized as UTF-8");
    const auto reloaded = sfr::parse_launcher_settings(saved);
    require(value_of(reloaded, "SFR_AVATAR_MODEL") == model_utf8 && value_of(reloaded, "SFR_AVATAR") == "1",
            "the selected model survives a round trip and enables the avatar at launch");
    const auto cleared = sfr::parse_launcher_settings(saved + "avatar_model=\n");
    require(value_of(cleared, "SFR_AVATAR_MODEL").empty() && value_of(cleared, "SFR_AVATAR") == "0",
            "clearing a previously selected model overrides a stale inherited environment");
    // Issue #132: the models added are kept, so another can be chosen later.
    require(reloaded.avatar_models.size() == 1 && reloaded.avatar_models[0] == selected.avatar_model,
            "a model chosen before the list existed becomes its first entry");
    auto several = reloaded;
    several.avatar_models.push_back("D:/avatars/second.glb");
    several.avatar_model = "D:/avatars/second.glb";
    const auto both = sfr::parse_launcher_settings(sfr::format_launcher_settings(several));
    require(both.avatar_models.size() == 2 && both.avatar_models[1] == "D:/avatars/second.glb" &&
            value_of(both, "SFR_AVATAR_MODEL") == "D:/avatars/second.glb",
            "every added model is kept, and the chosen one is used");
    auto none = both;
    none.avatar_model.clear();
    const auto kept = sfr::parse_launcher_settings(sfr::format_launcher_settings(none));
    require(kept.avatar_models.size() == 2 && value_of(kept, "SFR_AVATAR") == "0",
            "choosing no model keeps the list and disables the avatar");
    // Issue #324: each model carries its own body, and switching the model
    // switches the body the game is given.
    require(value_of(both, "SFR_AVATAR_BODY") == "1" && value_of(defaults, "SFR_AVATAR_BODY").empty(),
            "a model is male until marked female; no model gives no body");
    auto mixed = both;
    mixed.avatar_female_models.push_back("D:/avatars/second.glb");
    const auto female = sfr::parse_launcher_settings(sfr::format_launcher_settings(mixed));
    require(female.avatar_female_models.size() == 1 && value_of(female, "SFR_AVATAR_BODY") == "2",
            "a model marked female survives a round trip and makes the Avatar female");
    auto first = female;
    first.avatar_model = first.avatar_models[0];
    require(value_of(first, "SFR_AVATAR_BODY") == "1", "choosing the other model makes the Avatar male again");
    require(value_of(kept, "SFR_AVATAR_BODY").empty(), "no model chosen gives no body");
    const auto missing = sfr::parse_launcher_settings("avatar_model=Z:/missing/avatar.glb\n");
    require(value_of(missing, "SFR_AVATAR_MODEL") == "Z:/missing/avatar.glb",
            "an unavailable model stays selected so it can be reported instead of silently discarded");
}

void display_mode_defaults_to_borderless() {
    require(sfr::LauncherSettings{}.fullscreen, "Borderless is the default display mode");
    require(sfr::parse_launcher_settings("").fullscreen, "a missing fullscreen key is Borderless");
    require(sfr::parse_launcher_settings("window_width=1280\n").fullscreen, "other keys leave Borderless alone");
    require(!sfr::parse_launcher_settings("fullscreen=0\n").fullscreen, "an explicit 0 is Windowed");
    require(sfr::parse_launcher_settings("fullscreen=1\n").fullscreen, "an explicit 1 is Borderless");
    sfr::LauncherSettings windowed;
    windowed.fullscreen = false;
    require(!sfr::parse_launcher_settings(sfr::format_launcher_settings(windowed)).fullscreen,
            "Windowed survives a round trip");
}

void malformed_values_keep_defaults() {
    const auto read = sfr::parse_launcher_settings(
        "window_width=12\nwindow_height=abc\nvolume=101\nfullscreen=maybe\nrace_render_every=9\n"
        "unknown=1\n# vsync=1\nno equals sign\n  audio = 0  \r\ncamera=webcam\n");
    const sfr::LauncherSettings defaults;
    require(read.camera == defaults.camera, "an unknown camera choice keeps the default");
    require(sfr::parse_launcher_settings("camera=kinect\n").camera == "kinect", "a real Kinect is a camera choice");
    require(sfr::parse_launcher_settings("camera=kinect_v2\n").camera == "kinect_v2", "a Kinect v2 is a camera choice of its own");
    require(sfr::parse_launcher_settings("camera=Kinect_v3\n").camera == defaults.camera, "another Kinect name keeps the default");
    for (const char* choice : {"kinect", "kinect_v2"}) {
        sfr::LauncherSettings chosen;
        chosen.camera = choice;
        require(sfr::parse_launcher_settings(sfr::format_launcher_settings(chosen)).camera == choice,
                "a Kinect choice survives saving and reading");
    }
    {
        sfr::LauncherSettings v1, v2, none;
        v1.camera = "kinect";
        v2.camera = "kinect_v2";
        require(value_of(v1, "SFR_CAMERA") == "kinect" && value_of(v1, "SFR_KINECT_MODEL") == "1",
                "the Xbox 360 Kinect reaches the game as the Kinect with model 1");
        require(value_of(v2, "SFR_CAMERA") == "kinect" && value_of(v2, "SFR_KINECT_MODEL") == "2",
                "the Kinect v2 reaches the game as the Kinect with model 2");
        require(value_of(none, "SFR_KINECT_MODEL").empty(), "no Kinect chosen leaves the model alone");
        none.camera = "motion";
        require(value_of(none, "SFR_CAMERA") == "motion" && value_of(none, "SFR_KINECT_MODEL").empty(),
                "the webcam choices do not name a Kinect model");
    }
    require(sfr::parse_launcher_settings("camera_device=" + std::string(200, 'x') + "\n").camera_device == defaults.camera_device,
            "a name longer than any camera has keeps the default");
    require(read.window_width == defaults.window_width && read.window_height == defaults.window_height,
            "out-of-range or non-numeric sizes keep the default");
    require(read.volume == defaults.volume && read.fullscreen == defaults.fullscreen &&
            read.race_render_every == defaults.race_render_every, "invalid values keep the default");
    require(read.vsync == defaults.vsync, "comments are not settings");
    require(!read.audio, "surrounding spaces and CR are ignored");
}

void environment_follows_settings() {
    sfr::LauncherSettings settings;
    require(value_of(settings, "SFR_FRAME_LIMIT") == "60", "the game is capped at 60 fps");
    require(value_of(settings, "SFR_PARALLEL_WORKER") == "all", "every guest thread in parallel by default");
    require(value_of(sfr::parse_launcher_settings("parallel=0\n"), "SFR_PARALLEL_WORKER") == "all",
            "an old parallel=0 no longer runs the game on one permit, where it stopped at start");
    require(value_of(settings, "SFR_SKIP_MOVIES").empty(), "movies play by default");
    require(value_of(settings, "SFR_GRAPHICS") == "vulkan", "Vulkan by default");
    require(value_of(settings, "SFR_CAMERA").empty(), "the camera is left alone by default");
    require(value_of(settings, "SFR_PROFILE") == "1", "the player is signed in so the game saves");
    require(value_of(settings, "SFR_GPU_PIPELINE") == "1", "the graphics card works a frame behind by default");
    {
        sfr::LauncherSettings touch;
        touch.touch_controls = false;
        touch.tilt = false;
        touch.tilt_lean = true;
        touch.language = "zh-TW";
        const auto parsed = sfr::parse_launcher_settings(sfr::format_launcher_settings(touch));
        require(!parsed.touch_controls && !parsed.tilt && parsed.tilt_lean, "the touch settings survive a save");
        require(!sfr::LauncherSettings{}.tilt_lean, "tilt to lean is off by default");
        require(!sfr::parse_launcher_settings("tilt=1\n").tilt_lean, "an older settings file leaves tilt to lean off");
        require(parsed.language == "zh-TW", "the launcher language survives a save");
        // Issue #443: each touch control hidden or without its name, kept as
        // lists of names; none by default, so an older file plays as before.
        require(sfr::LauncherSettings{}.touch_hidden == 0 && sfr::LauncherSettings{}.touch_unnamed == 0 &&
                    sfr::parse_launcher_settings("touch_labels=0\n").touch_hidden == 0,
                "every touch control is shown and named by default");
        sfr::LauncherSettings chosen;
        chosen.touch_hidden = sfr::touch_options::parse("ls,lt");
        chosen.touch_unnamed = sfr::touch_options::parse("a,start");
        const std::string saved = sfr::format_launcher_settings(chosen);
        require(saved.find("touch_hidden=ls,lt\n") != std::string::npos &&
                    saved.find("touch_unnamed=a,start\n") != std::string::npos,
                "the touch controls are saved as names");
        const auto again = sfr::parse_launcher_settings(saved);
        require(again.touch_hidden == chosen.touch_hidden && again.touch_unnamed == chosen.touch_unnamed,
                "and survive a save");
        require(sfr::parse_launcher_settings("touch_hidden=LS, rs ,nonsense\n").touch_hidden ==
                    sfr::touch_options::parse("ls,rs"),
                "a hand-edited list keeps the names it knows");
        // Issue #443's layout editor: each moved or resized control, by name;
        // none by default.
        require(sfr::LauncherSettings{}.touch_layout.empty() &&
                    sfr::format_launcher_settings(sfr::LauncherSettings{}).find("touch_layout=\n") != std::string::npos,
                "the default layout saves an empty list");
        sfr::LauncherSettings placed;
        placed.touch_layout = sfr::touch_layout::parse("ls:l0.320,0.550,1.40;a:r0.276,0.820,0.80");
        const std::string placed_saved = sfr::format_launcher_settings(placed);
        require(placed_saved.find("touch_layout=ls:l0.320,0.550,1.40;a:r0.276,0.820,0.80\n") != std::string::npos,
                "the layout is saved by name");
        require(sfr::parse_launcher_settings(placed_saved).touch_layout == placed.touch_layout, "and survives a save");
#if defined(__ANDROID__) || defined(SFR_IOS)
        require(value_of(chosen, "SFR_TOUCH_HIDDEN") == "ls,lt" && value_of(chosen, "SFR_TOUCH_UNNAMED") == "a,start" &&
                    value_of(sfr::LauncherSettings{}, "SFR_TOUCH_HIDDEN").empty(),
                "the lists reach the game; none leaves the variables unset");
        require(value_of(placed, "SFR_TOUCH_LAYOUT") == "ls:l0.320,0.550,1.40;a:r0.276,0.820,0.80" &&
                    value_of(sfr::LauncherSettings{}, "SFR_TOUCH_LAYOUT").empty(),
                "the layout reaches the game; the default leaves the variable unset");
#else
        require(!exports(chosen, "SFR_TOUCH_HIDDEN") && !exports(chosen, "SFR_TOUCH_UNNAMED") &&
                    !exports(placed, "SFR_TOUCH_LAYOUT"),
                "a desktop has no touch controls to choose");
#endif
        require(sfr::parse_launcher_settings("language=klingon\n").language == "auto", "an unknown language is the system's");
    }
    {
        // Controls: the first player has the keyboard behind their pad and
        // the second waits for one to be plugged in, which is what this did
        // before any of it could be changed.
        require(value_of(settings, "SFR_PLAYER1_INPUT") == "both" &&
                value_of(settings, "SFR_PLAYER2_INPUT") == "gamepad", "the devices each player starts with");
        require(value_of(settings, "SFR_PLAYER1_KEYS").empty() && value_of(settings, "SFR_PLAYER2_PAD").empty(),
                "and no bindings, so the game uses its own");
        sfr::LauncherSettings controls;
        controls.player2_device = "keyboard";
        controls.player2_keys = "a=G,b=H";
        controls.player1_pad = "a=b,b=a";
        controls.player1_gamepad = "PlayStation controller";
        controls.player2_gamepad = "Controller 2";
        const auto parsed = sfr::parse_launcher_settings(sfr::format_launcher_settings(controls));
        require(parsed.player2_device == "keyboard" && parsed.player2_keys == "a=G,b=H" &&
                parsed.player1_pad == "a=b,b=a", "the controls survive a save");
        require(value_of(controls, "SFR_PLAYER2_KEYS") == "a=G,b=H", "and reach the game");
        require(parsed.player1_gamepad == controls.player1_gamepad && parsed.player2_gamepad == controls.player2_gamepad,
                "each controller choice survives a save");
        require(value_of(controls, "SFR_PLAYER1_GAMEPAD") == controls.player1_gamepad &&
                value_of(controls, "SFR_PLAYER2_GAMEPAD") == controls.player2_gamepad,
                "each controller choice reaches the game");
        require(sfr::parse_launcher_settings("player2_device=mouse\n").player2_device == "gamepad",
                "a device nobody has is ignored");
    }
    {
        // Online play: the room password is kept and reaches the game only
        // while online is on.
        sfr::LauncherSettings online;
        online.online_server = "rider.example:47800";
        online.online_name = "Rider";
        online.online_password = "ride \xc3\xb6n";
        require(value_of(online, "SFR_LIVE_PASSWORD").empty() && value_of(online, "SFR_LIVE_SERVER").empty(),
                "nothing online while it is off");
        online.online = true;
        const auto parsed = sfr::parse_launcher_settings(sfr::format_launcher_settings(online));
        require(parsed.online && parsed.online_password == online.online_password && parsed.online_name == "Rider" &&
                    parsed.online_server == online.online_server,
                "the online settings survive a save");
        require(value_of(online, "SFR_LIVE_PASSWORD") == online.online_password &&
                    value_of(online, "SFR_LIVE_SERVER") == online.online_server,
                "joining: the server and its password reach the game");
        online.online_host = true;
        require(value_of(online, "SFR_LIVE_PASSWORD") == online.online_password && value_of(online, "SFR_LIVE_HOST") == "1",
                "hosting: the password the others need");
        require(sfr::parse_launcher_settings("online_password=" + std::string(sfr::online_password_limit + 1, 'x') + "\n")
                    .online_password.empty(),
                "a password past the limit is not taken");
    }
    require(value_of(settings, "SFR_FULLSCREEN") == "1" && value_of(settings, "SFR_WINDOW_WIDTH") == "1280",
            "borderless by default, with the 1280x720 window size kept for Windowed");
    settings.fullscreen = false;
    require(value_of(settings, "SFR_FULLSCREEN") == "0", "Windowed turns the full screen switch off");
    settings.fullscreen = true;
    settings.window_width = 3440;
    settings.window_height = 1440;
    settings.skip_movies = true;
    settings.audio = false;
    settings.vulkan = true;
    require(value_of(settings, "SFR_GRAPHICS") == "vulkan", "the Vulkan setting selects Vulkan");
    settings.vulkan = false;
    require(value_of(settings, "SFR_GRAPHICS") == "d3d12", "the D3D12 choice is explicit");
#ifdef _WIN32
    // Direct3D 11 (experimental, Issue #359) wins over the legacy key, and is saved.
    settings.d3d11 = true;
    require(value_of(settings, "SFR_GRAPHICS") == "d3d11", "the D3D11 choice selects D3D11");
    require(sfr::parse_launcher_settings(sfr::format_launcher_settings(settings)).d3d11, "the D3D11 choice is saved");
    settings.d3d11 = false;
#endif
    require(value_of(settings, "SFR_FULLSCREEN") == "1" && value_of(settings, "SFR_PARALLEL_WORKER") == "all" &&
            value_of(settings, "SFR_WINDOW_HEIGHT") == "1440" && value_of(settings, "SFR_SKIP_MOVIES") == "1" &&
            value_of(settings, "SFR_AUDIO") == "0", "the environment carries the player's choices");
    settings.image_directory = "C:/a";
    settings.asset_directory = "C:/b";
    const auto arguments = sfr::game_arguments(settings);
    require(arguments.size() == 3 && arguments[2] == L"--game-region=ntsc-us", "the region follows the directories");
}

void directories_are_found_and_checked() {
    const auto root = std::filesystem::temp_directory_path() / "sfr_launcher_settings_test";
    std::filesystem::remove_all(root);
    const auto launcher = root / "out" / "build" / "host";
    std::filesystem::create_directories(launcher);
    require(!sfr::is_image_directory(root / "out/recomp/image-loader"), "a missing directory is not an image");
    require(sfr::default_image_directory(launcher) == launcher / "game/image", "nothing found falls back to game/image");
    std::filesystem::create_directories(root / "out/recomp/image-loader");
    std::ofstream(root / "out/recomp/image-loader/image.bin") << 'x';
    require(!sfr::is_image_directory(root / "out/recomp/image-loader"), "an image without complete.txt is incomplete");
    std::ofstream(root / "out/recomp/image-loader/complete.txt") << 'x';
    require(sfr::default_image_directory(launcher) == root / "out/recomp/image-loader", "a checkout above is found");
    std::filesystem::create_directories(root / "private/assets");
    std::ofstream(root / "private/assets/default.xex") << 'x';
    require(sfr::default_asset_directory(launcher) == root / "private/assets", "checkout assets are found");
    std::filesystem::create_directories(launcher / "game/assets");
    std::ofstream(launcher / "game/assets/default.xex") << 'x';
    require(sfr::default_asset_directory(launcher) == launcher / "game/assets", "installed files come first");

    require(sfr::find_runtime_root(launcher).empty(), "no checkout, no runtime root");
    std::filesystem::create_directories(root / "tools/XenosRecomp/XenosRecomp");
    std::ofstream(root / "tools/XenosRecomp/XenosRecomp/shader_common.h") << 'x';
    require(sfr::find_runtime_root(launcher).empty(), "the shader translator is needed too");
    std::filesystem::create_directories(root / "out/tools/shader-translator");
    std::ofstream(root / "out/tools/shader-translator/shader_translate.exe") << 'x';
    require(sfr::find_runtime_root(launcher) == root, "the checkout above the launcher is the runtime root");

    // An extracted release can live under a development checkout. Its own
    // shader pack must win over an unrelated ancestor's cache and tools.
    std::ofstream(launcher / "shaders.pack") << "bundled pack";
    require(sfr::find_runtime_root(launcher).empty(),
            "a bundled shader pack keeps the release independent of an ancestor checkout");
    std::filesystem::remove(launcher / "shaders.pack");
    require(sfr::find_runtime_root(launcher) == root, "unbundled development builds still find the checkout");

    const auto file = root / "settings.ini";
    sfr::LauncherSettings settings;
    settings.volume = 7;
    require(sfr::save_launcher_settings(file, settings), "settings save");
    settings.volume = 8;
    require(sfr::save_launcher_settings(file, settings), "settings save over an existing file");
    require(sfr::load_launcher_settings(file).volume == 8, "saved settings load");
    settings.avatar_model = std::filesystem::path(u8"models/騎士 1.vrm");
    require(sfr::save_launcher_settings(file, settings), "relative avatar settings save");
    const auto avatar_settings = sfr::load_launcher_settings(file);
    require(avatar_settings.avatar_model == root / settings.avatar_model,
            "a loaded relative model is anchored to settings.ini, not the process working directory");
    const auto absolute_avatar = (root / settings.avatar_model).lexically_normal().u8string();
    require(value_of(avatar_settings, "SFR_AVATAR_MODEL") == std::string(absolute_avatar.begin(), absolute_avatar.end()),
            "loaded relative model reaches the game as an absolute path");
    std::filesystem::create_directories(root / "models");
    std::ofstream(root / settings.avatar_model) << "model";
    {
        struct RestoreDirectory {
            std::filesystem::path previous = std::filesystem::current_path();
            ~RestoreDirectory() { std::filesystem::current_path(previous); }
        } restore;
        std::filesystem::current_path(launcher);
        require(!std::filesystem::is_regular_file(settings.avatar_model), "the model is not in the process working directory");
        const auto resolved = sfr::resolved_avatar_model(settings, root);
        require(std::filesystem::is_regular_file(resolved) && resolved == root / settings.avatar_model,
                "the UI validates a typed relative path against the launcher directory");
        require(value_of(settings, "SFR_AVATAR_MODEL", root) == std::string(absolute_avatar.begin(), absolute_avatar.end()),
                "a typed relative model launches from the same absolute path the UI validates");
        settings.avatar_model = resolved;
        require(sfr::resolved_avatar_model(settings, launcher) == resolved, "absolute model selections are unchanged");
        settings.avatar_model.clear();
        require(sfr::resolved_avatar_model(settings, root).empty() && value_of(settings, "SFR_AVATAR_MODEL", root).empty(),
                "clearing the model never resolves to the launcher directory itself");
    }
    require(sfr::load_launcher_settings(root / "missing.ini").volume == 100, "a missing file gives the defaults");
    std::filesystem::remove_all(root);
}
}

int main() {
    try {
        settings_round_trip();
        game_language_settings();
        voice_language_settings();
        graphics_backend_settings();
        kinect_tuning_settings();
        runtime_render_scale();
        rendering_resolution_settings();
        window_size_defaults_to_the_desktop();
        custom_window_size();
        aspect_settings();
        camera_debug_settings();
        motion_trace_settings();
        menu_steady_settings();
        menu_cursor_settings();
        screenshot_settings();
        kinect_v2_view_settings();
        save_directory_settings();
        title_stats_settings();
        hide_kinect_ui_settings();
        button_prompt_settings();
        race_frameskip_settings();
        test_option_table();
        test_option_settings();
        linux_video_driver_choice();
        avatar_model_settings();
        malformed_values_keep_defaults();
        display_mode_defaults_to_borderless();
        environment_follows_settings();
        directories_are_found_and_checked();
        std::cout << "Launcher settings checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
