# Logic rate: next supervised run

Path convention: repository files use repo-relative paths; `<repo>` is the
local worktree root. Other `<...>` paths label historical, operator-supplied
local inputs or tools, not bundled files. Replace them before using commands.

2026-11-05, `<repo>`, branch `logic-rate`. No commits.

Stages 1 and 2 are implemented for an experiment; Stage 3 has instruction-local
adaptations in nine original routines, with fifteen pinned functions including
the unchanged evidence bodies. **Correct full-race x2 and i7 throughput are not
yet demonstrated.** The supervisor must regenerate/build the guest and run the
four races below. The new Dolphin route is a reproducible full-race candidate,
not a verified finish. Its ten-minute duration never counts as a finish.

This supersedes the stage-0 stop recommendation. Work continued inside the mixed
routines as requested. No No Kinect Patch code was read or copied. No downloads,
installs, Ninja, game, Xenia, GPU/window tests, or generated guest compilation
were run by the agents. All writes are in this worktree; other inputs were read
only. Nothing on H: or Y: was accessed.

## Handoff after per-round report removal

The dated run notes below describe the initial experiment, not the current
complete site inventory. Per-round reports, census ledgers and diagnostic
scanners were removed from the working tree; they remain in git history.
[HANDOFF.md](HANDOFF.md) records the current product decision: x2/x3 are local
Test options, while interpolation remains the high-refresh path.
[LOGIC_RATE_INVENTORY.md](LOGIC_RATE_INVENTORY.md) retains the historical system
inventory and its limits.

For the implemented fixes, use `scripts/logic_rate_rewrites.py` (`SITES`, `PINS`
and checked rewrite operations), `config/recomp.toml`, `src/logic_rate_guest.h`
and `src/logic_rate.h`. These cover countdown/ordinal timing, mixed movement
and easing, boarding, animation timelines, retry epochs, rider/effect counters
and course gimmicks. They preserve x1 behavior and reject changed instructions.
`tests/test_logic_rate_hooks.py`, the course/rider/visual fixtures, and the
round3/round4/round6/x34 fixture generators exercise the retained code without
reading development reports. Passing these fixtures does not prove full-race,
multiplayer, Kinect or visual equivalence. The run and comparison tools below
remain operator-only; no game run is part of tree cleanup.

## Implemented behavior

- `logic_rate=1|2` in settings.ini and `CORE_LOGIC_RATE=1|2`, default 1; the
  environment override follows the existing settings reader. Other values fail.
  Internal arithmetic and fixtures use integer k, including test-only 3 and 4.
- The rate is selected before the first countdown update. Original phase 8
  readiness is predicted from checked guest state, including controller+2108
  matching the race root. Phases 5/6/7 finish before entering that state. The
  known owner callback at virtual +24 returns ready exactly when its first
  rider exists; the host reads this condition without calling its side effects.
  The two original boundary functions remain byte-for-byte unchanged by the
  rewrite pass. No countdown or common rider update is skipped or deferred.
- The fixed clock retains nominal 60 and forced delta 1. At x2 only applied
  milliseconds/seconds/frame fraction and the single-frame flag change; the
  original raw counters remain untouched. Clock layout and values are asserted.
  Front-end menus, introductions, story and results stay at x1. A race retains
  its selected rate through pause; pause menu repeats/watchdogs retain their
  original real durations. The selection never changes mid-race.
- Known solo and same-machine controller kinds share one rate. Kind 4 enters
  the network/lobby readiness path and uses a different countdown timer, so it
  is conservatively classified as a network session. Any `XamSession*` import
  attempt also latches this conservative classification for the process. A
  known session before selection yields `used=1 reason=network_session`.
  A new session attempt during x2 fails explicitly instead of changing rate
  inside a race. Online versus LAN/offline-session distinction is **unknown**;
  every detected network session is treated as online. These imports are
  currently unimplemented, so this does not claim working online play.
- Unknown layouts or an already-started race use x1 with `unknown_race` or
  `late_attachment`. These are evidence failures, not exclusions of known local
  multiplayer modes. A predicted boundary that does not advance fails explicitly.
