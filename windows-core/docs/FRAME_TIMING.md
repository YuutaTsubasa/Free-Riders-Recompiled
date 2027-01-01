# S1 batch 4 frame timing

Every finding below is labelled **measured**, **derived**, or **guessed**.
Derived findings come from the pinned original image/generated instruction
comments and the read-only upstream fcf9b77 reference. They are not runtime
observations of a core title loop.

## Loop and presentation boundaries

- **Derived:** `sub_82211798` contains the main application loop. Its back edge
  is `0x82211EE4 -> 0x82211C24`. Initialization through `sub_82498C48` precedes
  that loop. The frame dispatch calls `sub_824A0458` at `0x82211D9C`.
- **Derived:** `sub_824A0458` is the task manager; `sub_824A00C8` dispatches task
  phases. Upstream `src/race_task_hooks.cpp:19-25` identifies logic methods at
  vtable offsets 4 and 8, with jobs dispatched through `sub_8249F048`, and draw
  method offset 12 through `sub_822980C8`. These identify separate entry points,
  rather than proving that all draw work can safely be skipped.
- **Derived:** `sub_824E65A0` is the front-buffer resolve/present entry. The
  ordinary wrapper `sub_8249BC40` calls it at `0x8249BC6C`; another caller is
  `sub_82828A80` at `0x82828E30`. The original body saves viewport
  state, resolves through `sub_824FAB08` at `0x824E6650`, and submits commands
  through `sub_824F8720` at `0x824E6674`. Upstream replaces this present entry
  in `src/guest_graphics_hooks.cpp:538-548`.
- **Derived:** update and present have separate callable entries. Independence
  is narrower: upstream's stage task example (`race_task_hooks.cpp:78-91`)
  performs area selection during drawing, which affects subsequent logic.
  A higher refresh rate therefore needs a dependency audit, not simply an
  extra present or omission of every draw task.

## Time sources and call sites

| Basis | Source | Original sites / behavior |
|---|---|---|
| Derived | PPC time base (`mftb`) | `0x824DAEE0`, `0x824DAEEC`; `0x824E578C`, `0x824E5804`; `0x824E58F0`, `0x824E5A10`; graphics sites `0x824F4424`, `0x824F4448`, `0x824FE934`; additional SDK/movie sites exist. |
| Derived | Performance frequency | `0x82A6FE44`, `0x824E5900`, `0x82502770`; the pinned import inventory has `KeQueryPerformanceFrequency`, but no `KeQueryPerformanceCounter` import. QPC-style counter reads use `mftb`, not a missing counter binding. |
| Derived | System time | `0x82A70798`, `0x824D9B8C`, `0x824D9DB0`, `0x824D9E88`, and the tail thunk `0x824DB348`. Boot also records outer caller `0x82A68DA8` through that tail thunk. These are not evidence that each runs once per frame. |
| Derived | Graphics interrupt registration | `0x8250121C` and `0x825016D0` call `VdSetGraphicsInterruptCallback`. Delivery and any simulation dependency remain unmeasured in core. |
| Derived | Clock constants | `0x82180898` contains float `60.0`; `0x82196A34` contains float `1/60`; `0x82196AF4` contains float `1000.0`. Clock initialization `sub_824B1310` stores rate at `+12`, seconds/frame at `+16`, scale at `+20`, integer denominator `16666` at `+28`, and rate byte `60` at `+88`. |
| Derived | Per-update counters | `sub_824B1460` increments clock `+76` at `0x824B14A8`; `sub_824BB868` has the corresponding update path. `sub_824BB718` and `sub_824BB7C0` advance clock counters `+56/+60/+64` by one or the configured byte at `+89`. |

- **Derived:** core supplies a monotonic 49,875,000 Hz time base in
  `src/runtime.cpp`; its frequency import returns the same value. System time
  uses a host FILETIME anchor plus elapsed steady-clock time. This avoids host
  wall-clock adjustments changing guest elapsed time after initialization.
- **Derived:** an optional `CORE_IMPORT_METRICS=ON` build counts import calls
  and reports count and calls/second since import initialization. It is off by
  default; default import dispatch has no counter increment. Inline `mftb`
  reads are not imports and are not included in those counts.

