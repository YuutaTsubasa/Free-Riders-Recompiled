#pragma once
#include "kinect_ideal_diagram.h"
#include "touch_layout.h"
#include "touch_options.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace sfr {
// What the launcher asks of the player before the game starts, kept in
// settings.ini next to the launcher. The game reads all of it at startup
// (environment variables and arguments), so it is fixed for a run.
struct LauncherSettings;
// The menu cursor steadying the chosen camera uses (menu_steady_radius or
// menu_steady_radius_v2).
uint32_t& menu_steady_for(LauncherSettings& settings);
uint32_t menu_steady_for(const LauncherSettings& settings);

struct LauncherSettings {
    // 0 = not chosen yet: the launcher fills in the desktop size
    // (apply_default_window_size); the game falls back to 1280x720 without it.
    uint32_t window_width = 0, window_height = 0;
    // The rendering resolution as a percent of the output (window, or the
    // display in full screen) height: 100 draws as many lines as are shown.
    // 0 is Original, the game's own 720 lines whatever the output, which is
    // what every earlier version drew and stays the default: a higher one
    // costs a handheld or a phone its frame rate. The game gets it as
    // SFR_RENDER_SCALE, a percent of its 720 lines (internal_resolution). The
    // old render_scale key (a percent of 1280x720) is converted.
    uint32_t resolution_scale = 0;
    // Not saved: the desktop size the launcher sees (0 = unknown), which full
    // screen shows the game at.
    uint32_t display_width = 0, display_height = 0;
    bool fullscreen = true;  // Borderless; false is Windowed
    // Auto follows the window/display shape; 16:9 keeps the original picture.
    // Neither changes the selected output resolution. Alignment affects the
    // race HUD in Auto and is ignored with 16:9.
#ifdef __ANDROID__
    // A phone is about 20:9: Auto would draw a quarter more, so phones keep
    // the original picture unless asked. (The touch controls keep their
    // shape in Auto too, Issue #443; they were stretched before.)
    std::string aspect_ratio = "16:9";
#else
    std::string aspect_ratio = "auto";  // "auto" or "16:9"
#endif
    std::string ui_align = "edge";      // "edge" or "center"
    bool vsync = false;
    // SFR_PRESENT_FILTER: scale the rendered picture to the window with the
    // nearest pixel instead of smoothing it (Issue #301).
    bool sharp_scaling = false;
    // SFR_INTERP_PRESENT: in a race on a display faster than 61 Hz, images
    // blended between two game frames are shown in between them
    // (docs/frame-interpolation.md). Off by default for now.
    bool smooth_motion = false;
    // Quality options (knuckleslee's, PR #467). The defaults keep the game's
    // own look: SFR_ANISOTROPY, anisotropic filtering of 2, 4, 8 or 16 forced
    // on the game's smoothly filtered textures (0 off); SFR_SHADOW_SCALE, the
    // shadow maps at 1, 2 or 4 times their own size (0 follows Render Size);
    // SFR_MOTION_BLUR, the radial blur of a race at speed.
    uint32_t anisotropy = 0;
    uint32_t shadow_scale = 0;
    bool motion_blur = true;
    bool audio = true;
    uint32_t volume = 100;           // percent
    bool skip_movies = false;
    bool skip_logos = false;         // SFR_SKIP_LOGOS: the startup SEGA/Sonic Team/rating screens
    // SFR_SUPER_SONIC_STAY_ON_BOARD: with the Chaos Emeralds, a kick dash does
    // not turn Super Sonic into the flying form (super_sonic_board.h, Issue #379).
    bool super_sonic_stay_on_board = false;
    // SFR_SUPER_SONIC_ALL_TYPES: with stay_on_board as well, a player's Super
    // Sonic on his board has the speed, fly and power types (Issue #393).
    bool super_sonic_all_types = false;
    // SFR_CPU_DIFFICULTY: how fast the computer racers ride in a Free Race,
    // "newbie", "easy", "normal" (the original) or "hard" (cpu_difficulty.h,
    // Issue #420).
    std::string cpu_difficulty = "normal";
    // SFR_PLAIN_RACE_LOADING: the loading screen before a race is black with
    // only "Now Loading" in its corner, without Omochao's practice (Issue #365).
    bool plain_race_loading = false;
    bool vertex_cache = true;        // SFR_VERTEX_CACHE
    bool gpu_pipeline = true;        // SFR_GPU_PIPELINE
    uint32_t race_render_every = 1;  // SFR_RENDER_EVERY
    // Frame skipping in a race that falls behind (race_frame_clock.h): "auto"
    // skips drawing only while undrawn frames are short enough to catch up
    // (SFR_RACE_FRAMESKIP=1); "always" also when they are not, if they are
    // well shorter than drawn ones (=2, Issue #177); "off" draws every frame (=0).
    std::string race_frameskip = "auto";
    bool title_stats = true;         // SFR_TITLE_STATS: frame rate and more in the game window's title
    bool fps_overlay = false;        // SFR_FPS_OVERLAY: a frame-rate counter drawn in the game (fps_readout.h)
    // SFR_ACHIEVEMENT_NOTIFICATIONS: the "Achievement unlocked" notification
    // in the game (achievement_overlay.h, Issue #288).
    bool achievement_notifications = true;
    // SFR_FPS_OVERLAY_INSET: how far in from the corner the counter sits, in
    // percent of the picture's height; a phone's rounded corners cut it off
    // in the corner itself (Issue #236).
#if defined(__ANDROID__) || defined(SFR_IOS)
    uint32_t fps_inset = 3;
#else
    uint32_t fps_inset = 0;
#endif
    bool ui_sounds = true;           // the launcher's own sounds
    // Linux: the launcher keeps an entry for itself in the desktop's
    // application menu (linux_desktop_entry.h, Issue #365); off removes it.
    bool application_menu = true;
    // The launcher asks GitHub at most once an hour whether a newer release
    // is out and then shows "Version X is available" (update_check.h, Issue #365). Off
    // asks nothing. The last answer is kept here (not settings the player
    // chooses): when it was asked (Unix seconds), the newest version and the
    // address of its file for this platform.
    bool check_updates = true;
    int64_t update_checked_at = 0;
    std::string update_version, update_url;
    bool vulkan = true;             // legacy settings key; selects Vulkan or D3D12
    bool d3d11 = false;             // Direct3D 11 (experimental, Windows, Issue #359), over `vulkan`
    bool touch_controls = true;      // SFR_TOUCH_CONTROLS (Android, iOS)
    bool touch_labels = true;        // SFR_TOUCH_LABELS: the buttons' names on them (Issue #236)
    // Issue #443 (touch_options.h): the touch controls that are hidden, and
    // those drawn without their names, as masks of TouchControls' circles;
    // in settings.ini and to the game (SFR_TOUCH_HIDDEN, SFR_TOUCH_UNNAMED)
    // as lists of names, "ls,lt". None by default: every control shown and
    // named. touch_labels off still hides every name.
    uint32_t touch_hidden = 0, touch_unnamed = 0;
    // Issue #443 (touch_layout.h): where the player put each touch control
    // and how big it is, from the layout editor; in settings.ini and to the
    // game (SFR_TOUCH_LAYOUT) as "ls:l0.320,0.550,1.40;...". Empty is the
    // default layout.
    TouchLayout touch_layout{};
    bool tilt = true;                // SFR_TILT: tilt to steer (Android, iOS)
    bool tilt_lean = false;          // SFR_TILT_LEAN: "Tilt to kick", a forward tip kicks (Android, iOS; Issue #247; key kept from "Tilt to lean")
    // Where the Kinect player's body comes from, and whether the camera
    // picture the title shows is a real one. "pad" is the emulated player the
    // gamepad drives; "camera" tracks a real body with a webcam, which cannot
    // share the pad's sticks, so the two are one choice. "picture" keeps the
    // pad in charge and only gives the title a camera image; the launcher no
    // longer offers it, and a saved "picture" reads as "off".
    // "kinect" is a real Xbox 360 Kinect tracking the players, as on the
    // console (a Kinect v2 stands in when no v1 opens); "kinect_v2" is a
    // Kinect v2 for Xbox One only.
    std::string camera = "off";      // "off", "motion", "kinect" or "kinect_v2"
    // Which of the host's cameras, by the name it lists (SFR_CAMERA_DEVICE).
    // A name and not a number, because the list changes: a phone camera or a
    // capture card comes and goes, and the number then means another camera.
    std::string camera_device;
    // Some cameras hand over a mirrored picture (phone-as-webcam apps
    // usually do). Nothing in a picture of a person says which it is, so
    // it is a setting: with it wrong, left and right are the wrong way
    // round and the cursor runs off the side of the screen.
    bool camera_mirror = false;   // SFR_CAMERA_MIRROR
    // A real Kinect has no tuning here any more: the game smooths its
    // skeletons once as the title asks (an old kinect_smooth key is ignored),
    // and its own depth detectors decide lean and crouch.
    // The menu cursor's steadying (pose_stability.h), webcam and Kinect: the
    // circle a hand held still may wander in without moving the cursor, in
    // millimetres; 0 turns it off. SFR_MENU_STEADY_RADIUS and
    // SFR_MENU_HAND_STEADY. Each choice keeps its own: the webcam and the
    // Xbox 360 Kinect start at 8 mm, a Kinect v2 (steadier) starts off.
    uint32_t menu_steady_radius = 8;     // webcam, Kinect (Xbox 360)
    uint32_t menu_steady_radius_v2 = 0;  // Kinect v2
    // The menu cursor under a mouse or finger (menu_cursor.h; knuckleslee's
    // CORE_MOUSE_SMOOTHING, PR #467): -1 (the default) the game's own easing,
    // as before; 0..100 the cursor at the pointer, its drawn orb eased after
    // it by that much (0 none). SFR_MOUSE_CURSOR_SMOOTHING.
    int32_t mouse_cursor_smoothing = -1;
    // The same under a body, webcam or Kinect (his CORE_KINECT_SMOOTHING and
    // CORE_KINECT_FILTER in one): -1 the game's own cursor; 0..100 the
    // cursor at the point the game takes from the hand's joints, eased by
    // that much. SFR_BODY_CURSOR_SMOOTHING.
    int32_t body_cursor_smoothing = -1;
    // How a Kinect v2's depth becomes the v1's (SFR_KINECT_V2_DEPTH_VIEW):
    // "ideal" (Recompiled, the launcher's default: a virtual level v1 that
    // follows the players), "fit" (Simulated, the v2's whole view fitted into
    // the v1's) or "sensor" (Original, the v2's own view). The game itself,
    // without the variable, still makes fit (KinectDepthSettings); only the
    // launcher's default is Recompiled. Recompiled's own tuning, in centimetres
    // (follow in tenths of a second): how far in front of the players the
    // virtual camera stands, how high above the floor, how slowly it follows,
    // the dead band it ignores.
    std::string kinect_v2_view = "ideal";
    uint32_t kinect_v2_distance = 250;         // 100..400
    uint32_t kinect_v2_height = 100;           // 20..200
    uint32_t kinect_v2_follow = 20;            // 2..200
    uint32_t kinect_v2_deadband = 15;          // 0..100
    // Voice commands through the host's speech recognizer and the default
    // microphone (a Kinect's array, made the default, is heard), in English
    // or Traditional Chinese; the pad's buttons still say them too.
    bool voice = false;  // SFR_VOICE
    // Hide the Kinect's player figure, sensor icon and microphone bar
    // (Issue #274; SFR_HIDE_KINECT_UI, game_patches.cpp). Only without a
    // camera: with one they are shown whatever this says. The microphone bar
    // stays with voice commands on.
    bool hide_kinect_ui = true;
    // Button prompts (Issue #284, SFR_BUTTON_PROMPTS, control_prompts.h): the
    // button to press drawn under the game's pose pictures, for a player on
    // a controller, the keyboard or the touch controls (never a Kinect or
    // camera player).
    bool button_prompts = true;
    // Windows motion mode: show the skeleton submitted to the game in a
    // separate window, without a camera image (SFR_CAMERA_DEBUG).
    bool camera_debug = false;
    // The motion trace (motion_trace.h): numbers in game.log about what a
    // Kinect or a webcam player did and what the game made of it, for a bug
    // report. No images. Only with a Kinect or the motion camera chosen.
    bool motion_trace = false;  // SFR_CAMERA_RACE_TRACE=1
    // Optional shared local-player Avatar model. Empty keeps the custom avatar disabled.
    std::filesystem::path avatar_model;
    // The models added on the Avatar page, so another can be chosen without
    // browsing again (Issue #132). The game shows one avatar, avatar_model;
    // it is one of these, or none. At most max_avatar_models.
    std::vector<std::filesystem::path> avatar_models;
    static constexpr size_t max_avatar_models = 32;
    // The models of the list that are female (Issue #324). The game picks
    // the Avatar's body, gear and board by it (SFR_AVATAR_BODY), not by the
    // model file, so each model carries its own; the rest are male.
    std::vector<std::filesystem::path> avatar_female_models;
    // Controls (input_bindings.h). The devices each player uses, and how
    // their keys and pad buttons are arranged, as "a=Z,b=X,..." lines. An
    // empty line means the defaults, so a settings file written before any
    // of this existed plays exactly as it did.
    std::string player1_device = "both";     // "both", "gamepad" or "keyboard"
    std::string player2_device = "gamepad";  // "gamepad", "keyboard" or "off"
    std::string player1_keys, player1_pad, player2_keys, player2_pad;
    // How a pad swims in a race (nui_race.h RaceSwim, SFR_PAD_SWIMMING):
    // "no_kinect_patch" (a stroke as X goes down, faster the longer it is
    // held) or "original" (a stroke every frame X is held, as before 0.10.84).
    std::string pad_swimming = "no_kinect_patch";
    // Which controller each player uses, by the name the host lists it under
    // (pad_devices.h). SDL device indices can change when a pad is plugged in.
    // Empty means whichever one the host offers first.
    std::string player1_gamepad, player2_gamepad;
    std::string language = "auto";   // the launcher's: "auto" (the system's), "en" or "zh-TW"
    std::string game_language = "auto"; // independent disc language; game_language.h
    std::string voice_language = "auto"; // "en" or "ja" voices apart from the text; voice_language.h
    std::filesystem::path image_directory, asset_directory;
    // Where the game keeps its saves (SFR_SAVE_DIRECTORY): empty is save/
    // beside the launcher; a relative path is from the launcher too.
    std::filesystem::path save_directory;
    // Screenshots (screenshot.h; knuckleslee's, PR #467): the key that takes
    // one (a Windows virtual-key number, input_bindings.h; 0 none), the
    // pad's Share / Capture button where the game can read it (not Windows,
    // where XInput has none), the folder (empty: Free Riders Recompiled in
    // the user's Pictures; a relative path is from the launcher) and "png" or
    // "jpeg". SFR_SCREENSHOT_KEY, _PAD, _DIR and _FORMAT. Not on phones,
    // whose own screenshot is a button press away.
    int32_t screenshot_key = 0x7B;  // F12
    bool screenshot_pad = true;
    std::filesystem::path screenshot_directory;
    std::string screenshot_format = "png";
    // Photo mode (photo_mode.h; knuckleslee's, PR #467): F9 in a paused
    // one-player race opens a free camera (SFR_PHOTO_MODE). Off by default,
    // and not on phones, which have no key for it.
    bool photo_mode = false;
    // Online play through this project's own server (live_service.h): this
    // device hosts it (SFR_LIVE_HOST) or connects to online_server
    // (SFR_LIVE_SERVER, host[:port]); online_name is the gamertag shown
    // (SFR_LIVE_NAME), which leaves the profile's saves where they are.
    // online_password is the room password (SFR_LIVE_PASSWORD): the one the
    // others need while hosting, the server's while joining; empty for none.
    bool online = false, online_host = false;
    std::string online_server, online_name, online_password;
    // The Test options page (test_options.h): variable -> the chosen value,
    // one of the option's choices. An option not here is at Default and
    // exports nothing.
    std::map<std::string, std::string> test_options;
};

