# Logic-rate telemetry, this round

Path convention: repository files use repo-relative paths; `<repo>` is the
local worktree root. Other `<...>` paths label historical, operator-supplied
local inputs or tools, not bundled files. Replace them before using commands.

## Round 3: preserve the finish at the completed-step boundary

Read-only operator runs `wt-rate/build/logic-rate-runs/x1a-r1` and `x1b-r1`
both leave phase 11 at game time `235916.684665680` ms and report
`BOOT stop=race-window-interrupted`. Each CSV retains 14,148 complete racing
rows through `235800.0179901123` ms, followed by an unterminated partial row;
neither contains an authoritative finish. The two captured x1 prefixes have
maximum position difference `0.768933882621102`, with zero ring/rank/lap
differences. These old-build runs establish the harness failure, not round-3
correctness.

The measured Time Attack finish flag is set **before** phase 11 ends. Original
image data at `8224B7A4+11*4` selects `8224BC9C`; controller table
`8219EB78+80` selects `8224A858`. That callback calls `82259908`, whose
virtual slots +12/+16/+20/+8 in table `8219F67C` run lap update `8225C9B8`,
rank update `8225CE00`, finish `8225CE38`, and result predicate `8225C990`,
in that order. `8225CE38` stores controller+88 at record+808, calls
`82280E68` (finish bit store `822812A8`), and snapshots rings at rider+2184
before returning. Only afterward does `8224BD6C` store controller phase 12.
The image was read from `<private-image>`; the
instructions were read from the designated `core-live` generated directory.

The old present hook aborted after this phase transition but before the next
completion-barrier/clock sample. With telemetry enabled, the present hook now
lets that boundary run. Telemetry writes and flushes the authoritative finish
row there, then exits with the existing successful `measurement-complete`
reason. A phase exit without a valid finish remains an interrupted run. No
guest calls, clocks, input, game state, keys, or normal x1 behavior change;
the old present stop is retained for measurements without telemetry.

The runner waits for a successful process exit and drains its final log bytes,
including when the process exits between polls. It requires both the validated
finish line and `BOOT stop=measurement-complete`, with exit code zero. The
comparator retains first-divergence evidence from unfinished runs, names each
missing authoritative finish explicitly, and reports when it discarded an
unterminated last CSV row. It still rejects missing steps and malformed
complete rows.

Direct low-priority clang-cl builds passed for `runtime.cpp` and
`graphics_hooks.cpp`, each with and without metrics, using fast versioned
memory and the read-only generated headers. The CORE_GUEST=OFF
`race_telemetry_test` passed, including phase-12 finish, false-finish rejection,
and x1 serialization. Nine comparison tests passed, including incomplete-run
first divergence and truncated/phase-exit CSV fixtures. The no-process
`tests/test_logic_rate_runner.ps1` fixtures passed for an already-exited
process and a finish line arriving before exit; the runner AST parsed cleanly.
The operator must rebuild and rerun to confirm the actual final sample and
clean exit; no game, Ninja, or Xenia was run here.

Implemented in the logic-rate worktree. No game, Xenia, Ninja or generated guest
rebuild was run. The Dolphin Resort route remains an **unrun full-race
candidate** until the supervisor obtains an authoritative finish. Holding
forward may need course-specific steering; a 600-second script expiry is never
a finish.

## Files and behavior

- `src/runtime.cpp`, `src/race_observer.h`: optional
  `CORE_LOGIC_TELEMETRY=<CSV path>` observation at the following clock boundary,
  after the previous step's tasks and before publishing the next rate. Uses
  the completed controller's stored time/rate, independent of draw/present
  cadence. Disabled by default. Checks guest mappings, never invokes guest
  functions or writes guest memory. Emits `LOGIC_TELEMETRY finish ...` only
  from the validated finish flag, completed-lap condition and finish snapshot.
  Output buffers flush at phase/finish changes and each game second.
- `src/race_telemetry.h`: one local standard rider's authoritative record,
  positions, rings, zero-based guest rank converted to one-based rank, lap
  history, and finish snapshot. Unsupported aggregates/fields produce empty
  columns plus an explicit issue; they cannot become zeros and pass comparison.
- `src/race_progress.h`: validates `300*k` countdown updates, `1000/(60*k)`
  elapsed milliseconds per step, and a stable rate. The first unpaused
  countdown observation must already include one complete step at that rate.
  Existing x1 serialization is byte-for-byte unchanged; x2 uses schema 2 for
  the preexisting gameplay-progress text writer. New telemetry CSV has its own
  schema 1.