## GPU work-completion callbacks

- **Derived:** InsertCallback `sub_824F8AD8` queues the routine in r5 and
  context in r6 on the validated device. The null Present completes its
  detached FIFO after pacing and invokes each original callback with r3 set
  to that context, preserving the complete PPC context on normal and
  exceptional exits. The reference is upstream
  `guest_graphics_hooks.cpp:654-666,2177-2190`; it describes the movie
  player's three-frames-in-flight limit and its wait for these completions.
- **Derived:** this models completed GPU work at the existing graphics
  boundary. It is distinct from `VdSetGraphicsInterruptCallback` registration
  and does not synthesize vblank delivery or write a movie-finished state.
  Callbacks inserted by a running callback are deferred to the next Present.

## Audio time source

- **Derived:** the null render clock is independent of the Present deadline:
  256 samples at 48,000 Hz give one request every 5.333333 ms. The host pump
  sleeps on a high-resolution waitable timer; it does not count render frames.
  Register is reached at `0x8272B070`, callback `sub_8272AE10` unwraps the
  registered context and tail-calls original `sub_8272AC40`.
- **Derived:** that original callback waits on two embedded events at
  `0x8272ACBC`. On the buffer-ready path it arranges 256 samples for each of six channels,
  submits at `0x8272AD10`, then atomically increments the owner's 64-bit `+56`
  counter at `0x8272AD20..0x8272AD28`. This is a sample-request counter, not a
  Present counter. A movie consuming this source can remain at real time
  while a forced one-step-per-Present game clock slows down. The reached
  movie clock is traced separately below; it uses the time base.
- **Measured:** step 33 requested/submitted 92 buffers in 0.488675 seconds:
  23,552 samples, approximately 48,195 samples/second (derived from those
  measurements). This is a short startup interval, not a sustained audio-rate
  acceptance run. The null driver does not output sound or implement XMA
  decoding. Its reached XMA register backing follows upstream
  `diagnostic_main.cpp:4833-4837`: ordinary zeroed RAM, decoder absent.

- **Derived:** the original audio callback can block waiting for the guest
  mixer. The pump waits for it to return and bounds catch-up work, so a
  48 kHz timer target does not guarantee that submission throughput is
  maintained during decoder loading or host contention.
- **Measured (decoder loading, step 51):** 10,213 submitted buffers in
  97.418392 seconds contain 2,614,528 samples, about 26,838 samples/second
  (derived). This is a loading/decoder run stopped on an instruction, not
  an accepted steady title-loop audio-rate measurement.

## Delta propagation

- **Derived:** the original delta routine is `sub_824B1588`, called at
  `0x824B1500` and `0x824BB8F4`. It divides the sampled integer interval by
  clock `+28`, adds one, applies scale `+20`, and writes normalized frames to
  `+40/+52`. A positive forced step at `+4` replaces `+40` at
  `0x824B1614`. It then writes seconds to `+36` and milliseconds to `+32`,
  using the `1/60` and `1000` constants. `+44/+48/+52/+92` retain the
  unforced diagnostic result; `+91` reflects whether the applied step exceeds
  the scale. These are distinct applied and sampled deltas.
- **Derived:** the reference identifies the race clock as `0x83E53810`,
  vtable `0x821AAA50`, forced step `1.0`, rate `60.0`, seconds/frame `1/60`,
  scale `1.0` (`src/race_frame_clock_hooks.cpp:44-91`). The original image's
  vtable `+8` resolves to `sub_824BB868`. With those settings, every invocation
  supplies exactly one normalized frame and `1/60` second regardless of host
  time. This establishes the reference's recognized race configuration, not
  the live core title configuration. Original initialization at `0x824B1350`
  sets `+4` to zero; a later configuration selects the forced step.
- **Measured:** step 18's first present reports clock `+4=0x3F800000` (1.0),
  update count `+76=1` and frame count `+56=1`. Applied deltas are still zero
  at that first sample. This establishes the later selection of forced step
  one in core, but one present cannot measure clock speed.