// The longest room password kept (bytes of UTF-8).
constexpr size_t online_password_limit = 63;

// Unknown keys and malformed values are ignored (the default stays), so an
// older or hand-edited file still loads.
LauncherSettings parse_launcher_settings(const std::string& text);
std::string format_launcher_settings(const LauncherSettings& settings);
LauncherSettings load_launcher_settings(const std::filesystem::path& file);
bool save_launcher_settings(const std::filesystem::path& file, const LauncherSettings& settings);

// Whether this model of the list is female (Issue #324).
bool avatar_model_female(const LauncherSettings& settings, const std::filesystem::path& model);

// Model paths typed by the player are relative to the launcher, never the
// game's working directory. Empty selections stay empty.
std::filesystem::path resolved_avatar_model(const LauncherSettings& settings,
                                            const std::filesystem::path& launcher_directory);

// The saves' folder for these settings, from the launcher's directory.
std::filesystem::path resolved_save_directory(const LauncherSettings& settings,
                                              const std::filesystem::path& launcher_directory);
// Whether a saves' folder holds a game save (<player>/00000001/SfrAllData.sav/).
bool has_game_save(const std::filesystem::path& save_directory);

// A Kinect v2's depth view and Recompiled's tuning in metres and seconds,
// for the launcher's preview (kinect_ideal_diagram.h): the same values
// game_environment hands the game for Recompiled.
KinectDepthChoice launcher_kinect_depth_choice(const LauncherSettings& settings);