- `tools/logic_rate_compare.py`: reads four CSV files (or run directories),
  prints x1-versus-x1 noise first, compares both x2 runs with the first x1,
  and reports x2-versus-x2 repeat noise. Positions interpolate at x1 game
  timestamps; rings/rank/lap are held discrete values. Finish and per-lap
  differences use authoritative snapshots. Phase sequence and matching
  occurrence timestamps are compared as well. The first overall divergence
  gives game time and the fields that diverged. Exit 0 means within observed
  noise, 1 means divergence, 2 means missing finish/unstable phase baseline or
  rejected telemetry. Two x1 repeats give an observed baseline, not a
  statistical confidence bound.
- `tools/logic_rate_run.ps1`: operator-only runner, executable and all outputs
  in this worktree, the same save seed restored independently for each run,
  one shared warm cache copied from the benchmark (or core-live fallback),
  isolated/restored `CORE_*` environment, executable/route hashes, and no
  acceptance from a timed stop. It drains final logs and requires an
  authoritative finish followed by the clean completed-step exit.
- `scripts/input/dolphin_full_race.txt`: P01's Dolphin Resort menu sequence
  followed by 600 game seconds holding the same positive forward stick.
  `scripts/input/dolphin_full_race.plan` is an optional existing-gfxrun plan;
  the new runner avoids gfxrun's fixed core-live executable directory.
- `tests/race_telemetry_test.cpp`: guest-memory fixture, malformed-record
  rejection, stale HUD clock not being a finish, actual finish/lap/rings/rank,
  exact x1 text serialization, and k=1/2/3/4 countdown/race/pause contracts.
- `tests/test_logic_rate_compare.py`: game-time alignment, repeat-noise
  baseline, first divergence, results, incomplete runs, phase mismatches,
  invalid/missing/skipped samples, and different race configurations.

## Static field evidence

Read-only generated input was
`<original-generated>`. No No Kinect Patch
code was read or copied. Upstream `race_hud_owners.h` was read for semantic
HUD-owner labels only; field recovery below is from original generated code.

| Quantity | Source and evidence |
|---|---|
| Live game milliseconds | Controller+88, timer at +48 advanced by `8224A858 -> 824B2FC0` in phase 11. |
| Countdown milliseconds | Controller+280, timer at +240; phase 10's virtual +76 update. |
| P1 identity | First initialized rider in `[83E52FDC]+36/+40`, checked against planned count+20. Rider+3324 indexes `[83E52F84]+4/+8`; standard aggregate vtable `821A4CE4`, record vector+76/+80 must contain exactly one 880-byte record, record+0 must match rider+2460. |
| Position | Rider+288/+292/+296 world vector; not skeleton coordinates or screen coordinates. |
| Rings | Rider+2180. `82280570` writes/clamps the count (100 normally, 999 in special modes); `822808E8` adds a pickup amount to this field. `82401580` renders its decimal digits at `82401798..82401868`, while rider+2464 selects gear level. Finish owner `8225CE38` snapshots rings to rider+2184. |
| Rank | Record+856 is the zero-based placement. `82266160` sorting starts r28=0, writes it at `8226629C`, increments after selecting each finisher; `823B8E98` reads this field. CSV adds one and keeps rank constrained by initialized entrant count. |
| Lap counter/history | `8225C9B8` changes raw lap+844 at course-line crossings; max attained lap+852 prevents duplicate lap records after a backward crossing. `8225CC54` stores the controller's cumulative time at `record+lap*8`; lap 1 initializes record+8=0, lap 2 is the first completed lap. CSV differences consecutive cumulative times, up to the record's 98 safely addressable completed laps. |
| Finish | `8225CE38` requires lap+844 > root+148 and unset rider+2208 bit 0x4000, writes live elapsed to record+808, and calls `82280E68`; `822812A0` sets the 0x4000 bit. Telemetry requires the bit, completed lap count, and positive finite snapshot. A phase exit alone is not a finish. |

The reader deliberately retains the existing **one local standard rider**
measurement contract. Same-machine multi-player x2 selection is separate;
team/relay aggregates and additional riders are not yet authoritative
telemetry. Unsupported output is rejected by the comparison tool.

## Important countdown boundary

`8224B750` can enter phase 10 and perform its first countdown update within
the same invocation: `8224BAC0` sets r11=10, `8224BAC4` stores phase+8, setup
work follows, then `8224BC0C` calls the countdown update through virtual +76.
Simply detecting phase 10 at the next clock publication is one step too late.
The clock reader predicts the phase-8 transition from the original readiness
predicate and publishes x2 before that update starts. An unknown readiness
callback keeps x1. The observer does not permit a deferred zero-delta update;
that would add common rider/event work before the countdown. x1 goes through
the original path unchanged.
The comparator reports phase-10 entry before its first completed update,
so both rates put countdown entry at -5000 game milliseconds.

## Completed-step sampling boundary

`82211D9C -> 824A0458 -> 824A00C8` dispatches the task phases. Phase 1 calls
`8249F048`, which waits for all three workers at `8249F110` before returning.
The app then runs ancillary/input service `82212C18` and clock `824BB868`,
whose `824BB8F4` call publishes through the existing `824B1588` wrapper.
`race_step_completed()` samples at this boundary, before `logic_rate_clock`
changes the active rate. It uses the previous completed controller observation;
the first countdown half-step and final race step retain their previous rate.

