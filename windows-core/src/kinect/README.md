# Kinect sensor module (from upstream)

This sensor module comes from Free-Riders-Recompiled v0.10.37 (`fcf9b77`, GPL-3.0),
mainly written by knuckleslee with parts by YuutaTsubasa. 25 source files are unchanged;
`pause_gesture.h`, `window_placement.h` and `camera_debug.h` are lightly adapted.
See [THIRD_PARTY.md](../../THIRD_PARTY.md) for the per-file changes and provenance.

- `kinect_sensor.*`, `kinect_sensor_win32.cpp`: Kinect v1 through `Kinect10.dll` (SDK 1.8), loaded at run time.
- `kinect_v2_*`: Kinect v2 through `Kinect20.dll` (SDK 2.0), loaded at run time; the v1-shaped depth image the game reads.
- `kinect_ideal_diagram.*`, `kinect_smoothing.*`, `nui_transform_smooth.*`, `kinect_record*.*`: their dependencies.

`nui_skeleton.h` here is not upstream's: it carries only the frame layout and joint order the module reads.

The game side is `src/nui_kinect.cpp` (after upstream `nui_hooks.cpp`). `CORE_CAMERA=kinect`, or upstream's launcher's
`SFR_CAMERA=kinect`, turns it on; `SFR_KINECT_MODEL` and `SFR_KINECT_V2_DEPTH_*` are read as upstream reads them.