// The game's environment for these settings: the play defaults (no
// diagnostic limits or traces, 60 fps cap) plus the player's choices. An
// empty value removes the variable.
// Photo mode's key (F9, fixed: photo_mode.h).
inline constexpr int photo_mode_key = 0x78;
// Whether a player's keys (default or chosen) include `key`.
bool controls_use_key(const LauncherSettings& settings, int key);
// Whether the screenshot key is taken: a player's keys include it, or it is
// photo mode's F9 with photo mode on. Then the game gets none, and the
// launcher says why.
bool screenshot_key_taken(const LauncherSettings& settings);
// The screenshot key is F9 and photo mode, on, keeps it.
bool screenshot_key_is_photo_key(const LauncherSettings& settings);
// Photo mode is on but a player's keys include F9: as with the screenshot
// key, the controls keep it, the game gets no photo mode, and the launcher
// says why.
bool photo_key_taken(const LauncherSettings& settings);
std::vector<std::pair<std::string, std::string>> game_environment(const LauncherSettings& settings,
    const std::filesystem::path& launcher_directory = {});
// Its command line after the program: image directory, asset directory,
// region.
std::vector<std::wstring> game_arguments(const LauncherSettings& settings);

// Whether a directory holds what the game needs: a complete image dump, or
// the disc's files.
bool is_image_directory(const std::filesystem::path& directory);
bool is_asset_directory(const std::filesystem::path& directory);
// Where the files are when the settings do not say: game/image and
// game/assets beside the launcher (what the installer writes), else a
// development checkout above it (out/recomp/image-loader, private/assets).
std::filesystem::path default_image_directory(const std::filesystem::path& launcher_directory);
std::filesystem::path default_asset_directory(const std::filesystem::path& launcher_directory);

