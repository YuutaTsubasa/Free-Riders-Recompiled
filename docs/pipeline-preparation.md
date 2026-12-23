# Startup pipeline preparation

After pressing Play, a build with a pipeline manifest prepares its known graphics
pipelines before the first game frame. The game window shows a progress bar and
processed/total count. Close the window or press Escape to cancel; Android uses
a long Back press. An already running driver compilation cannot be interrupted:
cancellation stops further work and safely waits for that call to return.

The first start can take longer. The Vulkan driver cache is loaded before
preparation and saved on this device, so later starts normally prepare much
faster. A cache file alone does not guarantee every pipeline exists. Updating
the GPU driver can invalidate that cache and require compilation again.

Preparation uses several threads. The shaders are made first, on one thread,
and take a small part of the time. The pipelines take nearly all of it,
because the driver compiles them, and are made by half the processor's threads
(at most eight; Direct3D 11 keeps one). Measured on 2026-12-22 on an RTX 4090
desktop with 32 threads and empty driver caches, the first start took this
long:

| Threads | Direct3D 12 (465 pipelines) | Vulkan (455 pipelines) |
| --- | --- | --- |
| 1 (before) | 7.4 s | 8.3 s |
| 4 | 3.8 s | 3.4 s |
| 8 (the default here) | 2.4 s | 2.0 s |
| 16 | 2.0 s | 1.3 s |

With the driver cache from an earlier start, preparation took 0.34 s
(Direct3D 12) and 0.18 s (Vulkan).

Since 2026-12-23 the lists cover every course (661 Direct3D 12 and 643 Vulkan
pipelines). On the same desktop, with eight threads and empty driver caches,
the first start then took 3.3 s (Direct3D 12) and 2.8 s (Vulkan).

On an AYN Thor (Android, Vulkan, 8 threads, so 4 by default) with a new
pipeline cache, the first start took 5.2 s instead of 8.0 s, and the game
used about 35 MB more memory at the end of preparation.

`shaders.pack` contains translated shader code. A manifest is a separate list
of observed shader combinations, vertex layouts, and raster/blend/depth/stencil
settings. It contains no game textures, meshes, user settings, or driver binary
cache. Source identities and the shader ABI identify the stages; pointer values
are never saved. The actual pipelines are created with this device and backend.

The packaged lists live beside `shaders.pack`, as `pipelines-vulkan.manifest`
and `pipelines-d3d12.manifest`. New observed combinations are added to
`pipeline-cache/vulkan.manifest` or `pipeline-cache/d3d12.manifest`. Both lists
are deduplicated on startup. Learned files are saved periodically and on clean
renderer shutdown using atomic replacement. Keep `pipeline-cache` when moving
an existing installation to preserve its learned recipes and driver cache.

Missing optional lists permit normal startup and learning. Invalid, truncated,
wrong-backend or old-ABI lists are ignored with a diagnostic. A recipe whose
shader is absent from the current pack is skipped during preparation; it does
not invoke the development translator. Invalid shader packs retain the existing
installation error. This feature never skips a draw: combinations not prepared
still compile on first use and are recorded for later starts.

## Direct3D 12 pipeline library

On Direct3D 12 the pipelines are also kept in a pipeline library
(`ID3D12PipelineLibrary`), after knuckleslee's `pso_library.cpp` (PR #467).
Each pipeline is first looked up in the library and only made by the driver
when it is not there; what the driver makes is stored. The library is written
after the preparation and when the game closes, as
`pipeline-cache/d3d12.psolib` (beside the pipeline cache: the folder of
`SFR_PIPELINE_CACHE_PATH` when that is set). Lookups run on all preparation
threads at once; only two lookups of the same pipeline wait for each other.

The pixel shaders that need their specialization constants linked by DXC (the
one-thread step before the pipelines) are kept beside it in
`pipeline-cache/d3d12-linked.bin`, so a later start links none it has seen.

Both files start with a header naming what they are valid for: the adapter
(vendor, device, subsystem and revision, not the LUID, which changes every
boot), the driver version, and the game version with a pipeline-layout
version. A file for another GPU, driver or game version, or a damaged one, is
not given to the driver: it is discarded and a new one is started, and the
log says why (`D3D12_PIPELINE_LIBRARY ... reason=`). The library holds at most
256 MB.

Measured on 2026-12-23 on the RTX 4090 desktop above (Direct3D 12, 661
pipelines, 138 linked pixel shaders; two runs each, the second in brackets).
"Driver cache cleared" is a new installation folder, which the NVIDIA driver
caches separately; "library present" copies the two files from an earlier
start into it:

| Preparation time | 2 threads (a 4-thread PC) | 8 threads (the default here) |
| --- | --- | --- |
| Driver cache cleared, no library | 7.9 s (7.4 s) | 3.4 s (3.4 s) |
| Driver cache cleared, library present | 1.35 s (1.41 s) | 1.02 s (1.03 s) |
| Warm driver cache, no library | 0.48 s (0.44 s) | 0.44 s (0.44 s) |
| Warm driver cache, library present | 0.11 s (0.11 s) | 0.075 s (0.074 s) |

Of each start without the files, 0.37 s is the one-thread step that links the
pixel shaders; with `d3d12-linked.bin` it takes 0.008 s. With a warm driver
cache the pipelines themselves take about as long from the library as from the
driver's cache (0.07 s on eight threads). The library's gain is when the
driver's own cache no longer has them: it was cleaned up (Disk Cleanup, or full)
or the installation was moved. A driver update changes the driver version,
which discards the library as well, so it does not help there.

## Coverage and recording

A list collected from one route is not exhaustive. Other courses, characters,
items, two-player modes and custom avatars may still introduce work during
play. Render-target creation, texture upload and other loading work are also
outside pipeline preparation. No game clock or FPS cap is changed.

Measured on the desktop above with empty driver caches (2026-12-22): on the
recorded route (Dolphin Resort, Sonic) the first race created no pipelines.
Without preparation, the same race created about 250 pipelines and had 14
(Direct3D 12) and 18 (Vulkan) frames over 33 ms caused by them, the longest
1.3 s and 1.4 s. On the next course with Tails, 12 pipelines were missing from
the lists. They caused 4 frames over 33 ms, the longest 0.27 s on Direct3D 12
and 0.30 s on Vulkan, and were recorded for the next start. The remaining
frames over 33 ms at the start of a race come from texture uploads.

Since 2026-12-23 the lists hold every course of both World Grand Prix cups
(data/pipeline-manifests/README.md). On a cold start, the first four courses
of the Standard Cup (Sonic, default board) with the earlier lists had this
many frames over 33 ms caused by pipelines; with the new lists there were none,
and no pipeline was created during the races:

| Course | Direct3D 12 before | after | Vulkan before | after |
| --- | --- | --- | --- | --- |
| 1 | 0 (0 created) | 0 (0) | 0 (3 created) | 0 (0) |
| 2 | 6 (17), longest 113 ms | 0 (0) | 7 (16), longest 122 ms | 0 (0) |
| 3 | 5 (9), longest 115 ms | 0 (0) | 4 (18), longest 392 ms | 0 (0) |
| 4 | 0 (18) | 0 (0) | 0 (0) | 0 (0) |

Over the whole cups with the earlier lists, Direct3D 12 had 20 such frames in
the Standard Cup (courses 1 to 7) and 20 in the Expert Cup, Vulkan 22 and 21;
the longest took 0.6 s (Expert, course 1). Tails on the bike, which the
Standard Cup was not recorded with, also created no pipeline on those four
courses (Direct3D 12).

For recording, use the exact release shader pack and run representative scenes.
After a normal exit copy the corresponding learned manifest beside that pack
under its `pipelines-<backend>.manifest` name. The desktop and Android package
scripts include adjacent manifests automatically, falling back to the recorded
lists in `data/pipeline-manifests` when no adjacent list exists. Runtime validation
discards recipes that do not match the current shader pack. Verify a fresh start with an
empty driver cache and compare `PIPELINE_PREWARM` completion/hit counts against
the remaining `NATIVE_PRESENT pipelines` and `pipeline_ms` fields. Repeat with
the saved cache, checking actual screen output as well as timings.

Developer overrides:

| Variable | Purpose |
| --- | --- |
| `SFR_PIPELINE_PREWARM=0` | Disable preparation for a same-executable comparison; continue recording. |
| `SFR_PIPELINE_PREWARM_LANES=<1-16>` | Number of threads that create pipelines; 1 is the former single thread. |
| `SFR_PIPELINE_MANIFEST` | Override the packaged manifest path. |
| `SFR_PIPELINE_MANIFEST_LOCAL` | Override the learned manifest path, e.g. isolate a capture. |
| `SFR_PIPELINE_CACHE_PATH` | Vulkan driver-cache override, independent of the manifest; its folder also holds the Direct3D 12 files. |
| `SFR_PIPELINE_CACHE=0` | No pipeline cache, Direct3D 12 pipeline library or linked-shader file. |
| `SFR_D3D12_PIPELINE_LIBRARY=0` | Direct3D 12: every pipeline from the driver alone, as before. |
| `SFR_D3D12_PIPELINE_LIBRARY_PATH` | Direct3D 12: the library's path; the linked-shader file goes in the same folder. |
| `SFR_LINKED_SHADER_CACHE=0` | Direct3D 12: link every specialized pixel shader with DXC again. |

Preparing on a fast desktop does not establish loading time or stutter reduction
on a handheld. Validate the supplied list on the target device before claiming
that its first-run or countdown hitch is fixed.