Sampling directly at the controller epilogue was insufficient evidence of a
complete world update: common `8228A0B8` only copies the rider position into
history, while rider `8227E4E0 -> 822AB3B0` performs physics as a task. The new
boundary includes all completed task phases. Existing controller progress and
input anchoring remain at their original hooks. The CSV emits each observed
tick once; phase changes without a new tick are retained. A destroyed/replaced
race object is not sampled through its stale pointer.

If an operator trace is needed to confirm the active dispatch path, capture
entry/exit ordering and thread IDs for `8224C8B0`, `8224E2E0`, `8227E4E0`,
`822AB3B0`, `8249F048`, `824D0150`, and `824B1588` over the first two seconds
of countdown and racing. At each `824B1588`, capture controller+8/+88/+280,
rider+288/+292/+296, and clock+32/+40/+56/+76. There must be one completed
controller/physics step between successive publications; no task from the
previous step may still be writing when the sample is taken. The CSV itself
rejects missing or non-unit race ticks, but cannot prove worker ordering.

## Checks performed

- Direct clang-cl, below-normal priority: `runtime.cpp` compiled both with
  and without `CORE_IMPORT_METRICS`, C++20, memory backend 4, fast memory,
  live commands, no capture, using the read-only generated headers.
- Direct clang-cl, below-normal priority: `race_telemetry_test.exe` built
  and passed. No guest linkage is required.
- `python -m unittest discover -s tests -p test_logic_rate_compare.py -v`:
  seven tests passed, including actual x1/x2 float-clock countdown entry.
  An initial filesystem-backed temporary test hit the
  sandbox's Windows directory ACL; the test now uses an in-memory CSV fixture.
- PowerShell AST parse of `tools/logic_rate_run.ps1`: passed. The runner was
  not executed, because it opens the game and the supervisor owns game runs.
- `git diff --check` on changed telemetry files: passed (line-ending notices
  only).

## Supervisor sequence after the parent build/test instructions

Use the newly built worktree executable as
`build/l-off/core_logic_rate.exe` (copy/rename the
new `core.exe` there; do not reuse the old core-live executable). Run from
the worktree. No preexisting run directory is overwritten.

```powershell
Set-Location '<repo>'
powershell -NoProfile -ExecutionPolicy Bypass -File tools\logic_rate_run.ps1 -Name x1a -Rate 1 -Seed "<save-seed>" -Image "<private-image>" -Assets "<private-assets>" -CacheSource "<warm-cache>"
powershell -NoProfile -ExecutionPolicy Bypass -File tools\logic_rate_run.ps1 -Name x1b -Rate 1 -Seed "<save-seed>" -Image "<private-image>" -Assets "<private-assets>" -CacheSource "<warm-cache>"
powershell -NoProfile -ExecutionPolicy Bypass -File tools\logic_rate_run.ps1 -Name x2a -Rate 2 -Seed "<save-seed>" -Image "<private-image>" -Assets "<private-assets>" -CacheSource "<warm-cache>"
powershell -NoProfile -ExecutionPolicy Bypass -File tools\logic_rate_run.ps1 -Name x2b -Rate 2 -Seed "<save-seed>" -Image "<private-image>" -Assets "<private-assets>" -CacheSource "<warm-cache>"
python tools\logic_rate_compare.py --x1 build\logic-rate-runs\x1a build\logic-rate-runs\x1b --x2 build\logic-rate-runs\x2a build\logic-rate-runs\x2b --output build\logic-rate-runs\compare.json
```

The runner defaults to 1200 wall seconds total and does not limit simulation
steps. `-Timeout 2400` permits a slower machine more wall time without changing
input, guest delta, or comparison game time. Inputs stop accelerating after
600 game seconds, so a race that needs more game time requires route revision
for all four runs.

Return `compare.json`, all four `logic.csv`, `err.txt`, `frames.csv`,
`inputs.json`, `environment.json`, and `result.json`. A rejection such as
`rider_record`, `solo_aggregate`, or `record_values` needs the first affected
row and the existing `RACE_SAMPLE` / `RACE_UNSUPPORTED` lines. If rings/rank or
finish disagree with the screen, capture the result screen and the last
five seconds of CSV, plus original guest memory for controller+0..352,
root+128..164, rider+2180..2208/+2460..2468/+3324, and its 880-byte record.
These exact fields distinguish layout mistakes from simulation differences.

Expected first genuine x2 divergence is player position or a lap/finish
crossing shifted by one integration step; untouched AI/gimmick/event cadence
can also change rings/rank earlier. No tolerance beyond observed x1 noise
and 1e-6 numeric serialization floor is invented. A missing finish or
unsupported authority is incomplete, never a passing result.
