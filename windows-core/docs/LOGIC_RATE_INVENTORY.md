# Logic-rate inventory: stage 0

Path convention: repository files use repo-relative paths; `<repo>` is the
local worktree root. Other `<...>` paths label historical, operator-supplied
local inputs or tools, not bundled files. Replace them before using commands.

Historical stage-0 report. The user overruled its stop decision; stages 1/2 and
targeted internal stage-3 adaptations are now implemented for supervised runs.
See [LOGIC_RATE_NEXT.md](LOGIC_RATE_NEXT.md) for current status and commands.
The measurements and unresolved-system inventory below remain evidence.

2026-11-05. Worktree `<repo>`, branch `logic-rate`, base
`c2efd9dc6b785aa00bf8b82ef7badcddd6df30c9`. Plan read first:
`<local-plan>/LOGIC_RATE_LOOP.md`.

**Decision: stop before stage 1.** A fixed half-step clock is technically
possible, but the recovered update boundaries do not support a correct x2 race
by changing the clock and gating whole functions. Two verified mixed-update
routines below defeat that implementation; a third boarding path has unresolved
displacement units. This is a no-go for exposing a
working `logic_rate=2` option now, not a proof that adapting the game is
impossible. Targeted internal adaptations and dynamic evidence are needed.

No production source, setting, cache key, shader key, pacing driver or
interpolation code was changed. No `CORE_LOGIC_RATE` setting was added. Stage 1
and its requested comparison tool are deliberately deferred under the stop
condition. An executable that ignores `CORE_LOGIC_RATE=2` is still x1; running
that command would not test x2.

## Evidence and completeness

Labels used here: **static** means current host source or recovered generated
instructions; **historical** means an existing report, not a new measurement;
**derived** means a consequence of that evidence; **unknown** means not proved.
No live game or emulator was run for this inventory.

The generated input is the read-only
`<original-generated>`. Instruction addresses,
rather than generated C++ line numbers, identify guest operations. This input
is not claimed to have been regenerated from this worktree's HEAD.

The per-round address-level census, extraction evidence and diagnostic scanner
were removed during handoff cleanup and remain in git history. The aggregate
results below are historical. **They are not an exhaustive proof of all
transitive clock readers.**
The scan covers 121 files and finds 1,032 function/load rows, 1,031 unique load
PCs and 524 reader functions. One PC occurs in overlapping generated functions.
Clock methods receiving their pointer as an argument are listed separately in
the appendix, since the scanner deliberately does not infer parameter types.
Register aliases across branches, copied deltas, arguments, virtual dispatch,
stored pointers and loaded game data require further tracing. Unnamed systems
remain unknown rather than receiving a guessed subsystem name. A clock-reader
census also cannot discover every frame-counted routine: such routines may
never read the clock.

The old [FRAME_TIMING.md](FRAME_TIMING.md) and read-only
`<local-reports>/S5_FEASIBILITY_ASTRA.md` supplied leads. Important
counterexamples were checked again in current generated code. Old reports'
upstream conclusions are not represented as a fresh upstream audit. Required
upstream access through `gh api` failed with the configured proxy refusing
connection; no local upstream copy or alternate access route was used.

## 1. What one step actually is

**Static:** the application loop is `82211798`, back edge
`82211EE4 -> 82211C24`. Its important order is:

1. `82211D9C -> 824A0458 -> 824A00C8`: task phases, including job dispatch and
   the task draw phase.
2. `82211DA4 -> 82212C18`: guest input/NUI service and ancillary updates.
3. `82211E58`: app `+116`, virtual method `+8`, reaching clock `824BB868`.
4. Clock service/virtual work includes the present path, then
   `824BB8F4 -> 824B1588` publishes the next applied delta. The host wrapper
   samples input after that original calculation.

Choose step zero immediately after clock publication/input sampling: the next
iteration uses that delta and input, runs tasks/draw, and presents before the
next clock publication. Describing the cyclic sequence as clock -> update ->
draw -> present is useful, but it is not the literal source ordering from the
loop's back-edge label. Instrumentation must preserve that one-step association.

**Historical stack, consistent with static callers:**
`824E65A0 <- 8249BC40 <- 824BB868 <- 82211798`
([HOOK_ABI.md](HOOK_ABI.md), present stack). Wrapper `8249BC40` calls Present at
`8249BC6C`. Current [graphics_hooks.cpp](../src/graphics_hooks.cpp) calls
`device().present`, then completes the detached GPU-callback FIFO while
preserving PPC registers. A callback queued by a callback belongs to the next
frame. Calling Present twice is not two logic steps.

### Pacing and waits

