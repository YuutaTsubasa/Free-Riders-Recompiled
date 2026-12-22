# The game window's title and the screen staying on

Two things the desktop game does while it runs, also part of the PR #467 port
(its HANDOFF §4, "FPS in the window title" and "the screen does not sleep while
the game runs"). Both were already in this project on Windows; this page says
where each is and what each platform does.

## Frame rate in the window title

Every half second the game window's title says how the game runs:

    Sonic Free Riders  [FPS 59.8 | 16.7/41.0 ms]  [Kinect 30]  [Vulkan 100% | 1920x1080]

| Part | Meaning |
| --- | --- |
| `FPS 59.8` | frames presented a second |
| `16.7/41.0 ms` | the average frame and the longest one in that half second (a stutter shows in the second) |
| `Kinect 30` | new Kinect skeletons the game read a second (only with a Kinect) |
| `Webcam 20 \| 35 ms` | poses the webcam's model read a second, and their average time (only with a webcam) |
| `Vulkan 100%` | the graphics the launcher chose and the Render Size percent |
| `1920x1080` | the window's drawing area in pixels, which follows a resize or full screen |

The launcher's **Performance in the window title** switch (Graphics
page) turns it off (`SFR_TITLE_STATS=0`); the title then stays
as it is. It applies on the next game launch.

| Platform | How |
| --- | --- |
| Windows | `src/window_title.cpp`: a thread of its own sets the title, so the game never waits on the window (knuckleslee's contribution, kept as it was apart from the size) |
| Linux, macOS | `NativePresentation::Impl::update_window_title` (`src/native_presentation.cpp`) sets it with SDL on the thread that pumps the window's events |
| Android, iOS | no window title; the in-game counter (**Show FPS**, `SFR_FPS_OVERLAY`, `src/fps_readout.h`) is there and on every platform |

The text itself is `sfr::title_stats_text` (`src/title_stats.cpp`), shared by
both and checked by `tests/title_stats_test.cpp`.

What PR #467's title has and this one does not: the GPU time per frame (this
renderer has no GPU timestamps) and the number of pipelines still being
prepared (here the startup preparation finishes before the title screen,
[pipeline-preparation.md](pipeline-preparation.md)).

## The screen stays on

A player on a Kinect, a webcam or a pad touches neither keyboard nor mouse, so
the system took the game for idle and turned the display off (Issue #97).

| Platform | How |
| --- | --- |
| Windows | `SetThreadExecutionState(ES_CONTINUOUS \| ES_DISPLAY_REQUIRED \| ES_SYSTEM_REQUIRED)` when the game window is made, cleared when it closes (`src/native_presentation.cpp`), as PR #467 does |
| Linux, macOS | SDL's screensaver inhibit (`SDL_DisableScreenSaver`, `src/native_graphics.cpp`) |
| Android | the same call: SDL sets `FLAG_KEEP_SCREEN_ON` on the game activity's window (SDLActivity) |

SDL already turned the screensaver off when its video started, unless
`SDL_HINT_VIDEO_ALLOW_SCREENSAVER` asked otherwise; the game now says so
itself after making its window, so a hint cannot undo it. There is no setting:
the game never wants the screen to sleep while it runs.
