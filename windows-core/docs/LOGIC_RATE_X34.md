# Selectable x3 and x4 logic rates

Path convention: repository files use repo-relative paths; `<repo>` is the
local worktree root. Other `<...>` paths label historical, operator-supplied
local inputs or tools, not bundled files. Replace them before using commands.

2026-11-05. Worktree `<repo>`, branch `logic-rate-c`.
Baseline: `e7073bd345d7854a8472cbf7313e0aceea4b3ae4`. No commits.

`logic_rate` and `CORE_LOGIC_RATE` accept **1, 2, 3 or 4**, with default 1.
This implements x3/x4 for the owner's next build and game tests; it does not
certify a full race at either rate. The shared read-only
`<local-plan>/LOGIC_RATE_LOOP.md` and the prior round supplied the scope and
evidence; the per-round report remains in git history.
See [LOGIC_RATE_NEXT.md](LOGIC_RATE_NEXT.md) for the current handoff.

## Selection and clocks

| Rate | Target steps/s | Nominal step | Countdown updates |
| --- | ---: | ---: | ---: |
| x1 | 60 | 16.666667 ms | 300 |
| x2 | 120 | 8.333333 ms | 600 |
| x3 | 180 | 5.555556 ms | 900 |
| x4 | 240 | 4.166667 ms | 1200 |

Selection still occurs at the verified pre-countdown boundary and stays fixed
through the race and pause. Known local controller kinds, including same-machine
multiplayer, share the selected rate. Kind 4 and detected `XamSession*` attempts
remain conservatively classified as network sessions: a session known before
selection forces x1, while starting one during an accelerated race fails
explicitly. This is not a claim that online play works. Unknown layouts and
late attachment still fall back to x1; menus, scenes and results use x1.

The applied clock retains its original arithmetic:
`frames = 1.0f / rate`, `seconds = (1.0f / 60.0f) * frames`,
`milliseconds = seconds * 1000.0f`. There is no varying/dithered step or enlarged
catch-up delta. Nominal 60, forced delta 1, raw counters and the x1 no-read/no-write
path stay unchanged. The exact tested binary32 words are:

| Rate | Applied ms (+32) | Applied seconds (+36) | Frame fraction (+40) |
| --- | --- | --- | --- |
| x2 | `41055556` | `3C088889` | `3F000000` |
| x3 | `40B1C71E` | `3BB60B62` | `3EAAAAAB` |
| x4 | `40855556` | `3B888889` | `3E800000` |

Dividing the already-rounded native millisecond value by 3 produces a different
last bit. Fixtures use the actual reciprocal-multiply order above. Accumulating
the real x3 applied milliseconds into the guest's double countdown produces
about 0.000668 ms overshoot after 900 steps; the native zero clamp and unchanged
0.001 ms telemetry tolerance accept it. This millisecond clock is distinct
from the frame timers below, whose game comparisons require exact boundaries.

## Binary32 frame-timer boundaries

Repeated float additions of `1/3` do not reliably land on an authored integer
frame boundary: starting from zero, 540 native binary32 additions produce
`179.9995880126953`, not 180. Whether that moves an event depends on its equality,
strict or non-strict comparison and starting value. The new `frame_timer` rewrite corrects only direct frame-count
add/subtract operations, only at x3/x4. For a previous value exactly equal to
`float(n/k)`, it reconstructs the next value as `float((n +/- 1)/k)`. Consequently
each nominal boundary is exact, without rounding continuous positions, slopes,
velocities or arbitrary values onto a frame count. The original x1/x2 arithmetic
is retained, including its rounding.

The original instruction streams and exact instruction PCs/mnemonics remain
pinned: 110 original body hashes, all 192 prior instruction entries and 20
image-data pins are retained; 18 direct-update sites bring the total to 210.
The added direct-update sites are:

| Function / update PC | Timer / consumer |
| --- | --- |
| `8224B750 / 8224BA5C` | Controller +2116 frame timer |
| `8223F780 / 8223FAA0` | +72 frame timer |
| `82296348 / 822963C0` | +48 countdown |
| `8229C800 / 8229CB4C, 8229CBD4` | +2000 decrement and add-back |
| `8229FD40 / 8229FE40` | AI +2012 elapsed timer; the existing held-step lottery update is corrected too |
| `822A0B70 / 822A0C34` | AI +1992 countdown |
| `822A15D8 / 822A1754` | AI +2008 countdown |
| `822AB3B0 / 822AC9EC` | Rider +2360 countdown |
| `822B8800 / 822B896C` | Rider +2152 countdown |
| `822C24D0 / 822C2558` | +8 countdown |
| `82370588 / 82370644` | Boarding +536 countdown and clamp to 1 |
| `8238E7B8 / 8238E8D4` | Launcher +3876 elapsed timer, equality-to-1 callbacks |
| `823C1A68 / 823C222C` | +900 countdown |
| `823CBD60 / 823CBDF8` | Speed-effect +304 elapsed timer, strict comparison with 180 |
| `823CEAF0 / 823CECFC, 823CED6C` | +244/+248 elapsed timers |
| `823D2A78 / 823D2AA8` | Tween +16 elapsed timer |

The correction deliberately preserves native results for non-lattice inputs,
nonfinite values and counters outside its bounded exact-recovery range. It also
checks the native result against the actual rounded `1/k` operation, preserving
zero/different clock deltas instead of advancing a held timer. It is
not evidence that every external initializer in every course lies on that
lattice. That limitation must remain visible in game validation.
The separate integer launcher allocation/countdown equality remains handled by
the prior nominal gate. Evidence includes the AI +1992 byte-derived seed,
launcher +3876 reset and speed-effect +304 zero initializer; complete external
initializer ranges for the other timers remain unproved.

## Audit of existing rate-dependent paths

| Area | Result |
| --- | --- |
| Publication, counters and ordinals | Already use `k`, integer quotient/remainder, modulo alignment and the separate late +68 carry. Tests cover pause at every partial group, frozen and advancing raw clocks, wraparound and playback continuing during pause. The historical helper name `logic_rate_snapshot_x2` is not a two-step algorithm. |
| Discrete rewrites and held AI input | Alignment is modulo `k`; waveform bytes/action bits are carried across all `k-1` held steps. Nominal blocks, RNG caller gates, timestamps, integer debits and playback gates retain their existing ownership. |
| Continuous rewrites | Scale, retention roots, boarding interpolation and launcher endpoint correction already use `k`. The launcher's `0.5` is the arithmetic-series coefficient in `(k-1)/2`, not an x2 divisor. Continuous integration is intentionally not forced to equal x1. |
| Input sampling | Both local inputs are sampled every logic update. Script time uses integer `(1000+remainder)/k` carry; x3 repeats 333,333,334, so a nominal group is exactly 1000 script ticks. |
| Gestures | Crouch `6*k`, RT `20*k`, menu repeat `24*k` then `6*k`, progress watchdog `30*k` and busy watchdog `120*k` already scale. Wiping carries signed fractions across `k` steps and clears carry on guest reposition/new gesture. |
| Other NUI literals | Two players, result enums, skeleton geometry `0.5`, per-update owner freshness and the sensor-driven 45-frame relay absence are structural or sensor counts. Scaling them by the logic rate would change their meaning. |
| Swimming | Continuous meter with strict `>0.5`, not an integer-frame equality. Existing overshoot-discard/sampling quantization remains; fixtures bound stroke timing and preserve stroke counts, not identical timestamps across rates. |
| Frame skip and pacing | Host cap is `60*k`; skip budget, warmup, probe and resync durations already scale. New baseline-config restoration prevents `1 -> 3 -> 1` binary64 drift. Every existing x1/x2 transition retains its old arithmetic. No simulation step is skipped or merged. |
| Interpolation queue | Effective rate is captured with each queued frame; interpolation is disabled when that frame's rate exceeds 1. It returns to the prior x1 behavior outside the race. |
| Telemetry | Progress now rejects rates outside 1..4. Countdown/step validation and CSV use the selected rate; schema and x1 serialization stay unchanged. The comparator additionally rejects rate changes on paused/countdown rows. |