| Mechanism | Current evidence | Consequence for x2 |
|---|---|---|
| Host Present cap | `graphics_backend.cpp` parses `CORE_PACING_HZ` once at device creation; Present waits on a high-resolution host timer. | The cap does not set game dt. At unchanged dt, 120 updates/s would advance two game seconds per wall second. |
| Race catch-up | `live/backend.cpp::race_decide`, `live/race_skip.h::RaceCatchup`, default `step_ms=1000/60`. Its deadline replaces the ordinary cap while active. | Changing `CORE_PACING_HZ` alone does not make a live race's schedule 120 Hz. x2 would require `1000/120` here and corresponding duration-based warmup/probe policy. |
| Original guest limiter | `824BB718/824BB7C0` call `824C58F8(clock+96)` at `824BB778/824BB820`. It can sleep through `824D0148(1)` at `824C59D0` until its timer target. `824D0148 -> 824D27A0 -> KeDelayExecutionThread`; conversion at `824D27C4`, import at `824D27F0`. | Which clock virtual path is active in races is unknown. Its deadline must be traced before claiming 120 steps/s. The host delay binding rounds to at least 1 ms. |
| Task workers | Entry `8249EF00`: dequeue `8249EF3C`, task virtual `+4` at `8249EF60`, done `8249EF6C`, self-suspend `8249EF74`. Dispatcher `8249F048` resumes three workers at `8249F0F4`, waits at `8249F110`. | Completion barriers, not independent 60 Hz loops. A second step must wait for the first step's jobs. |
| Collision/helper workers | Entry `823B60C0`: dequeue `823B6110`, callback `object+168` at `823B6140`, done `823B614C`, suspend `823B6154`. Host generation-aware completion code is in `guest_threads.cpp`; sites in `config/recomp.toml`. | Do not overlap steps or temporarily change a shared clock while workers can read it. |
| Guest vblank | `VdSwap` and `VdSetGraphicsInterruptCallback` remain unimplemented in `docs/IMPORTS.md`; graphics hooks bypass ordinary hardware paths. Original interrupt-registration sites: `8250121C/825016D0`. | No implemented guest vblank delivery found. This does not prove every indirect frame/vblank wait has been identified. Host display pacing is a different mechanism. |

Two complete cycles per 1/60 second would need consistent half deltas, input
sampling each cycle, completed worker barriers, a 120 Hz race schedule and no
remaining 60 Hz guest limiter. Draws may be skipped using the existing recorder
policy. **Do not skip guest draw tasks**: current race skipping suppresses host
draw/clear/resolve recording while retaining guest work and its side effects
(`live/recorder.h`, `live/recorder.cpp`). Task phase boundaries exist, but they
are not a division between exclusively time-aware and frame-counted systems.

An old report connected stage draw `82269638` directly to selector `82272B48`.
Current direct calls to that selector were found inside `82269468`; the old
exact linkage was not confirmed. It is not used as proof here.

### Independent clocks and input

| System | Existing cadence | Required treatment |
|---|---|---|
| Script/live pad | `nui_hooks.cpp::sample_input` follows `824B1588`. `InputSampler::sample` polls live hardware; `poll` returns cached state. Script units are 60,000 ticks/s, currently 1,000/update. | x2 needs 500 script ticks and actual `1/120` input dt per update, preserving one-shot edges and anchors. Do not skip input on unaligned steps. Polling frequency does not establish controller hardware sampling or end-to-end latency. |
| Host gesture bridge | `RaceInput::update` takes seconds but also increments integer counters. `detect` has further per-call work. | Passing smaller seconds alone is insufficient; see section 3. |
| NUI skeleton | Host notification thread sleeps 33,333 microseconds, about 30 Hz. `827707B0` supplies wall-time timestamps. `RaceHands` smoothing uses timestamp differences. | Keep sensor cadence; higher-rate logic consumes the last sensor sample between events. Do not pretend there are 120 new sensor frames/s. |
| Audio | `audio_output.h`: 48 kHz, 256 samples/callback, six source channels. `guest_audio.cpp` pumps independently at about 5.333 ms, bounds catch-up to 32 buffers and can re-anchor after stalls. | Keep the audio clock unchanged. Event/position updates must be correct; an independent mixer clock does not protect against doubled sound triggers or bad positions. |
| Original audio callback | Documented `8272AE10 -> 8272AC40`, buffer wait `8272ACBC`, submit `8272AD10`, sample-request count `8272AD20..28`. | Sample-request count is not a logic frame counter. Sustained quality/underruns require listening and runtime logs. |
| Movie | Documented reached path `8281D578 -> 8281D728 -> 824DAEE0`; time-base call `8281D740`, millisecond conversion `8281D75C`. Current movie service clears nonblocking bit 0 unless explicitly requested, allowing ~29.97 fps decode to block. | Keep menus/story/movie at x1 for an initial race-only option. No movie speed change is justified. |

## 2. Clock fields and readers

**Static:** manager `[0x83E516A0]`, clock pointer at manager `+24`, recognized
clock `0x83E53810`, vtable `0x821AAA50`. Offsets below are decimal.