- **Derived:** the reference's elapsed-time override changes all three
  applied fields (`+32/+36/+40`) together because simulation and animation
  consume them. Core does not port that override. A complete list of concrete
  physics consumers has not yet been traced in core; the reference alone
  does not prove every subsystem is delta-driven.
- **Derived:** concrete original clock consumers include `sub_824B08C0`
  (`0x824B0A6C`, reads normalized `+40`), `sub_824C2DF0`
  (`0x824C2E9C`, adds seconds `+36` to an accumulator), `sub_824C5BB8`
  (`0x824C5C70`, reads seconds), `sub_824C6218` (`0x824C632C`, subtracts
  seconds from object `+1016`), and `sub_82275428` (`0x82275468`, subtracts
  normalized frames from object `+8`). Each obtains manager `+24` after
  `sub_82211440`. Timer `sub_824B2FC0` compares milliseconds `+32` at
  `0x824B2FF8` and `0x824B3018`. These trace actual loads and arithmetic;
  their object/class names have not been recovered.
- **Derived:** the physics example in upstream `race_scripted_motion_hooks.cpp`
  and `race_scripted_motion.h` identifies `sub_822AB3B0`: motion mode `+2392=1`
  adds the vector at physics `+256` directly, while gravity already includes
  elapsed frames. Its reference correction scales only that input by clock
  `+40`. This is evidence of mixed per-frame and delta-scaled physics even
  within one routine, so globally scaling a clock is insufficient. Core does
  not port the correction or claim that a race has exercised it.
- **Derived:** UI timeline wrapper `sub_824AE2A0` evaluates the current frame
  via virtual method `+68` at `0x824AE3A4`. Timeline advance
  `sub_824AE728` increments its integer position at `0x824AE754` and wraps at
  its authored length. The reference treats those timelines separately from
  clock `+40` (`race_frame_clock_hooks.cpp:94-153`), so scaling the race delta
  alone does not establish correct UI animation speed.
- **Guessed:** other animation systems and game timers may use a mixture of
  elapsed deltas and frame counts. Their consumers and pause behavior still
  require runtime tracing before an S5 implementation can be specified.
- **Measured (synthetic fixture):** `tests/frame_clock_test.cpp` calls the
  actual generated `sub_824B1588`, with sampled intervals 1000 and 33333,
  denominator 16666, scale 1 and forced step 1. Both produce applied `+40=1`
  and `+36=1/60`, while sampled `+52` differs. With forced step zero and
  interval 33333, the same original routine produces three normalized frames
  (`floor(33333/16666)+1`), not two. This verifies the branch and quantization;
  it does not measure live interval units or the title's selected settings.

- **Measured (loading, step 38):** clock samples at wall 1.001406 and
  2.002044 seconds report updates/frame counters 61 and 121, forced-step
  bits `0x3F800000`, applied frames `0x3F800000`, and seconds `0x3C888889`.
  The 60 updates advance approximately one game second in 1.000638 real
  seconds (derived). The title observer remains zero. This demonstrates the
  loading loop's one-step-per-Present clock, not a title or race observation.

## 30 Hz headless experiment

- **Derived:** `CORE_ANALYSIS_30HZ=ON` changes only the null backend's pacing
  interval to `1/30` second and identifies that rate in its HEADLESS report.
  The option is off by default; the default remains `1/60`. No clock override,
  game-function instrumentation or extra default hot-path branch is added.
- **Guessed:** if the reference's forced-one-frame race clock is reached and
  updated once per present, 30 presents/second will advance that clock by
  0.5 game seconds per real second. A timer based on the monotonic time base
  can instead retain real-time speed. This prediction is not an experiment.
- **Measured:** successive-stop runs present frames and execute the original
  audio callback, but step 64 remained in movie state 8.
- **Deferred by user (2026-10-29):** performance measurements and the 60/30 Hz
  comparison have not been performed. The host remained fully loaded with
  core stopped; the user requested movie diagnosis without waiting for quiet.
  The half-speed prediction above remains unverified.

## Measurement boundaries