- Host pacing and the original embedded limiter target `60*k` steps/s. Catch-up
  can skip draws but never merges, enlarges or discards simulation steps. A slow
  machine loses wall-clock speed. Integer periodic operands preserve their
  entry phase and observed counter advances, including pause and the base
  clock's late +68 increment. Discrete gameplay alignment freezes during pause.
- Input is sampled every step with press/release edges. Script ticks advance
  1000/k with integer carry. Both players receive the same rate. Crouch, RT,
  wiping, swimming, menu repeat and watchdog durations are adapted.
- Requesting x2 forces interpolation off for the whole process, including
  pre-race/forced-x1 periods. No `src/live/pacing_*` file changed. Per-draw new
  work is constant-time; telemetry is per completed step and disabled by default.
- Logs include `LIVE logic_rate requested=2 used=2 reason=race_start` and a
  periodic `LIVE logic_time rate=2 game_s=... wall_s=... steps=... skipped_draws=...`.
  `game_s` here includes countdown and excludes pause; it is not the finish
  timer. Authoritative race milliseconds and results are in telemetry.

## Changes by file

| Files | Change |
|---|---|
| `src/logic_rate.h`, `src/logic_rate.cpp` | Settings validation, race-boundary selection, checked applied clock, integer cadence/ordinal state, network guard, periodic logs. |
| `src/logic_rate_guest.h` | Small scalar helpers for limiter intervals and boarding interpolation. |
| `src/graphics_backend.cpp`, `src/live/backend.cpp`, `src/live/race_skip.h` | 120-step pacing, scaled catch-up durations, skipped-draw count, interpolation override. |
| `src/imports.cpp` | Classify session import names once and enforce the conservative session policy. |
| `src/nui_input.h`, `src/nui_input.cpp`, `src/nui_hooks.cpp` | Every-step input, rate-aware gesture/menu counters and script time; reuse the existing clock wrapper. |
| `src/runtime.cpp`, `src/race_observer.h`, `src/race_progress.h` | Rate-aware countdown/race validation; optional completed-step telemetry after the worker join, before publishing the next rate/delta. Existing x1 progress serialization is retained. |
| `src/race_telemetry.h` | Checked authoritative P1 record, world position, rings, rank, laps, finish snapshot and CSV writer. |
| `scripts/logic_rate_rewrites.py`, `scripts/finish_generation.py`, `config/recomp.toml` | Checked local adaptations before register localization; instruction-stream/site pins and boarding vtable checks. Generation rejects changed/missing evidence. |
| `tools/logic_rate_compare.py` | Standard-library-only four-run comparison on game time; x1 repeat noise first, earliest divergence and fields, final/lap results, x2 repeat comparison. No NumPy or image-derived results. |
| `tools/logic_rate_run.ps1` | Operator runner using only this worktree for outputs, separate copies of the same save seed, shared warm cache, controlled environment, input/executable hashes, authoritative finish detection. |
| `scripts/input/dolphin_full_race.txt`, `scripts/input/dolphin_full_race.plan` | P01 Dolphin Resort menu route followed by ten game minutes of constant forward input; optional existing gfxrun plan. |
| `tests/logic_rate_test.cpp`, `tests/logic_rate_input_test.cpp`, `tests/logic_rate_keys_test.cpp` | Clock/selection/counter/pacing tests, input byte/timing fixtures, real shader/pipeline/manifest key checks. |
| `tests/race_telemetry_test.cpp`, `tests/test_logic_rate_compare.py`, `tests/test_logic_rate_hooks.py` | Guest-memory authority/progress fixtures, comparison failure cases, actual emitted local-operation fixtures and original evidence pins. |
| `tests/input_test.cpp`, `tests/nui_hooks_test.cpp` | Parse/sample the full route at both rates; pause-menu watchdog hook fixtures. |
| `CMakeLists.txt` | Add host source/tests, generated fixture and regeneration dependencies; keep assert-based new tests active in Release with `/UNDEBUG`. |
| `docs/settings.ini.example`, `docs/HOOK_ABI.md` | Setting, explicit scalar/register ABI and fixture contracts. |
| `docs/LOGIC_RATE_INPUT.md`, `docs/LOGIC_RATE_TELEMETRY.md`, this file | Evidence, measured checks, limitations and handoff. |
| `docs/LOGIC_RATE_INVENTORY.md` | Mark the stage-0 stop decision as superseded; preserve its original evidence. |