| Offset / address | Meaning | Class |
|---|---|---|
| `+4 / 83E53814` | Forced normalized frame step; ordinary value 1.0. Positive forced value replaces applied frames in `824B1588`. | Configuration; cannot assume all legacy consumers use applied fields instead. |
| `+12 / 83E5381C` | Nominal rate 60.0. | Also read with counters; changing it globally is not a safe multiplier. |
| `+16 / 83E53820` | Seconds per normalized frame, `1/60`. | Conversion constant. |
| `+20 / 83E53824` | Scale, normally 1.0. | Configuration. |
| `+28 / 83E5382C` | Integer sampled-interval denominator, 16666. | Not a display-rate knob. |
| `+32 / 83E53830` | Applied milliseconds. | Time-aware quantity. |
| `+36 / 83E53834` | Applied seconds. | Time-aware quantity. |
| `+40 / 83E53838` | Applied normalized frames: 1.0 means 1/60 s. | Time-aware quantity, despite its name. |
| `+44/+48/+52 / 83E5383C/40/44` | Unforced sampled milliseconds/seconds/frames. | Diagnostic/raw quantities; changing applied delta does not change them. |
| `+56/+60/+64 / 83E53848/4C/50` | Integer counters and float representation. `824BB718` adds one; `824BB7C0` adds byte `+89`. | Per-call, not fractional game time. |
| `+68 / 83E53854` | Counter read by periodic/modulo consumers. | Frame-domain use verified; complete producer/lifetime meaning unresolved. |
| `+72 / 83E53858` | Float representation of `+68`. | Still frame-count-derived; changing applied dt does not change this conversion. |
| `+76 / 83E5385C` | Update count, incremented at `824BB898`. | Per-call. |
| `+88/+89 / 83E53868/69` | Rate byte 60 / increment byte 1. | Integer configuration. |
| `+91/+92 / 83E5386B/6C` | Applied/sampled step exceeds scale. | Must agree with whichever delta is published. |

Base method `824B1460` increments `+68` at `824B1538` and writes its float
equivalent at `824B1558`; `824BB868` does not contain that increment. The
active virtual path must be observed before claiming those readers' counter
necessarily advances twice as fast. Both methods increment `+76`.

The original formula is effectively
`sampled_frames=(interval/denominator + 1)*scale` with **integer division**;
positive forced replaces applied frames, then seconds and milliseconds are
derived. Clearing forced does not create a continuous elapsed-time clock.
The existing generated-function fixture in `tests/frame_clock_test.cpp`
demonstrates interval 33333, denominator 16666, forced zero -> three frames.
That test requires guest code and was not run in this task.

At x1 the existing `CLOCK_SAMPLE` fields correspond to 1.0, about 16.66666794 ms,
about 0.01666666754 s and 1.0. This confirms the interpretation of the user's
starting facts statically; no new live `CLOCK_SAMPLE` was captured.

### Reviewed consumers, grouped by system

This table names positively reviewed operations. The companion CSV includes
the much larger candidate address set; everything not semantically established
there remains unknown. Reading dt does not make the entire owner time-aware.

| System | Guest address/function and operation | Classification / adaptation |
|---|---|---|
| Player physics | `822AA600`: `+40` loads at `822AA6BC`, `822AA844`, `822AA898`, `822AAAC0`; velocity/gravity arithmetic. Caller `822AB3B0` at `822AB66C`. | Time-aware operations inside a mixed update. Retain half-step evaluation; audit collisions and impulses separately. |
| Player scripted motion | `822AB3B0`: physics `+2332` integer decrement `822AB4B0`, early-return path; mode `+2392=1` directly adds vector `+256/+260/+264` at `822AB840..85C`; timer `+2360` uses clock `+40` at `822AC9E4`. | Mixed. Whole-function parity gating is wrong. Internal displacement/counter adaptation and owner/event ordering are required. |
| Player/boarding | `82370588`: clock `+40` at `82370640` decrements timer `+536`; callback at `82370714`, vector normalization/fixed multiplier `82370754..70`, additions `82370814/8237086C`, component stores `82370828..3C` and `82370888..94`. | Mixed/unknown. No explicit dt factor occurs between callback output and emission, but the callback's vector units are unresolved. Trace its target/output before scaling anything. |
| Launch/gimmick | `8238E7B8`: integers `+3832` and `+3824` decrement at `8238EAB0/8238EBD8`; `+3900` uses clock `+40` at `8238EC04..0C`; additional dt loads `8238E8D0/8238E958/8238E994`. | Mixed. Shared-owner transitions and reset callers need traces before branch gating. |
| Periodic player/task work | `822ACF94` loads clock `+56` for modulo-12 work. `82232624` reads `+76`, adds owner byte `+8075`, uses a low-byte-zero gate. | Frame-counted scheduling. Higher call counts change cadence unless tied to original aligned ordinal; subsystem effects not fully named. |
| Periodic work, unidentified class | `8229FCC4` reads `+12`; `8229FCC8` reads `+68`; `8229FCDC..FCE4` computes division/remainder. | Counter/rate coupling. Merely scaling `+40` misses it. Do not relabel counters globally without tracing their other roles. |
| Camera/transform controllers | `824B08C0`, dt load `824B0A6C`, processes vectors at `+432/+448/+464`. | Time-aware operation; exact owner and constant smoothing elsewhere unknown. Camera-specific name is provisional, not recovered RTTI. |
| AI | No complete ownership map recovered for the clock-reader candidates or per-call decisions. | Unknown: steering, decision frequency and RNG usage must be identified. Not certified by a single-player route. |
| Gimmicks/hazards beyond launch | Many unnamed candidates; all-course ownership/reachability not recovered. | Unknown. Collision, equality-trigger and scripted-path behavior require course-specific routes. |
| Animation/UI timeline | `824AE728`: integer position `+36` increment at `824AE754`, authored length `+40`, lifecycle/action calls. `824AE2A0` wrapper uses independent playback state and virtual evaluation. | Frame-counted. Potential aligned whole-timeline candidate only after auditing event calls and users; no safe hook certified yet. |
| Animation/effect controllers | `824C2DF0` seconds accumulation `824C2E9C`; `824C5BB8` seconds load `824C5C70`; `824C6218` seconds subtraction `824C632C`; `82275428` normalized-frame timer `82275468`. | Time-aware operations. Full skeletal animation, particle emission/counts and owners remain unknown. |
| Particles | Some generic effect candidates above; no complete emitter/RNG mapping. | Unknown. Emission per call differs from emission per second; particle age alone does not establish correct emission. |
| Race timer/HUD | `8224A858` calls `824B2FC0(C+48)` at `8224A8C0`; millisecond loads `824B2FF8/824B3018`. Timer `+40` is live elapsed double `C+88`; countdown timer is `C+240`, current double `C+280`. | Time-aware. Countdown would take 600 x2 updates for five seconds if rate starts before countdown. HUD aggregate `+808` is an event/finish snapshot, not live elapsed time. |
| Alternate timer mode | `824B3068` reads services `+44` sampled interval rather than applied race dt. | Separate/raw time source. Cannot classify all timers from `824B2FC0`. |
| Sampled-time consumer, owner unknown | `8223DFE8`: `8223E090` loads clock `+48`, then adds to owner `+104` at `8223E094..98`. | Unknown relative to forced game time. It does not follow applied seconds `+36`. |
| Story hold gauge | `823DC2D0`: `+40` loads `823DC5AC/823DC5E0`, gauge `scene+944`, limit 45. Host hook also adds the frame delta. | **Time-aware**, not an unconditional 45-call counter. With a .5 step it needs 90 updates, still .75 s. Keep scenes x1 initially. |
| Audio | Independent pump and callback sites in section 1; game event emitters not exhaustively mapped. | Audio clock unchanged; event-side behavior unknown. |
| Network | Session wrapper `8278D170`, import calls `8278D258/8278D274`; no recovered authoritative active-session field. | Unknown and x1-only. Network timing/packet/peer logic has not been audited. |