- **Derived:** the opt-in `CORE_IMPORT_METRICS` build observes the original
  `sub_8244F880` when its virtual update returns through `call_indirect`.
  It preserves the original call and register effects, then samples the input
  object's `+4` state. Upstream `nui_hooks.cpp` identifies states 7..10 as
  title/movie waiting; state 10 is the title awaiting START. No direct calls
  to this function exist in the raw generated bodies. The acceptance timer
  requires state 10 continuously and restarts when that state changes.
- **Derived:** clock/title reports occur at most once per second at Present;
  all title observation and the acceptance timer compile out by default.
  `title` is the observed title object, not global `0x83E52F8C`. Batch 6A
  verifies the latter as the race object (see below); the earlier hand-cursor
  description was incorrect.
- **Derived:** `guest_frame_qpc_ms` measures wall work from the previous
  pacing wake to entry to the next Present, including guest waits.
  `guest_frame_cpu_ms` separately samples the presenting native thread's
  kernel plus user `GetThreadTimes`, between those same boundaries. Neither
  includes the explicit null-backend pacing sleep. The first Present has no
  preceding frame sample. A changed presenting thread fails measurement.
- **Derived:** CPU sampling is enabled only with `CORE_IMPORT_METRICS`.
  Windows CPU accounting is quantized; zero per-frame CPU samples do not mean
  that frame did no work. The process and retained per-thread cumulative CPU
  totals provide the complementary aggregate measurement. The QPC metric
  must not be presented as CPU time.

## Evidence limits

- **Derived:** instruction addresses here are recovered from function entry
  addresses and one four-byte address per original instruction comment, and
  checked against direct-call LR values and original image constants. Source
  line numbers change when generation changes; guest addresses do not.
- **Derived:** no game-clock setting or gameplay timing override was added
  for this analysis. The explicit 30 Hz option changes backend pacing only.
  Static extraction lives in ignored private working files; the only compiled
  analysis controls are the two explicit build options described above.

## Batch 6A input and race boundaries

- **Verified from code:** current-image `82246818` retains its incoming object
  in r30 and publishes it at `0x83E52F8C` at `82246880`. It exists during loading;
  nonzero alone is not a race-ready predicate. Image vtable `8219EB78+4` contains
  `8224C8B0`, whose original body forwards to `8224B750`.
- **Verified from code:** `824BB868` increments clock+76 and calls `824B1588`
  at `824BB8F4`. `824B1588` publishes applied seconds at +36 and frames at +40.
  Script sampling follows that original calculation only for clock `83E53810`,
  with exact 1000-tick steps and checks for the known 1/60-second/one-frame values.
  It is not in Present. The original `82212C18` input update calls Kinect manager
  `82438930`, then input update `824920F8`; the latter calls `82494658` at
  `82492190`. Speech is published after that original recognizer clears its word.
  Live cadence and complete game input-to-physics latency remain unmeasured.
- **Derived:** menu_ready latches after the original title reports state 10.
  race_begin latches after the verified 300th countdown update (phase 11,
  elapsed zero); each section starts at the next logical input sample, once.
  Entering race_begin retires remaining menu events. No replay occurs on reentry.
- **Verified from code / derived contract:** the old tree's solo_fixed_v1
  observer maps to this image: mode 4, controller phase 10 countdown / 11 race,
  countdown double at +280, elapsed double at +88, pause owner +2088/byte +123.
  The original HUD getter `823B8D68` reads `[aggregate+76]+808` into f1; its
  actual returned value is logged separately as PLAYER_PROGRESS. Static checks
  and synthetic tests do not constitute a live race observation.
- **Derived:** CORE_RACE_MODE=1 (metrics builds) permits requested pacing only
  in an advancing, unpaused race; bootstrap/loading/countdown remain 60 Hz.
  CORE_RUN_SECONDS then requires both continuous wall and game time. Optional
  CORE_RACE_TICKS measures an equal fixed simulation interval, not a 60-second
  wall soak. Pauses/exits invalidate the window; the harness rejects restarts.
  See LOGIC_RATE_NEXT.md for the supervised-run workflow and outstanding acceptance.

## Time-base instruction inventory

**Derived:** all 35 `mftb` sites found in the current generated bodies are listed below. This is a static inventory, not a dynamic frequency measurement.