The older presentation `PacingMetrics::motion_error_ms` still expresses image
steps in nominal 60-Hz units. It was not changed because doing so would alter x2
diagnostics. Do not use it as game-time error at elevated rates; use authoritative
telemetry and the rate-aware game/wall-time logs.

The emulated skeleton signal remains at 30 Hz (`33333` microseconds), and hand
smoothing uses wall timestamps. Per-step pad sampling does not promise a
180/240-Hz skeleton stream or eliminate wall-time-dependent sensor behavior.

## Compatibility and verification

Direct headless compiler/test checks use `clang-cl`, C++20, `/O2 /MT /EHsc`,
assertions enabled and `CORE_GUEST=0`, at BelowNormal priority. No Ninja, game,
Xenia, window test, download or install was run. All writes are in this worktree;
other worktrees and prepared inputs were read-only. H: and Y: were not accessed.

The x3/x4 operation fixture executes every rewrite operation at k=1,2,3,4,
including code transformed by the real `scripts/register_locals.py`. It compares
x1/x2 against output captured from the pre-change implementation and supports
a direct old/new differential against the baseline commit. There are 26 operation
families and 31 synthetic variants, including every counter/ordinal offset and
both timer directions. The committed 62 x1/x2 result digests allow normal CMake
fixture generation without Git history. This checks normal-return register bits,
carry/compare state, memory writes and whether rejection occurs;
it is not a claim of whole-executable or whole-race identity.
Emitted and localized frame-timer loops independently assert every step and
strict 180/zero crossings, while the emitted held AI lottery plus its aligned
update reaches exactly 40. Zero/different deltas and off-grid fallback are
also exercised through emitted code, not just by calling the helper.

Other checks cover applied-clock bits, no-touch x1 clock behavior, rate parsing,
completion requirements, local/network selection, pause/resume, ordinal/counter
carry, pacing transitions, input edges/gestures, TA/GP route sampling, telemetry
and runner/comparator validation. No shader/pipeline/manifest key definition
changed. Tests at all four rates retain shader names
`df6722f1074f9cf8-vs-00000009`, `eea86c3bcf8228a1-ps-00000009`, all 120 pipeline
bytes (XXH3 `733c6b847ae3277d`) and manifest bytes (XXH3 `6f81fa5a790994bd`).
The guest header still includes neither `settings.h` nor `Windows.h`.

Full input/state/detector byte digests retain x1 `6f404c6d47740152` and x2
`7b78484cf927b46b`. Existing x2 comparator result dictionaries match the old
module in twelve complete/incomplete/noise/tolerance cases, and the `--x2`
interface and report keys remain unchanged.

The final broad Python run passed **160 tests, with three discovery skips**:
the existing input/scheduler checks requiring a worktree-local `private/raw`
directory, and the manifest-tool class requiring a CTest-supplied executable.
Logic-rate body/data pins were checked separately against the designated
read-only generated instructions and prepared image. The hook ABI guard and
`git diff --check` passed.

Direct host compilation covered `logic_rate.cpp`, `runtime.cpp` and `main.cpp`
with import metrics both on and off, `imports.cpp`, `nui_input.cpp`,
`nui_hooks.cpp`, `graphics_backend.cpp`, and `live/backend.cpp`. Headless
executables passed for logic-rate state/clock, input bytes/timing, shader keys,
telemetry, input routes, GP routes, frame skip, pacing simulation, the render
queue and the linked NUI hooks. The NUI-hook link used rebuilt affected sources
and existing read-only non-guest libraries, without a guest library or game.
Commands and logs are retained in `build/x34-root/`, `build/x34-input/`,
`build/x34-tools/` and `build/x34-guest/`.