### Additional host frame-counted work

`nui_input.cpp` has relevant behavior even without a guest-clock read:

- `RaceInput::update`: crouch threshold six updates; RT cycle twenty updates.
  Detectors `822C8778` and `822CC8F0` therefore reach their thresholds in half
  the time if only the supplied seconds argument is halved.
- Detector `822CDEE0` adds stick position times 14 to the wiping hand per
  detection call. Detector `822CE118` accumulates `held_seconds*0.01` per call:
  it uses a time-valued input but still has call-rate dependence.
- `MenuPad` repeat is 25 then every six updates; `MenuProgress` counts stalled
  updates. Keep menus at x1 instead of needlessly changing their behavior.
- Relay disappearance is 45 **sensor frames**, not the story gauge's 45
  normalized simulation frames. Keep that distinction and exclude relay from
  an initial unverified high-rate whitelist.

## 3. Aligned steps: valid principle, insufficient split

**Accept conditionally:** an isolated frame-counted system can run on every
second step at its original 60 Hz cadence. Its integer counters, constant lerps,
authored events and RNG consumption then retain their original call cadence.
Time-aware systems can run twice with half dt. Alignment must be tied to the
race's simulation epoch, not Present count, skipped draws, host time or global
frame parity. Pause must not consume an aligned tick.

**Refute as a blanket function hook:** the mixed routines above contain both
classes inside one invocation. Running `822AB3B0` every half step doubles the
unscaled vector/counter work. Running it only on aligned steps with dt=.5 also
runs its dt-aware helper only once per 1/60, halving that work. The launch
routine provides an independent counterexample. Temporarily publishing
dt=1 around gated calls is not safe with concurrent clock readers, and defeats
the proposed higher-rate physics for those calls. Boarding requires additional
producer analysis before claiming that its callback output is itself unscaled.

The task dispatcher is splittable by method, but those methods have not been
shown to be homogeneous in time semantics. For the known mixed routines the
smallest credible approach is a scoped internal hook/instruction rewrite that
retains the original remainder, ABI, validation and exception behavior. Before
writing it, enumerate direct and indirect callers, object variants, reset paths
and worker ownership. No whole-task gating adaptation is approved by this pass.