| Basis | Function | Guest instruction |
|---|---|---|
| Derived | `sub_824DAEE0` | `0x824DAEE0` |
| Derived | `sub_824DAEE0` | `0x824DAEEC` |
| Derived | `sub_824E5760` | `0x824E578C` |
| Derived | `sub_824E5760` | `0x824E5804` |
| Derived | `sub_824E5880` | `0x824E58F0` |
| Derived | `sub_824E5880` | `0x824E5A10` |
| Derived | `sub_824F4400` | `0x824F4424` |
| Derived | `sub_824F4430` | `0x824F4448` |
| Derived | `sub_824FE8C8` | `0x824FE934` |
| Derived | `sub_82727830` | `0x82727954` |
| Derived | `sub_82727A30` | `0x82727B48` |
| Derived | `sub_827281B0` | `0x8272821C` |
| Derived | `sub_827286D0` | `0x827286F8` |
| Derived | `sub_827286D0` | `0x827287B0` |
| Derived | `sub_82767148` | `0x827672F8` |
| Derived | `sub_827697C8` | `0x827697E8` |
| Derived | `sub_8276A650` | `0x8276A6C0` |
| Derived | `sub_8276A650` | `0x8276AFD8` |
| Derived | `sub_8276C020` | `0x8276C0D4` |
| Derived | `sub_8276C020` | `0x8276C284` |
| Derived | `sub_8276C020` | `0x8276C3E4` |
| Derived | `sub_8276C020` | `0x8276C414` |
| Derived | `sub_8276D160` | `0x8276D3A8` |
| Derived | `sub_8276D490` | `0x8276D4C8` |
| Derived | `sub_8276D838` | `0x8276D870` |
| Derived | `sub_8276E0F8` | `0x8276E184` |
| Derived | `sub_8276E0F8` | `0x8276E350` |
| Derived | `sub_8276EDD8` | `0x8276EE04` |
| Derived | `sub_8276EDD8` | `0x8276EF64` |
| Derived | `sub_8276EF90` | `0x8276F4A0` |
| Derived | `sub_8276FF90` | `0x8276FFB0` |
| Derived | `sub_82770428` | `0x82770448` |
| Derived | `sub_827707B0` | `0x827708B8` |
| Derived | `sub_82787C98` | `0x82787D6C` |
| Derived | `sub_82787C98` | `0x82787D8C` |

## Reached movie clock and completion

- **Measured/derived (step 65):** title state 8 waits for decoded-output EOF
  via `8244FCDC -> 8243A820`, completion byte `+20`, and EOF comparison
  `8243A7A8..8243A7BC`. The decoded timestamp at player `+288` advanced
  from 133 to 2202 ms while the original video worker remained active.
  Empty decoded output produces `0x166600E8`; no real EOF was observed.
- **Derived:** reached clock comparison `sub_8281D578` sources time from
  `sub_8281D728` (calls time-base reader `sub_824DAEE0` at `0x8281D740`,
  millisecond conversion at `0x8281D75C`), not an XMA decoded-sample counter. The separate title
  `+204 >= 60` condition is an input/gesture accumulator written at
  `0x82451698`, not an elapsed-time movie fallback. These are historical
  observations; the original boot evidence remains in git history.

## Functional title observation after movie bypass

- **Measured (step 67):** with `CORE_MOVIE_FINISHED=1`, the original title
  stayed in state 10 and presented for at least 65 continuous seconds before
  the diagnostic timer ended the run with exit 0. Samples at wall 112.406342
  and 175.904058 s report frames/clock updates 4892 and 5812. Both have
  forced step/applied frames `0x3F800000` and applied seconds `0x3C888889`.
- **Derived:** those 920 updates apply approximately 15.333333 game seconds
  across 63.497716 real seconds under this uncontrolled host load. This is
  observed fixed-step behavior in the title, not a 30 Hz experiment or a
  quiet-machine performance result. The 30 Hz prediction remains untested.
- **Derived:** final CPU/import reports cover startup plus title, not an
  isolated steady-title interval. Performance acceptance remains deferred.