Guest-side host fixtures passed for hooks, riders, course, visual, round 3,
round 4, the standalone x3/x4 golden test and the direct historical differential.
The standalone guest header passed with the real fast-memory helper macros.
All **80 bodies containing rewrites** were transformed by the actual register
localizer and compiled together with strict floating-point settings; the full
110-body pin set was validated. This is a direct object compile, not a production
guest/game link or runtime coverage of every pinned instruction site.

## Owner's next runs and expected differences

After the owner regenerates/builds the guest and game executable in this
worktree, run fresh repeats with the same save, route and warm cache:

```powershell
.\tools\logic_rate_run.ps1 -Name x3a -Rate 3 -Seed "<save-seed>" -Image "<private-image>" -Assets "<private-assets>" -CacheSource "<warm-cache>"
.\tools\logic_rate_run.ps1 -Name x3b -Rate 3 -Seed "<save-seed>" -Image "<private-image>" -Assets "<private-assets>" -CacheSource "<warm-cache>"
.\tools\logic_rate_run.ps1 -Name x4a -Rate 4 -Seed "<save-seed>" -Image "<private-image>" -Assets "<private-assets>" -CacheSource "<warm-cache>"
.\tools\logic_rate_run.ps1 -Name x4b -Rate 4 -Seed "<save-seed>" -Image "<private-image>" -Assets "<private-assets>" -CacheSource "<warm-cache>"
python tools\logic_rate_compare.py --x1 build\logic-rate-runs\x1a build\logic-rate-runs\x1b --x3 build\logic-rate-runs\x3a build\logic-rate-runs\x3b --output build\logic-rate-runs\compare-x3.json
python tools\logic_rate_compare.py --x1 build\logic-rate-runs\x1a build\logic-rate-runs\x1b --x4 build\logic-rate-runs\x4a build\logic-rate-runs\x4b --output build\logic-rate-runs\compare-x4.json
```

The two x1 baseline directories must also be fresh captures of this build.
Use `--x2`, `--x3` or `--x4` separately; report keys follow the chosen rate.
Time Attack receives numerical reports with explicit user tolerances. Grand
Prix requires behavior checks for opponents, attacks, rank, finish and crashes,
not equality of ring counts or trajectories. Use the existing documented GP
route only after verifying its menu/intro timing in the game.

When hardware keeps up, input/continuous-motion sampling can become finer at
180/240 updates per second. Nominally gated effects/decisions retain their
60-Hz cadence. Interpolation is off during accelerated races. The display may
show more distinct states when refresh and throughput permit, or fewer drawn
states under catch-up. Smaller integration steps can visibly change contacts,
paths, jump/launch timing and gesture-event timing; equality with x1 or x2 is
not claimed.

Expect roughly 3x/4x the per-step simulation work versus x1, or 1.5x/2x versus
x2, before accounting for nominal gates, skipped draws and the new timer
correction cost. Telemetry emits roughly 3x/4x as many racing rows as x1 and
adds corresponding validation/I/O. The step budgets are about 5.56/4.17 ms.
These are scaling expectations, not measured production costs; neither rate
is promised to keep up on the i7.

Only game runs can settle full-race completion, actual latency/throughput,
same-machine Tag/Relay behavior, pause/restart and scene transitions, rendering,
audio/sensor scheduling, and all-course AI/item/contact behavior. Existing
read-only loop evidence reports a lagging x2 capture with different results;
headless fixed-step pacing tests do not prove that falling behind wall time
preserves the game's entire result. The comparator retains its lag warning.

The open Time Attack ring differences and the 62.117-second speed event were
not pursued or claimed fixed. The prior unresolved route/item/countdown owners
in the prior round remain unresolved (historical evidence in git history). No production guest/game link or
game run was performed by the agents.