| Class | Runtime discrimination | Adaptation to validate |
|---|---|---|
| Time-aware operation | Attribute clock loads to PC, thread, owner and step; correlate dependent writes with dt. Compare two half steps with one full step from the same state/input. | Use its native unit: ms, seconds or normalized frames. Avoid scaling twice. Audit thresholds and numerical integrator behavior. |
| Integer/call-counted | At equal game time, count writes, transitions and RNG calls; locate unconditional increments and constant displacement/lerp terms. | Isolated work: aligned cadence. Mixed work: adapt just the term/counter; preserve event order and catch input edges until consumed. |
| Constant damping/lerp | Compare decay versus game time with a constant target; changing targets need additional checks. | For an independent scalar decay, `a_rate=1-(1-a_60)^(1/rate)` preserves decay at aligned instants. This is not a universal physics correction. |
| RNG | Capture generator state and ordered caller/owner events, not just final seed. | Preserve semantic event calls, usually on aligned decisions. Twice as many contacts or spawns can still alter call order. No global RNG fix is justified. |
| Raw wall/audio/sensor time | Correlate time-base/event/sample counts rather than applied game dt. | Retain real-time cadence, unless evidence establishes a simulation-owned event. |
| Unknown | Trace first divergence and its preceding reads/writes; use paired baseline runs. | Keep the feature gated off for that scope. Absence in a short trace is not evidence of absence. |

Input should be sampled at 120 Hz even if selected decisions remain 60 Hz.
Their consumers need explicit edge ownership; otherwise a press and release
between aligned steps can disappear. Half-step support in the sampler must
retain the existing rejection of multiple ambiguous edges, not weaken it.

**Work estimate, judgement rather than measurement:** clock/settings/scheduler
and host-test integration is several engineering days. Proving and adapting the
known mixed physics, boarding and launch families is at least a multi-week
reverse-engineering/route-test effort; complete AI, particles, all courses and
network exclusions can be substantially larger. The candidate-reader count is
not a count of independent patches. The present evidence cannot support a
credible fixed deadline for complete game adaptation.

The best next route toward the requested x2 goal is a narrow, diagnostic
single-player half-step experiment **after** the named mixed branches have
scoped adaptations and assertions. Keep x1 as the playable behavior meanwhile.
First establish the limiter branch, timing/owner traces and baseline noise;
then adapt one route and compare the first divergence. Interpolation remains
paused and is not proposed as a substitute for higher-rate logic.

## 4. Determinism, floats and collision

Binary32 results, checked with a standard-library `struct` calculation using
the original seconds and milliseconds conversion order:

| Rate | Normalized frames bits | Seconds bits | Milliseconds bits | Idealized timer error over 60 game seconds |
|---|---|---|---|---|
| x1 | `3F800000` | `3C888889` | `41855556` | +0.004578 ms |
| x2 | `3F000000` | `3C088889` | `41055556` | +0.004578 ms |
| x3 | `3EAAAAAB` | `3BB60B62` | `40B1C71E` | +0.008011 ms |
| x4 | `3E800000` | `3B888889` | `40855556` | +0.004578 ms |

x2/x4 scaling is an exact exponent shift for these values; one third introduces
another rounding. This table is the repeated float-delta contribution to a
double timer, not a bound on game physics error. Floating position updates
still round at each addition, and thresholds can amplify tiny differences.

Even in exact arithmetic two numerical integration steps generally differ from
one. For semi-implicit Euler under constant acceleration, two half steps differ
from one full step in displacement by `-a*dt^2/4`. This is an illustrative
integrator example, **not an identification of the game's entire solver**.
Collision contact order, broad-phase membership, penetration recovery, impulse
counts, slope handling and scripted equality tests can change. Smaller steps
can reduce tunnelling while changing the trajectory; they do not guarantee
equivalence or eliminate tunnelling.

Expected x2 differences include input edges being observed up to half a legacy
step earlier, different collision/branch ordering and floating accumulation.
x1 repeat noise may also include worker scheduling and initial RNG state.
Compare against that measured noise at equal **game time**. Do not demand
bit-identical x2 positions, and do not invent an acceptable tolerance before
the x1/x1 baseline. Preserve compiler floating-point behavior; do not add fast
math to make the doubled work fit.

## 5. Single-player selection and rate lifetime

`live/race_state.h::race_running` checks phase 10/11 and pause only. It is not a
single-player or offline predicate. Existing `loadgate_guest` supplies useful
validated race identity and constructor mappings:

| Field | Evidence / use |
|---|---|
| `R=[83E52F8C]`, `C=[R+80]` | Check pointer range/readability, identity and lifetime. A nonzero race also exists during loading/results. |
| `R+156` kind, `R+160` variant | Kind 0: variant zero table `8219ECF0`, otherwise `8219EB78`; kind 1 `8219EB78`; kind 3 `8219FAA0`; kind 4 `8219EBE8`. These mappings alone do not certify x2 for every mode. |
| Kind 2 / table `8219EC60` | Local two-player constructor `8224CAE8`; excluded. Menu button 123 in `8245C918`, block `8245CB14`, writes kind 2 and player-count byte 2. |
| Byte `82B0569F` | Verified local player count; require exactly one. Unreadable, zero or two -> x1. |
| `TwoPlayerRace::active()` | Joins before the race are latched through disconnection; mid-race joins wait until the next race. Do not use current pad connectivity to re-enable x2. Relay is a separate mode. |
| `C+140` | **Not a player count or network flag**, despite the local name `players` in `loadgate_guest`. It is timer `(C+48)+92`, the count-up/count-down selector used by `824B2FC0`. `C+332` is the analogous countdown timer direction. |
| Active network session | No authoritative predicate recovered. One local player does not imply offline. |