Exact instruction PCs, original operations and guards are in
`scripts/logic_rate_rewrites.py`; [LOGIC_RATE_INVENTORY.md](LOGIC_RATE_INVENTORY.md)
retains the initial system inventory. `822AB3B0` has separate integer
countdown, supplied displacement and timer treatment. `8238E7B8` has separate
countdowns, ramps and two displacement terms. `82370588`'s callback was traced
through `824B2850 -> 8249A7E8`: it interpolates direction and does not integrate
displacement. Its half-step weight preserves the held-target full-frame
recurrence and alpha=1 endpoint, rather than merely dividing alpha by k.
Additional gates cover `822ACF94`, `82232624`, `8229FCC8`, and two truncating
integer casts in `822C09A0`/`822C0F90`. All numerical adaptations have x1 guards.

## Checks actually run

All compiler/test processes used BelowNormal priority; no CMake/Ninja build was
invoked. Direct clang-cl C++20 `/O2 /MT /EHsc /W3` compiled every changed host
translation unit: `logic_rate.cpp`, `graphics_backend.cpp`, `live/backend.cpp`,
`imports.cpp`, `runtime.cpp`, `nui_hooks.cpp`, `nui_input.cpp`. The integration
compile used memory backend 4, fast memory, live commands, no capture, metrics,
and read-only core-live generated headers. Runtime also compiled without metrics.
The expanded `tests/nui_hooks_test.cpp` compiled but was not linked/run.

Passed direct host executables: `logic_rate_test`, `logic_rate_input_test`,
`logic_rate_keys_test`, `race_telemetry_test`, `live_race_skip_test`, `input_test`
with all four input files, and the emitted `logic_rate_hooks_fixture`. Assert
fixtures were compiled with `/UNDEBUG`. The hooks fixture is synthetic host
C++, not a generated guest rebuild. New host fixtures require no guest linkage.

Passed 20 Python tests (`test_logic_rate_*.py`): seven clock scanner cases,
seven comparator cases and six rewrite cases, including all fifteen original
instruction streams, three boarding vtable words, localization-parser acceptance,
and deliberate evidence corruption rejection. `scripts/abi_guard.py src` passed.
Existing input-hook Python tests passed six cases, skipped one local-private
image case; the scheduler-hook suite skipped its one local-private image case.
Those existing generation checks still run on the prepared input at regeneration.
The runner's PowerShell AST parses; it has not been launched. `git diff --check`
passes (Git warns about eventual LF/CRLF conversion).

x1 proof is scoped to exercised paths, not an entire race or executable identity:

- Pre-edit 600-input/all-27-detector digest is still `6f404c6d47740152`, for
  both default and explicit rate 1. Full body/state/result bytes are included.
- The x1 clock adapter performs **zero reads and zero writes**, leaving all
  fixture bytes unchanged. The original guest statements remain behind x1 guards.
- Default/explicit x1 catch-up decisions and wait double bits match across 2000
  steps. The synthetic x2 pacing test maintains 100% at 4 ms work/step; its slow
  20 ms case preserves step count and slows. This is not an i7 measurement.
- Shader names remain `df6722f1074f9cf8-vs-00000009` and
  `eea86c3bcf8228a1-ps-00000009`; all 120 pipeline-key bytes and encoded manifest
  bytes match default/x1/x2. Pipeline XXH3 is `733c6b847ae3277d`, manifest XXH3
  is `6f81fa5a790994bd`. The direct-only link used an unused throwing scanner
  stub; actual validation/key/manifest/hash code is production code. CMake uses
  the real shader library without that stub.
- Existing x1 gameplay-progress text serialization matches an exact fixture.

## Exact operator sequence

