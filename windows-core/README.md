# Sonic Free Riders clean-slate core

GPL-3.0. Local runtime with a null graphics backend by default and an optional
L0 D3D12 clear/present window. No download step. The game and all generated game artifacts remain in ignored
`private/`. XenonRecomp (with its dependencies) comes from `thirdparty/XenonRecomp`
when present; otherwise CMake uses the parent repository's pinned copy in
`../tools/XenonRecomp` (run the parent's `scripts/bootstrap.py` first, which pins
the same revision), or the tree named by `-DXENONRECOMP_DIR=<path>`.

Use Windows x64, Visual Studio C++ desktop tools/Windows SDK, installed LLVM
clang-cl on `PATH` (or set `LLVM_BIN` to its bin directory), CMake, Ninja and Python
with tomllib. From PowerShell in this directory:

```powershell
.\scripts\build.ps1 -Xex '<original-game.xex>'
.\build\core\core.exe .\build\prepared\image '<game-assets>'
```

The script imports the VS environment, checks CPU etiquette, configures/builds
`cmake --preset tools`, verifies and decodes the XEX, derives switches and
instruction adaptations and register-local analysis, then configures/builds `cmake --preset core` and runs
`ctest --preset core`. No tools build or generation output is needed in Git.
The SHA-256 source fingerprint is enforced before the upstream parser runs.
The fingerprint is a compatibility check; verify the original game's provenance
before supplying it. External patches require an explicit `CORE_PATCH_FILE`
and a separate provenance review.

The default runtime image path is `private/image`, relative to the working
directory; `build.ps1` selects `build/prepared/image` to match its generated
inputs. Developers may set CMake `CORE_IMAGE_DIR` locally or pass the image
directory explicitly. Shipping builds load the approved matching
`shader-tools/dxcompiler.dll` and `dxil.dll` beside the executable;
`SFR_DXC_DLL` is an optional developer-only fallback and defaults to empty.

Synthetic tests require no game files. CTest lists the private-image and shader
corpus checks as **Skipped** (exit 77) when inputs are unavailable. Opt in with
`CORE_ACH_IMAGE_DIR` (CMake or environment), `SFR_SHADER_PACK` and optionally
`SFR_SHADER_IMAGE` (CMake). A passing synthetic suite does not validate those inputs.
Paths such as `<worktree>`, `<local-benchmark>` and `<game-assets>` in historical
reports are sanitized placeholders; external benchmark tooling is not supplied.

The arguments are the decoded image directory followed by the asset root.
The runtime mounts assets as read-only `game:\`, with case-insensitive names
and both path separators accepted. Paths cannot escape the mount. Assets are
never an output directory.

`CORE_PROFILE=1` (or `profile=1` in settings.ini beside core.exe) enables an
offline player and persistent save content. `CORE_PROFILE_NAME` / `profile_name`
defaults to `Player`; changing it selects a different save owner.
`CORE_SAVE_DIRECTORY` / `save_directory` defaults to `save` beside core.exe.
The profile is off by default. See [HANDOFF.md](docs/HANDOFF.md) for handoff
status and `src/content_files.cpp` for package staging and durable replacement.

Select the L0 window with `CORE_RENDER_BACKEND=d3d12` or
`--render-backend=d3d12`; `null` keeps the headless path and `warp` selects
software D3D12. Render Size defaults to Original (1280x720). Set
`resolution_scale` in `settings.ini` next to the executable, or `CORE_RESOLUTION_SCALE`,
to 25..300 in steps of 25 for a percent of the initial output. At 5120x1440,
50 renders 2560x720, 75 renders 3840x1080, and 100 renders 5120x1440.
`CORE_RENDER_SCALE=<x>x<y>` (or `core_render_scale` in the file) overrides the percent,
with each integer axis 1..4; measurement scripts can keep `2x1` and `4x2`.
The scale stays fixed across window resizing and Alt+Enter; each surface side is capped at 16384.
`CORE_ANISOTROPY=0|2|4|8|16` (default 0, fixed at startup) forces anisotropic filtering on guest textures whose
min and mag are linear; resolve sources, point filters and base-map fetches keep the game's sampler.
`CORE_SHADOW_SCALE=follow|1|2|4` (default follow, fixed at startup) renders the shadow maps at that multiple of their
768x768 (256x256 with several viewports) instead of the Render Size scale; PCF still spans one guest texel.
`CORE_RADIAL_BLUR=0|1` (default 1, fixed at startup) with 0 skips only the game's speed radial blur draw.
`CORE_MSAA=0|2|4|8` (default 0, fixed at startup) multisamples the passes where the guest asks for it, colour and depth
together; a level the adapter lacks steps down (`LIVE msaa requested=.. used=..`).
`CORE_TRANSPARENCY_AA=0|1` (default 0, fixed at startup) with 1 adds alpha to coverage to the draws with the guest's
alpha test on, where the draw is multisampled; without MSAA it logs once and does nothing.
`CORE_WINDOW_MODE=borderless` selects the monitor size; windowed output uses the client size
(initially requested at 5120x1440). The D3D12 backend uses the live renderer. See [HANDOFF.md](docs/HANDOFF.md) for rendering features
and [FRAME_TIMING.md](docs/FRAME_TIMING.md) for timing fields and limits.

`CORE_IMPORT_METRICS=ON` reports import counts and startup/run rates at exit.
`CORE_ANALYSIS_30HZ=ON` builds the explicit 30 Hz null-pacing experiment.
Both CMake options default to OFF; normal pacing is 60 Hz. See
[FRAME_TIMING.md](docs/FRAME_TIMING.md) for the analysis and its limits.
In a metrics build, `CORE_RUN_SECONDS=65` ends the run after 65 continuous
seconds in the observed original title's await-START state. Loading presents
do not start that timer. Reports include retained per-guest-thread CPU totals,
per-frame QPC and thread CPU samples, and one clock/title sample per second.
The variable and extra sampling are ignored by default builds.

`CORE_MOVIE_FINISHED=1` explicitly allows the title movie to report EOF after
initial original playback. It is off by default; historical boot observations
and limitations are in [FRAME_TIMING.md](docs/FRAME_TIMING.md). This bypass is
not movie decoding.

Manual steps after dot-sourcing `scripts/env.ps1` are:

```powershell
.\scripts\cpu_gate.ps1
cmake --preset tools
cmake --build --preset tools
python scripts/prepare.py --xex '<original-game.xex>'
python scripts/finish_generation.py build/core --input-dir build/prepared
.\scripts\cpu_gate.ps1
cmake --preset core -DCORE_GUEST_INPUT_DIR=build/prepared -DCORE_IMAGE_DIR=build/prepared/image
cmake --build --preset core
ctest --preset core
```

Generated code uses strict FP and Sandy Bridge instructions. All generator
skip/local flags are false; the build-time whole-program post-pass enables
ctr, xer, cr, nonargument and nonvolatile classes. LR/MSR stay in context.
There are no hot-path checkpoints. Untranslated instructions stop explicitly;
host faults include an RVA resolved through core.pdb to guest source comments.
See docs/HOOK_ABI.md and docs/GENERATED_ADAPTATIONS.md.

The managed agent runner's restricted Windows token denies write access when
Ninja reopens its own named pipe. Ninja then waits indefinitely for pipe I/O
completion, including during CMake's compiler probes. This requires a sandbox
token/pipe ACL correction; changing compiler checks or manifest tools cannot
fix it. See [BUILD_NINJA.md](docs/BUILD_NINJA.md) for the diagnosis, bounded
reproduction and outstanding preset/build validation.