The requested upstream `docs/xbox-live.md` could not be read: `gh api
repos/YuutaTsubasa/Free-Riders-Recompiled/contents/docs/xbox-live.md --jq
.content` failed connecting to the configured proxy. Local `docs/IMPORTS.md`
lists session imports `XamSessionCreateHandle` and `XamSessionRefObjByHandle`
as unimplemented; unknown imports throw. Local sign-in exposes signed-out/local
states only. This is evidence of missing networking in this tree, not a
future-proof assertion that a selected race has no session. Session wrapper
`8278D170`, calls `8278D258/8278D274`, is a trace starting point, not a flag.

An eventual policy should bind the object/controller generation after
construction and finalize requested/used rate immediately before the **first
countdown update**. Menus, loading, scenes, movies, unsupported modes, local
multiplayer, online sessions and unknown session status use x1. Hold the chosen
rate across pause/resume until teardown; do not poll the setting or toggle dt
mid-race. Before allowing a network or second-player transition, enforce an x1
race boundary rather than silently changing the current race's integration.
The session signal and transition hooks must be established before exposing x2.

## 6. Stage 1 scope that would be required

This is an implementation boundary list, **not implemented work**:

- Parse `settings.ini`/`CORE_LOGIC_RATE` once through the existing settings
  mechanism; reject values other than 1/2, default 1. With 1, preserve original
  calls, clock bytes, script tick progression and shader/cache key inputs.
- At the verified cyclic clock boundary, publish all applicable dt fields and
  flags consistently before input sampling. Trace forced/raw readers rather
  than assuming that changing only seconds is enough.
- Update NUI sampling and the identified host gesture counters/accumulators;
  preserve original x1 expressions and input edges. Include `runtime.cpp`,
  `race_progress.h`, `race_observer.h`, their consumers and fixtures: current
  contracts reject a non-unit step and require exactly 300 countdown updates.
- Update race scheduling in `graphics_backend.cpp`/`live/backend.cpp` and
  catch-up configuration, preserving guest phases and worker completion.
  Interpolation must be disabled at the existing option-consumption boundary
  for rates above one; leave `src/live/pacing_*` and interpolation algorithms
  alone. Verify the original guest limiter before changing it.
- Adapt mixed guest instructions with existing generation/hook conventions
  (`config/recomp.toml`, generation scripts, hook ABI fixtures), not a blanket
  skip around an entire mixed routine. Nothing in this report is patch code
  from the No Kinect Patch or a port of upstream implementation.
- Add the requested used-rate/reason log and game-time/wall-time/step/skip
  counters. Update measurement schema and scripts without silently widening
  `solo_fixed_v1` to mean an arbitrary step. Gate all multiplayer/session paths.
- Test default/explicit x1 execution path and byte-level key equivalence,
  settings errors, half-step duration and input edges, pause/lifetime, unknown
  session, local multiplayer, pacing/skip decisions and scoped guest rewrites.

Current `PLAYER_MOTION` has position, sampled speed and lap **number**, not lap
times, rings or rank. `RACE_COMPLETE` is a measurement-window stop, **not a race
finish**. Current `frames.csv` is renderer timing data. A correct future
`tools/logic_rate_compare.py` must report missing gameplay fields as unavailable
until authoritative event telemetry is added. Sparse lap-number changes cannot
recover exact lap times. It must align position samples to game time, retain
race identity/phase, bound interpolation gaps and report x1/x1 noise before
judging x1/x2. PIL would only be necessary for optional image comparison.

## 7. Operator evidence to collect next

### Current x1 baseline on the i7

These are **operator-run** commands; none was executed here. The harness fixes
its executable directory to `<reference-build>` and
accepts a `core*.exe` basename, not a worktree executable path. The operator
must supply the intended metrics-enabled build there. It clears inherited
`CORE_*`; overrides belong in `-Extra`. It writes run/cache/save output under
the bench tree. No harness or other worktree was modified by this task.

```powershell
$gfx = '<benchmark-harness>'
$stamp = Get-Date -Format yyyyMMdd-HHmmss
& "$gfx\tools\gfxrun.ps1" -Name "lr-x1-a-$stamp" -Route "$gfx\points\routes\P01.txt" -Plan "$gfx\points\routes\P01.plan" -Extra 'CORE_LIVE_INTERP=off;CORE_PACING_HZ=60'
& "$gfx\tools\gfxrun.ps1" -Name "lr-x1-b-$stamp" -Route "$gfx\points\routes\P01.txt" -Plan "$gfx\points\routes\P01.plan" -Extra 'CORE_LIVE_INTERP=off;CORE_PACING_HZ=60'
```

P01 is Dolphin Resort and useful for an initial position/noise check. It
brakes/reverses at game time 56.5 s; its plan takes shots at wall 61.5/62.5 s and
ends at 63.5 s. It is **not a finish route**. P01-P08 are screenshot routes;
their existence does not establish lap/finish coverage. Keep the same save seed,
route, executable, cache warmness, rendering settings and start boundary.