Run from a VS x64 developer PowerShell (or source the existing environment
script). This uses the same read-only prepared guest input as inspected
core-live. Output and regeneration stay in this worktree. The image SHA-256
used for boarding evidence is
`d092c5397d769594d7b46cda023cf2c62aed9df4e76db44efee8136daf00ad99`.

```powershell
Set-Location '<repo>'
. .\scripts\env.ps1
[Diagnostics.Process]::GetCurrentProcess().PriorityClass='BelowNormal'
cmake --preset core -B build/l-off '-DCORE_GUEST_INPUT_DIR=<private-inputs>' -DCORE_IMPORT_METRICS=ON -DCORE_FAST_MEMORY=ON -DCORE_MEMORY_BACKEND=versioned -DCORE_CAPTURE=off -DCORE_GUEST_FENCES=OFF -DCORE_ANALYSIS_30HZ=OFF '-DCORE_PATCH_ASPECT='
if ($LASTEXITCODE) { throw 'Configure failed' }
cmake --build build/l-off --target generate_guest --parallel 2
if ($LASTEXITCODE) { throw 'Guest generation failed; retain the exact pin/site error' }
cmake --build build/l-off --target core runtime_test nui_hooks_test logic_rate_test logic_rate_input_test logic_rate_keys_test logic_rate_hooks_test race_telemetry_test input_test live_race_skip_test --parallel 2
if ($LASTEXITCODE) { throw 'Build failed' }
$env:CORE_LOGIC_RATE='1'
Remove-Item Env:CORE_LOGIC_TELEMETRY -ErrorAction SilentlyContinue
ctest --test-dir build/l-off --output-on-failure -R '^(logic_rate(_input|_keys|_hooks)?|race_telemetry|input|live_race_skip|runtime|runtime_profile|runtime_live_scheduler|runtime_legacy_scheduler|nui_hooks|nui_hooks_profile|abi_guard)$'
if ($LASTEXITCODE) { throw 'Tests failed' }
$env:PYTHONDONTWRITEBYTECODE='1'
$env:CORE_LOGIC_RATE_GENERATED='<original-generated>'
$env:CORE_LOGIC_RATE_IMAGE='<private-image>'
python -m unittest discover -s tests -p test_logic_rate_*.py
if ($LASTEXITCODE) { throw 'Python fixtures failed' }
Copy-Item -LiteralPath build\l-off\core.exe -Destination build\l-off\core_logic_rate.exe
```

The Ninja targets are exactly the names passed to `cmake --build --target`.
`generate_guest` reruns `finish_generation.py` and localization; do not reuse
core-live's old guest library or bypass a pin failure. `runtime_live_scheduler`
uses WARP/window facilities and is deliberately an **operator-only** check.
If the supervisor wants the complete existing CTest matrix, first build all
targets (`cmake --build build/l-off --parallel 2`) and then run unfiltered CTest.