// A bundled shaders.pack takes priority and returns no checkout. Otherwise,
// the checkout the game runs in: it translates shaders at run time with
// tools/XenosRecomp/XenosRecomp/shader_common.h and
// out/tools/shader-translator/shader_translate.exe, and caches them in
// out/shaders/runtime, all relative to its working directory. The nearest
// directory at or above the launcher holding the first two; empty when
// there is none.
std::filesystem::path find_runtime_root(const std::filesystem::path& launcher_directory);

// A release's own shader tools (scripts/package_release.py): shader-tools/
// beside the launcher with the translator, the pinned shader_common.h and
// dxc-bin's DXC. The environment that points the game at them and at a
// shader-cache/ beside the launcher; empty when they are not all there.
std::vector<std::pair<std::string, std::filesystem::path>> shader_tool_environment(const std::filesystem::path& launcher_directory);

// Common window sizes offered in the list (the launcher adds the desktop's).
struct WindowSize { uint32_t width, height; };
std::vector<WindowSize> common_window_sizes();

// Whether a window size is one the list offers: a common size or the
// desktop's. Anything else is shown as "Custom" and kept as typed.
bool is_listed_window_size(uint32_t width, uint32_t height, uint32_t desktop_width, uint32_t desktop_height);

// Reads a window width or height typed by the player: digits only, at least
// 160 and at most 16384 (a number outside the range is clamped to it). Empty
// or non-numeric text is rejected and leaves value unchanged.
bool parse_window_dimension(const std::string& text, uint32_t& value);