Inspect `CLOCK_SAMPLE`, `RACE_SAMPLE`, `PLAYER_MOTION`, `RACE_UNSUPPORTED` and
`LIVE race_skip`. Confirm advancing game time, matching route/config and no
invalid race state. Compare motion only when associated with the same game
time, not the screenshot's wall-time label. Keep the two `err.txt` and
`frames.csv` files as baseline evidence. At present these logs cannot answer
the exact finish/lap/ring/rank comparison.

The intended later order remains **x1, x1, x2, x2**. There are deliberately no
working x2 run commands in this deliverable: stage 0 stopped, so the requested
setting and its log proof do not exist. Once implemented, use the same harness
with `CORE_LOGIC_RATE=1` then `2` in `-Extra`, and require a logged `used=2`
before interpreting either run as x2. A finishing route and additional event
telemetry are prerequisites for the full comparison.

### Bounded Xenia behavioral trace

This distinguishes active limiter calls and clock-access PCs on the user's
development Xenia. It does not mutate game memory via pokes. Its default game
is patched; evidence therefore describes **behavior**, and must be reconciled
with native generated instructions rather than treated as native-code proof.
No patch source was read or copied.

```powershell
$rate = '<repo>'
$xdev = '<xenia-dev>'
$cfg = Join-Path $rate 'build\logic-rate-trace-config'
New-Item -ItemType Directory -Force -Path $cfg | Out-Null
@'
824B1588 args clock_update
824BB718 args clock_frame_one
824BB7C0 args clock_frame_increment
824C58F8 args guest_limiter
82246818 args race_construct
8224B750 args race_phase_update
8224A858 args race_running_update
822AB3B0 args mixed_physics
82370588 args boarding
8238E7B8 args launch
822AB840 args scripted_displacement
822AB4B0 args physics_counter
82370754 args boarding_displacement
8238EAB0 args launch_counter_a
8238EBD8 args launch_counter_b
8238EC04 args launch_dt
8245C918 args mode_select
8278D170 args session_create
'@ | Set-Content -Encoding ASCII -LiteralPath "$cfg\logic_rate.trace"
@'
clock=[[83E516A0]+24],96,f32be
clock_words=[[83E516A0]+24],96,u32be
players=82B0569F,1,u8
kind=83E515E7,1,u8
race=83E52F8C,4,u32be
controller=[83E52F8C]+80,4,u32be
state=[[83E52F8C]+80]+8,8,u32be
config=[83E52F8C]+128,36,u32be
pause=[[83E52F8C]+80]+2088,4,u32be
'@ | Set-Content -Encoding ASCII -LiteralPath "$cfg\logic_rate.watch"
# Pass 1: discover actual controller phases without access-page protection.
$survey = Join-Path $rate ('build\logic-rate-survey-' + [guid]::NewGuid().ToString('N'))
if (Test-Path -LiteralPath $survey) { throw 'Choose a fresh survey directory' }
& "$xdev\tools\xdev\xdev_run.ps1" -OutDir $survey `
  -Pad "$xdev\tools\xdev\routes\m6d.txt" `
  -Watch "$cfg\logic_rate.watch" -Trace "$cfg\logic_rate.trace" `
  -WatchFromRace -ExitRaceFrame 3600 -TimeoutSec 900
$firstRunning = $null
foreach ($line in Get-Content -LiteralPath "$survey\watch.csv") {
    $fields = $line.Split(',')
    if ($fields.Length -ge 5 -and $fields[2] -eq 'state' -and $fields[4] -eq '11') {
        $firstRunning = [long]$fields[1]
        break
    }
}
if ($null -eq $firstRunning) { throw 'No phase 11 observed; inspect survey before proceeding' }

# Pass 2: a short window after the observed phase-11 transition.
$from = $firstRunning + 60
$to = $from + 60
"clock=[[83E516A0]+24],96,$from,$to" |
    Set-Content -Encoding ASCII -LiteralPath "$cfg\logic_rate.access"
$accessRun = Join-Path $rate ('build\logic-rate-access-' + [guid]::NewGuid().ToString('N'))
if (Test-Path -LiteralPath $accessRun) { throw 'Choose a fresh access directory' }
& "$xdev\tools\xdev\xdev_run.ps1" -OutDir $accessRun `
  -Pad "$xdev\tools\xdev\routes\m6d.txt" `
  -Watch "$cfg\logic_rate.watch" -Trace "$cfg\logic_rate.trace" `
  -Access "$cfg\logic_rate.access" -WatchFromRace `
  -ExitRaceFrame ($to + 60) -TimeoutSec 900