Run in this order with the newly named executable. Each run restores the same
save seed independently. The runner clears/restores `CORE_*` variables, forces
interpolation/vsync off, selects the route, and sets telemetry and frame logs.
It reads benchmark save/cache inputs without modifying them. It refuses an
existing output name or an already-running game/replay. The new runner is used
because the existing gfxrun fixes its executable directory to core-live.

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File tools\logic_rate_run.ps1 -Name x1a -Rate 1 -Seed "<save-seed>" -Image "<private-image>" -Assets "<private-assets>" -CacheSource "<warm-cache>"
powershell -NoProfile -ExecutionPolicy Bypass -File tools\logic_rate_run.ps1 -Name x1b -Rate 1 -Seed "<save-seed>" -Image "<private-image>" -Assets "<private-assets>" -CacheSource "<warm-cache>"
powershell -NoProfile -ExecutionPolicy Bypass -File tools\logic_rate_run.ps1 -Name x2a -Rate 2 -Seed "<save-seed>" -Image "<private-image>" -Assets "<private-assets>" -CacheSource "<warm-cache>"
powershell -NoProfile -ExecutionPolicy Bypass -File tools\logic_rate_run.ps1 -Name x2b -Rate 2 -Seed "<save-seed>" -Image "<private-image>" -Assets "<private-assets>" -CacheSource "<warm-cache>"
python tools\logic_rate_compare.py --x1 build\logic-rate-runs\x1a build\logic-rate-runs\x1b --x2 build\logic-rate-runs\x2a build\logic-rate-runs\x2b --output build\logic-rate-runs\compare.json
```

Executable: `build/l-off/core_logic_rate.exe`.
Outputs: `build\logic-rate-runs\{x1a,x1b,x2a,x2b}`. Use fresh names for retries
and update all comparison paths. Default timeout is 1200 wall seconds; use
`-Timeout 2400` on a slow machine. This changes no game time/input/step size.
The runner stops only after `LOGIC_TELEMETRY finish ...` plus three seconds;
timeout or process exit without that line is an incomplete run. If forward-only
input cannot finish Dolphin Resort, return that run and its last position/lap;
the next round must revise steering for all four runs before acceptance.

Return `compare.json` and each run's `logic.csv`, `err.txt`, `frames.csv`,
`inputs.json`, `environment.json`, `result.json` (and crash/console output if
present). Also report the i7 model. Compare steady racing `game_s`/`wall_s`
increments, not the startup interval: x2 should show about 120 completed steps
per wall second, about 8.33 ms/step and game speed 100%. Skipped draws are allowed.
If it cannot keep up, the same step count/game-time route must take more wall
time, not change the guest delta. The CSV's default-off cost has not been measured.

## Reading the results and precise follow-up evidence

- Exit 0 / `within_observed_x1_noise`: both complete x2 runs fit the measured
  two-x1 baseline for this route and fields. It does not certify every system,
  mode, hardware speed or statistical confidence. Positions use bounded linear
  interpolation at x1 game timestamps; discrete fields use their preceding step.
- Exit 1 / `diverged`: use `first_divergence.game_ms` and its fields/values to
  select the next guest trace. Finish and each lap are independently compared.
  Expected first simulation divergence is player position/contact integration,
  or an untouched per-call counter/AI/gimmick event; crossing times may differ
  by a step. Swimming reset quantization can also move a stroke by one old frame.
- Exit 2 / rejected/incomplete: missing finish, unsupported authoritative record,
  bad/missing steps, inconsistent configuration or unstable x1 phase sequence.
  This is never success. x1-vs-x1 noise is printed before x2 comparisons.
- `used=1` in an x2 run: selection/evidence failed, not a slow x2 run. Return the
  reason and root+128..164, controller+0/+8/+12/+2088/+2108/+2192, owner+0/+28 and
  its vtable+24, plus `[83E52FDC]+20/+36/+40` and the first rider pointer. These
  distinguish an unsupported layout from a missed phase-8 boundary.
- `non_unit_countdown_step`, `incomplete_countdown`, `non_unit_step`, or
  `rate_changed`: return the first failing `RACE_SAMPLE`/CSV row and preceding
  20 rows; capture clock `83E53810` bytes +0..124 and controller+0..352. Expect
  exactly 300 x1 or 600 x2 countdown steps. The original clock's nominal and
  forced fields must remain 60 and 1, applied fraction 1 or 0.5.
- `rider_record`, `solo_aggregate`, `record_values`, or results disagreeing with
  screen: capture the result screen, final five seconds of CSV, root+128..164,
  controller+0..352, rider+2180..2208/+2460..2468/+3324 and its 880-byte record.
  Additional local/team riders currently lack authoritative telemetry.

For ordering or mixed-path evidence, the historical optional Xenia workflow uses `<xenia-dev>/tools/xdev/xdev_run.ps1` with the
existing `m6d.txt` route, watches the service/callback/clock/phase, traces
`82370588`, `82370714`, `82370718`, `82370778`, `824C58F8`, `822C09A0`, and
`822C0F90`, and writes a fresh worktree build directory. Return `watch.csv`,
`trace.csv`, `trace.csv.args.csv`, and `xenia.log`. A zero-hit path is not proof
of safety. The patched Xenia harness is behavior evidence only; accept no
callback units unless its target agrees with the pinned original instructions.
Its current args tracer captures r3-r6/LR, not f1/CTR/vector contents. Confirming
boarding numerics additionally needs f1 and 16 bytes at r4/r5 before/after
`82370714`, owner+536/+736, rider current+288 and proposed+368 vectors.

```powershell
$rate='<repo>'
$xdev='<xenia-dev>'
$cfg=Join-Path $rate 'build\logic-rate-boarding-config'
New-Item -ItemType Directory -Force -Path $cfg | Out-Null
@'
82370588 args boarding_owner
82370714 args boarding_callback
82370718 args boarding_return
82370778 args boarding_emit_or_arrive
824C58F8 args limiter
822C09A0 args scripted_a
822C0F90 args scripted_b
'@ | Set-Content -Encoding ASCII -LiteralPath "$cfg\boarding.trace"
@'
service=[[83E516A0]+48],4,u32be
callback=[[[83E516A0]+48]]+132,4,u32be
static_callback=821AA7F4,4,u32be
clock=[[83E516A0]+24],96,u32be
phase=[[83E52F8C]+80]+8,4,u32be
'@ | Set-Content -Encoding ASCII -LiteralPath "$cfg\boarding.watch"
$out=Join-Path $rate ('build\logic-rate-boarding-'+[guid]::NewGuid().ToString('N'))
& "$xdev\tools\xdev\xdev_run.ps1" -OutDir $out -Pad "$xdev\tools\xdev\routes\m6d.txt" -Watch "$cfg\boarding.watch" -Trace "$cfg\boarding.trace" -WatchFromRace -ExitRaceFrame 3600 -TimeoutSec 900
```

If clock/position pairing is suspect, trace entry/exit and thread IDs for
`8224C8B0`, `8224E2E0`, `8227E4E0`, `822AB3B0`, `8249F048`, `824D0150`,
`824B1588` for the first two seconds of countdown and racing in the native game.
At each clock publication capture controller+8/+88/+280, rider+288/+292/+296,
clock+32/+40/+56/+76. Static dispatch joins three workers at `8249F110` before
the application publishes the next clock. No prior-step task may still be
writing when completed-step telemetry reads it. Existing controller epilogue
timing alone did not prove this, so telemetry was moved after the join.

## Remaining x2 work, by system

| System | Honest status / next evidence |
|---|---|
| Player physics | Targeted mixed operations and two truncating integer casts adapted; ordinary half-step integration, collision/contact, scripted-state counters and all paths remain unproven. Full-race position/lap evidence first. |
| Camera | Applied-dt users receive half steps; whole camera ownership, fixed lerps and integer easing not audited. Visual/camera path comparison needed. |
| AI | No complete semantic classification or update/RNG parity proof. Rank/relative outcome and repeat traces can expose divergence; no blanket AI gate added. |
| Gimmicks | Launcher and traced boarding operations adapted with local fixtures. Moving targets, all producer counters and other gimmicks need course coverage. Held-target boarding proof does not imply identical moving-target integration. |
| Animation | Known integer timeline `824AE728` remains unadapted pending event/evaluation separation. Potential twice-rate events, root motion or poses require tracing. |
| Particles | Spawn budgets, per-call RNG and integrators not audited. No blanket effect gate or unsupported safety claim. |
| HUD | Countdown/race/lap/finish authorities recovered; dt timers adapt. Other integer UI/effect phases and displays need visual checks. Telemetry measures only a standard local P1 aggregate. |
| Audio | Existing sample clock/pump is unchanged. Event/retrigger cadence and animation-linked sounds require listening/traces. |
| Net | Conservative session guard implemented; online-vs-LAN discriminator unknown and session imports unimplemented. Known local modes remain x2-eligible, but same-machine multiplayer correctness and additional-player telemetry are unverified. |

Do not mark x2 production-correct from compile/fixture success. Continue from the
first authoritative divergence, then extend course, local-multiplayer, pause,
camera/animation/effect/audio and slow-machine coverage. x3/x4 remain unexposed.