// A window size not chosen yet (0) becomes the desktop's, and is the
// player's choice from then on; the display size is recorded for full screen.
// An unknown desktop leaves 1280x720.
void apply_default_window_size(LauncherSettings& settings, uint32_t desktop_width, uint32_t desktop_height);

// The resolution scale choices: 0 (Original, 720 lines), then percents of
// the output size, 0.25x to 3.0x in steps of 0.25x (25 to 300), in order.
// Anything else reads as Original.
const std::vector<uint32_t>& resolution_scale_choices();

// A choice as the slider shows it: "0.25x", "0.5x", "0.75x", "1.0x", "1.25x".
std::string resolution_scale_label(uint32_t percent);

// What the game draws for these settings: the output it is shown in (the
// window, or the display in full screen), the SFR_RENDER_SCALE percent
// asked for, round(output_height * resolution_scale / 720) within 25..800,
// and the internal size that gives with the game's 1280x720 logical frame,
// lowered as the game lowers it when a side would exceed 8192.
struct InternalResolution {
    uint32_t output_width, output_height;
    uint32_t requested_percent, percent;
    uint32_t logical_width, width, height;
};
InternalResolution internal_resolution(const LauncherSettings& settings);
InternalResolution internal_resolution(const LauncherSettings& settings, uint32_t resolution_scale);
// The aspect ratio choices, in the order the launcher lists them.
const std::vector<std::string>& aspect_ratio_choices();
}