```

The launcher starts a window, may refresh its runtime executable, and writes
its runtime log; it is exclusively for the operator. It deletes an existing
`OutDir`, so the commands use fresh GUID directories. Access expressions use
hexadecimal bases and decimal offsets. The 96-byte clock range includes the
counters as well as dt; `clock_words` retains exact word values while the float
watch prints six significant digits. One access range avoids overlapping
page-watch interference. Access page protection can make the clock's watch
values blank while armed; the first pass provides unobstructed snapshots.
Trace/watch flush at guest `VdSwap`. Do not use a traced run for performance.

**Xdev's `race_frame` is anchored at the first nonzero race-object pointer,
including loading. It is not the native `race_begin`/phase-11 anchor.** Hence
the two passes: the first discovers phase timing, the second bounds the costly
access trace to a candidate racing interval. Verify that the second run's
watched controller actually stays in phase 11 throughout `[from,to)`; different
loading durations can move that window. If the survey never reaches phase 11,
inspect its trace before extending the run or choosing another route.

Return both runs' `trace.csv`, **`trace.csv.args.csv`**, `watch.csv`, `xenia.log`,
and the second run's `access.csv`. The args file contains thread/r3-r6/LR only
for probed sites, capped by default at eight calls/address/frame; access.csv
does not supply full thread/owner attribution. Needed answers:
which limiter branch runs; distinct reader PCs and sampled argument attribution;
which mixed branches are reached; frame/update counter cadence; transition
into countdown/racing. Repeat with relevant boarding/launch course routes,
local two-player mode, and online session creation when available. A trace
without those modes cannot establish their exclusion. Later native diagnostics
must confirm any conclusions dependent on the patched emulator's behavior.

## 8. Risks and decision

| Risk | Evidence / consequence | Disposition |
|---|---|---|
| Mixed integration | Directly verified physics/launch mixtures; unresolved boarding callback units. | Blocks clock-only or whole-function-gated stage 1. |
| Unknown ownership/aliases | Static clock census cannot exhaust copied/indirect values or clock-free counters. | Keep inventory open; trace each tested route and first divergence. |
| Shared clock/workers | Task and helper worker barriers exist. | Do not modify shared dt around arbitrary task callbacks. |
| Input semantics | Host counters, per-detection additions, one-shot edges, 30 Hz sensor events. | Adapt time units and event ownership; do not promise 120 Hz sensor data. |
| Online/local multiplayer | Local count known, session predicate missing; local disconnect latch matters. | All such/unknown states must remain x1. |
| Pace versus speed | Host race deadline and original guest limiter are separate. | Count steps and game time against wall time; FPS alone is insufficient. |
| Numerical/event differences | Two half steps are not one full step; RNG/contact ordering can diverge. | Establish x1 noise and route-specific acceptance before claiming equivalence. |
| Performance | x2 budget 8.333 ms/step; x3 5.556; x4 4.167. Full guest task/draw work remains. | No current-build/i7 throughput evidence. Skipping host draws may help, but cannot make slow undrawn logic meet budget. |
| Missing result telemetry | No exact finish/lap/rings/rank in existing logs. | Add authoritative events before implementing those comparison claims. |

**x2: no-go for stage 1 now; conditional go for further scoped investigation
and adaptation. x3/x4: no-go until x2 correctness and throughput pass.** Integer
multiples help schedule isolated original-rate work, but do not solve mixed
functions. x4's exact binary scaling also does not buy a fourfold CPU budget.

## 9. Verification performed

Direct `clang-cl` compilation and execution, with the invoking process at
`BelowNormal` priority (children inherit it), `CORE_GUEST=0`, C++20, `/O2 /MT`,
`/clang:-march=sandybridge`, installed MSVC 14.44 and Windows SDK 10.0.26100:

- `input_test.cpp` plus `input_script.cpp`, `input_bindings.cpp`, `nui_input.cpp`:
  passed with the input fixture, Time Attack route and Grand Prix route. Covers
  current parser/sampling/gesture/multiplayer/race-progress contracts.
- `live_race_skip_test.cpp`: passed existing catch-up, skip and reset fixtures.
- `live_loadgate_test.cpp`: passed current race identity/mode/readability gates.
- `audio_output_test.cpp`: passed conversion, bounded ring and configuration.

Outputs are under ignored `build/logic-rate-checks`. One pre-existing unused
`bytes` warning in `tests/input_test.cpp:307`; no compilation failure. The float
calculation above asserted exact x2/x4 scaling using Python's standard library.
Seven scanner fixtures passed; independent regeneration produced byte-identical
CSV, SHA-256 `b89a7417da992461d9a5601bc91f6a2c00dfc9b304e83a6fbaf7c92e7536803c`.
Existing Python input-hook checks passed six cases and skipped one raw-image
pin check; the scheduler pin check also skipped because wt-rate has no
`private/raw`. Those skips are not verification of generated hook ABI.
Every CSV row was independently matched to its recorded generated source
instruction. Both operator PowerShell examples passed syntax parsing; their
game/emulator commands were not executed. Local report links and whitespace
checks passed.

This was a scoped `CORE_GUEST=OFF` check, not a full CTest run. No changed C++
production files needed compilation. The existing guest-dependent clock and
hook integration tests, GPU/window tests, game, Xenia, Ninja and commits were
not run. No downloads/installs or access to prohibited drives occurred. All
written artifacts are in wt-rate.

Since production code and key implementations are unchanged, the repository
has no new x1 execution/key path. This is a source-level preservation statement,
not a claim of a newly built byte-identical executable or measured replay.
Dynamic coverage, full-race completion, online exclusion, all-course behavior,
audio quality, game/wall speed and actual input latency remain unverified.
