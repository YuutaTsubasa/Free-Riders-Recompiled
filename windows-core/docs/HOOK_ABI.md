# S1 hook ABI

XenonRecomp skip/local flags are all false. The build-time post-pass localizes
ctr, xer, cr, nonargument and nonvolatile registers after instruction rewrites.
LR and MSR remain in PPCContext; hooks may read LR to identify their caller.
The reservation field remains in context; host state and reservation tokens
live in thread-local GuestThreadState, with no global execution permit.

Ordinary hooks read r1, r3-r10, r13, f1-f13 and v2-v13 and return through r3/f1.
Localized registers cross guest calls only through the analyzed context mailbox.
Host hooks needing localized inputs must declare explicit mid-assembly register
references in recomp.toml; the post-pass renames those operands. The CI guard
rejects hidden context accesses to localized registers in src/.

The six scheduler hooks keep their explicit reference ABI and remain placeholders
for WP4.2; gameplay job synchronization is not claimed. Indirect targets are
validated by an immutable function table. CRT funclets receive r12 through
INDIRECT_READS and whole-program live-in analysis, including direct callers;
batch 1's typed funclet bridges are no longer needed.

Upstream SITE_READS, INDIRECT_READS, OBSERVED_RESTORES and nonvolatile clobber
analysis are retained. WRITE_THROUGH's diagnostic VdGlobalDevice provider is
absent in core, so that table is empty. The return-address side effects of
save/restore helpers are retained. LR/MSR and exception behavior still need
full-game validation. There are no per-instruction or loop checkpoints.

## Batch 3 graphics entries

`scripts/finish_generation.py` analyzes the original bodies, then removes only
the listed public definitions. The immutable mapping and original direct callers
continue to name these symbols; `src/graphics_hooks.cpp` supplies their definitions.
No localized context register is read by a host hook.

| Entry | Inputs / outputs | Evidence and behavior |
|---|---|---|
| `sub_824F4CF0` CreateDevice | r3 adapter, r4 mode, r5 reserved, r6 flags, r7 presentation words, r8 device output; r3 HRESULT | Upstream fcf9b77 `src/guest_graphics_hooks.cpp:289-306`, `guest_graphics.cpp:540-640`; original main caller at `0x8249B410` (LR `0x8249B414`). Creates the 1280x720 guest shadow, then runs the original `sub_82500B38` defaults pass; saves/restores LR including exceptional exit. Other two callers request mode 2 and remain explicitly unsupported, as in the reference. |
| `sub_824F4858` Reset | r3 device, r4 presentation words; r3 HRESULT | Upstream fcf9b77 `src/guest_graphics_hooks.cpp:309-350`; original calls at `0x8244C3FC` and `0x8244C530`. Keeps device/handles, permits changes only to words 0, 1, 4 and 13, dimensions 1..8192, and runs the same defaults pass with LR preserved. Validation finishes before any parameter write. |
| `sub_824F6DC8` packed Clear | r3 device, r4 rectangle count, r5 rectangles, r6 flags; pixel arguments r7/f1/r9 are discarded by the null backend; no return value | First batch 3 boot faults at `0x82507F20` (`stwu r10,4(r4)`, destination `0x4`) under `sub_825084F8 -> sub_824F6620 -> sub_824F6CA0 -> sub_824F6DC8 -> sub_8249B3C0`. Upstream `guest_graphics_hooks.cpp` replaces this exact entry and `GuestGraphics::clear` validates flags, bindings and rectangle inputs. The null operation preserves those checks and produces no guest-memory output. |

Resource header words are mapped as zero, without upstream read-only-word traps.
There is no aspect, HUD, shader translation or GPU implementation in these hooks.

## Batch 4 resource coherency block

The original `sub_824F1C08` common Lock remains generated. Only guest instructions
`0x824F1D88..0x824F1E60` are replaced, with exit at `0x824F1E64`. The verified
whole raw core body SHA-256 is
`2ee35adc4c4682b419c1a90fa2f0d62cb45a5328f8fa10938cd6a92a5631ac1d`.
All 210 original instruction comments match the old project's
`src/native_guest_buffer_common_lock.h` exactly (measured comparison). The
window's normalized instruction SHA-256 is
`594820b6f55f1f7b96964747e7439c58a6a96ef5d9c02b2102b2c828ceaab8b9`.
Upstream `scripts/generate_diagnostic.py`, `NATIVE_RESOURCE_COHERENCY` and
`rewrite_native_resource_coherency`, replaces this same window with
`synchronize_resource_memory`; `src/resource_coherency.cpp` defines its effects.

Inputs cross the local-register boundary explicitly as three C++ values:
original r26 = resource, r23 = access address, r24 = byte length. The generated
post-pass resolves them to locals; host code reads no localized context fields.
The CPU-only null implementation validates an aligned 24-byte resource header,
one owned physical allocation and no live reservation, and applies an acquire/
release fence. There is no queued GPU work or native resource cache in NullBackend.
The original atomic lock count, dirty-range updates, return pointer, stack/LR
handling and all surrounding original calls remain generated. Original comments
are retained for address recovery, and a changed raw body stops generation.

Evidence for reaching this boundary: batch 4 step 11 faults at `0x824F1DC0`,
reading guest `0x2A88` from a null hardware device. It was reached through
`824F34A0 -> 824F3578 -> 8253E828 -> 8250C848` during texture transfer. The helper
replaces the verified GPU coherency operation; it does not supply a hardware
device global, read-only-word provider or protection trap.

## Batch 4 front-buffer present

`sub_824E65A0` takes the device in r3 and has no consumed return value in its
original callers. Upstream fcf9b77 `guest_graphics_hooks.cpp:538-548` identifies
the saved/restored viewport, scissor and RT0, front-buffer resolve and swap.
Its host replacement calls `GuestGraphics::present_front_buffer`; validation
is in `guest_graphics.cpp:166-176`: device must be native, device `+0x3AC4`
and RT0 `+0x3148` must be the native color handle, and `+0x3AC0` the native
presentation handle. The null implementation preserves those checks and the
unchanged viewport/scissor/bindings, models one resolve/present, and sleeps
to the null backend's deadline. It preserves the context and LR. No callbacks
have been inserted yet; InsertCallback will be implemented if reached.

The original callers and mapping are retained; the original body participates
in register analysis before its definition is removed. Batch 4 step 16 reaches
this entry from `8249BC40 <- 824BB868 <- 82211798`, then faults under it at
`0x824F8374` (`lwz r10,10900(r11)`, guest `0x2A94`) through `sub_824E5AE8`
and `sub_824F8328`. The verified present boundary replaces the hardware
operations; the lower routine is not guessed or independently replaced.

`CORE_IMPORT_METRICS` builds alone include a once-per-second read-only clock
sample and optional `CORE_RUN_SECONDS=1..3600` timed exit. The final batch 4
control starts only while the observed original title update remains in state
10 (await START), and resets if it leaves that state. Loading presents do not
start title-loop acceptance. These controls are absent from default present code. Timed exit
reports all retained guest thread handles, including exited threads, before
ending the process. It is a measurement boundary, not game timing logic.

## Batch 4 original shader factory observations

Both original shader factory bodies remain generated and execute normally.
One call before their sole return observes r3 (the original object pointer),
incrementing the backend's atomic shader count only for a nonzero result.
No shader translation, native handle substitution or context mutation occurs.
Upstream `guest_graphics_hooks.cpp:228-250` calls each original and treats its
nonzero r3 as successful guest-object creation before attaching a native shader;
the public wrappers are `sub_824ED770` (vertex) and `sub_824ED588` (pixel).

Generation checks the entire normalized raw body and exactly one return:

| Original entry | Raw body SHA-256 |
|---|---|
| `sub_824ED588` | `f475002b8f25a0e57610f67127f77d66b13b1d029358c70516185a486217aee8` |
| `sub_824ED770` | `9c4e8a2411c193c2cf8d771d4a7f3e75a288332658030b2453d0357874c0c95a` |

The value crosses as an explicit typed C++ argument before localization. All
original instructions and comments remain. A changed body or return shape
stops generation. Resource counters are shared atomic backend statistics;
the backend's create/present interface remains unchanged.

## Batch 4 immediate vertex draws

`sub_824F5288` is DrawVerticesUP: r3 device, r4 primitive, r5 vertex count,
r6 data, r7 stride, with no consumed return value. Upstream fcf9b77
`guest_graphics_hooks.cpp:1888-1904` and `guest_bytes` validate the source span
as `uint64_t(count)*stride`, capped at 1 MiB, before passing it to native_draw.
The null boundary retains device and complete-span validation, counts one
draw request, and discards all primitive/pixel work. It neither copies nor
scans vertices and writes no guest state. Original callers, mapping and the
original body's register analysis remain intact.

Step 20 faults at `0x82507F20` (`stwu r10,4(r4)`, writing guest `0x4`) under
`82507EB0 <- 82508890 <- 824F4DC8 <- 824F5288 <- 824C06E0 <- 824C6938
<- 8223CE58 <- 824327C0`. This is the hardware draw writer. The replacement
uses the verified public draw entry, without replacing its game/UI callers
or inventing a lower hardware-state provider.

## Batch 4 opt-in title observation

`CORE_IMPORT_METRICS` alone observes virtual dispatch to original
`sub_8244F880`. It saves the input r3 object pointer, calls the unchanged
mapped body, then reads object `+4` and publishes an atomic observation.
No guest state, function definition, function mapping or register result is
changed. The reference is upstream fcf9b77 `nui_hooks.cpp:1168-1175` and
`docs/touch-cursor.md:57`: states 7..9 start the title movie; state 10 awaits
START. Raw generated bodies contain no direct calls to this entry.
Present reports the observation at most once per second, and
uses state 10 for its optional acceptance duration. All dispatch observation
and control code compiles out in default builds.

## Batch 4 command-segment discard

Step 41 faults at original `0x824EC12C` (`stwu r9,4(r11)`, guest `0x4`)
under `824EC0A8 <- 8249BC40 <- 824BB868 <- 82211798`. The original
SetShaderGPRAllocation updates device `+10920`, detects its full command
scratch window and calls `sub_824F8720` at `0x824EC114`. That GPU submission
path returns zero on the unimplemented hardware path; the packet writer
then stores through that returned pointer. Replacing the shadow writer
would lose real guest state.

Upstream fcf9b77 `guest_graphics_hooks.cpp:352-362` instead hooks only
`sub_824F8720` (r3 device, r3 returned write pointer). Its
`GuestGraphics::discard_commands`, `guest_graphics.cpp:227-235`, validates
that device `+48` is aligned and within `[scratch-4,scratch+size)`, resets
`+48` to `scratch-4`, and returns it. The null implementation preserves
those checks and outputs, leaves the scratch payload and `+56` limit
unchanged, and emits no GPU submission. LR is preserved. The original
packet writers and all their device-shadow effects remain generated.
Original callers and mapping remain; the original discard body still
participates in register analysis before definition removal.

## Batch 4 original DDS texture observations

The original generic DDS factory `sub_8250E188` remains generated. Its
`sub_8250E960` forwarder puts the output-pointer argument at caller SP+148;
this is the parameter traced by upstream fcf9b77
`diagnostic_main.cpp:4238-4248`. Original instruction inspection confirms
that E960 loads its own caller's SP+132 and forwards it in that slot.
The E188 body allocates a 1520-byte frame and converges on one return.
Its normalized raw C++ body SHA-256 is
`379ccbb6bfd9c60b5905bba69480b15434358dd6a2618641ac508d2609bf1269`.
Generation checks that hash, the leading prologue and the sole return.

A host-local snapshot captures the output pointer at entry when its ABI slot
is mapped; a missing slot supplies zero without changing original failure
behavior. Before the original return, a typed `(signed HRESULT, output)`
observation ignores failed results, validates the successful output word,
and counts a nonnull original texture object. It changes no guest memory,
register result, LR, function mapping or original factory instruction.
The counter means successful DDS-factory outputs, not native GPU allocations,
unique texture bindings, or a scan of texture layouts during drawing.

Step 45's temporary private trace records 484 successful original DDS
textures before a temporary virtual-allocation failure. That trace was
removed before step 46. Reusing released reservations moves boot past the
failure; no texture wrapper or parser replacement was required.

## Batch 4 stream-0 vertex draws

Step 61 stops presenting at frame 4668 while the main thread runs
`82507EB0 <- 82508890 <- 824F52D0 <- 8281A650 <- 82827930`. A local CDB
snapshot shows active command writes, not a blocking kernel wait; the
original writer loops through command-segment discard when no space is
available. The process was explicitly stopped after that snapshot.

Upstream fcf9b77 `guest_graphics_hooks.cpp:1931-1955` replaces the public
`sub_824F52D0` DrawVertices entry: r3 device, r4 primitive, r5 start vertex,
r6 vertex count; no consumed return. Its stream-0 helper at lines 1902-1926
reads the fixed fetch words at device +0x778/+0x77C and stride byte +12704
(times four), checks type 3 and endian 2, and bounds start+count by stream
size/stride. `native_renderer.cpp:337-354` converts the reached GPU physical
view to guest physical +0xDFFFF000. Core owns only the 0xE0000000 physical
allocation arena, so it validates that view against its existing owner
table, without alias probing. The checked byte count is capped at 1 MiB,
as with DrawVerticesUP.

The null entry counts validated requests, including a valid zero-stride
request (no vertex access), and discards primitive/pixel work. It reads
three fixed metadata fields; it neither copies nor scans vertices and writes
no guest state. LR and the original caller/mapping remain unchanged. The
261 original instructions still participate in register analysis before
definition removal; normalized raw body SHA-256:
`18102140ee798a92efbf81514830e4a9a401a805951162515c604b58575062a5`.

## Batch 4 GPU completion callbacks

Step 62 faults at `0x824F8374` reading guest `0x2A94`, inside the original
GPU interrupt-packet path `824F8328 <- 824F8AD8 <- 8281A650 <- 82827930`.
Upstream fcf9b77 `guest_graphics_hooks.cpp:2177-2190` replaces only public
InsertCallback `sub_824F8AD8`: r3 device, r4 type, r5 callback, r6 context;
no consumed return. It validates the device and queues the callback/context.
Lines 654-666 detach that frame's queue at Present, run callback(context),
and preserve the complete PPC context. Movie playback allows at most three
frames in flight and waits for these completions. This is GPU work completion,
not a synthetic movie-finished flag or an unregistered vblank interrupt.

GuestDevice owns the mutex-protected FIFO of typed address/context pairs.
Core additionally rejects null/unaligned callback entries before enqueueing;
mapped-target validation still occurs through normal indirect dispatch at
delivery. Present drains the completed frame after null pacing and releases
the queue lock before guest execution. A callback enqueued during delivery
belongs to the next Present. The complete context, including LR, is restored
on success and C++ exceptional exit. No packet, GPU state provider, guest
thread scheduler or backend interface was added. Original callers/mapping
remain and the 21 original instructions participate in register analysis.
Normalized raw body SHA-256:
`a437f573417497497ccc29f611eddcbe55f834a12d821bca6ec1f80d1b797957`.

## Batch 4 explicit movie-finished switch

`sub_82817B48` is the four-instruction RenderNextFrame thunk: r3 player,
r4 flags, r5 optional output; load player vtable, load `+80`, tail-dispatch.
Its normalized raw body SHA-256 is
`b5c850fdaa5a8646915c2f441d6781cfe412c5d21f4a7da7e26e99a6e861cccb`.
The original still participates in whole-program register analysis; only its
public definition is removed afterward. Both direct callers `8243A728` and
`8243A968` and the function mapping remain original. With the switch off,
the wrapper performs the original two loads and indirect call, including r10
and tail LR, without changing flags, return status or decoder behavior.

Upstream fcf9b77 `game_patches.cpp:260-322` verifies diagnostic completion by
returning `0x16660026` (XMV_ENDOFFILE) at this boundary. The game then sets
its own finished byte at `0x8243A7BC`; core never writes title state or the
finished byte directly. `CORE_MOVIE_FINISHED=1` explicitly enables this
policy, off by default. Other values, including empty/0, keep original
behavior. It returns EOF after more than 30 successful original calls, or
after more than 10,000 ms since the first call and at least one original
success. The latter guard is stricter than the reference's wall allowance:
ending before initialization is known to leave a white title screen. A
successful call is not itself proof of a new decoded frame. Error/no-frame
returns do not count. The original player is called once per non-finished
invocation, without holding the host policy mutex across guest execution.

No blocking-flag patch, XMA/video decoder, guest timestamp override, input
script or timer change is introduced. Policy state has the reference's
process-lifetime player-address scope; reuse across multiple movie lifetimes
needs a reset before being supported. Tests cover no-success/error statuses,
exact time and success thresholds, saturation, and default thunk argument/LR
forwarding. The native switch-enabled boot is recorded separately in status.

## Batch 4 indexed stream draws

After explicit movie completion, step 66 reaches title state 10 and its
original UI calls `82451300 -> 822273B8 -> 82809570 -> 824F56E8`.
The command writer loops through `82508890 -> 82507EB0 -> 824F8720`
without another Present; a detached local CDB snapshot records the stack.

Upstream fcf9b77 `guest_graphics_hooks.cpp:2052-2075` verifies public
DrawIndexedVertices `sub_824F56E8`: r3 device, r4 primitive, r5 base vertex,
r6 start index, r7 count, with no consumed return. The fixed device `+12612`
points to the index-buffer header: Common bit 31 selects 32-bit rather than
16-bit indices; `+24` supplies its address. The physical computation is
`(address & 0x1FFFFFFF) + (address >= 0xE0000000 ? 0x1000 : 0)`.
The reference caps count at `0x40000`. Its stream-0 metadata uses the same
three fields as the previously verified DrawVertices boundary.

The null implementation validates device/header, count, 64-bit start/byte
arithmetic and index ownership, plus fixed stream type/endianness/stride and
ownership of a nonempty stream. It counts one validated draw request and
produces no guest-memory output. Primitive/base vertex and actual index
values do not affect a null draw. It never reads indices/vertices, gathers,
converts restart strips, caches layouts, probes aliases or walks buffer pages.
Ownership uses the existing allocated-extent table. Consequently index-value
bounds and pixel correctness are not renderer validation claims.

The 285 original instructions remain visible to register analysis; only the
public definition is removed by the same post-analysis removal pass. The
original callers and mapping remain. Normalized raw body SHA-256:
`c6d616215fd5c132664ca5f1eca168ae810c542ea8798d281be1ecf02d15f913`.
Tests cover both index widths/address forms, arithmetic/owner rejection,
invalid headers/counts/streams, zero stride, unchanged guest device data,
and public-entry LR/register preservation. All-ones indices deliberately
exercise the null boundary without a per-index scan.

## Logic-rate instruction adaptations

`scripts/logic_rate_rewrites.py` runs after ordinary instruction rewrites and
before register localization. It preserves every original instruction comment
and statement; x1 takes those statements without numeric rescaling. Complete
instruction-stream SHA-256 pins are in `[logic_rate_hooks]` in `recomp.toml`.
Each local site also checks its address and exact instruction. Missing bodies,
changed instructions, or missing exit labels stop generation. These are typed
inline register operands, not host hooks reading localized `PPCContext` fields.

| Function / PCs | Explicit operands and behavior |
|---|---|
| `822AB3B0`: `822AB4B0` | r11 countdown decremented only on aligned substeps; original store and early return remain. |
| `822AB3B0`: `822AB840/844/850` | f13/f12/f9 loaded scripted-motion components divided by k; source memory and all other registers stay untouched. |
| `822AB3B0`: `822AC9C8`, `822ACA40` | r6 receives original r11 on unaligned increments; threshold branch goes to existing `822ACB00` on unaligned steps. Floating timer arithmetic is unchanged. |
| `8238E7B8`: `8238EAB0/EBD8` | r11 decrement is aligned; no callback or whole-function gate. |
| `8238E7B8`: `8238EC24/34/54`, `8238ECA4/ECE0` | f13/f0 fixed-rate scalar operands, then independent f4/f8 displacement magnitudes are divided by k at their consumption points. |
| `822ACF10`: `822ACF94/FB4` | r5 `+56` counter becomes race-anchored original-rate ordinal; unaligned periodic work branches to existing `822AD5E4`. |
| `82232600`: `82232624/634` | r11 `+76` counter becomes anchored ordinal; unaligned low-byte-zero work branches to existing `822329D8`. |
| `8229FC30`: `8229FCC8/FCE8` | r8 `+68` counter becomes anchored observed ordinal; only the original modulo-zero branch is aligned, preserving nonperiodic fallthrough. |
| `822C09A0`: `822C0A38`; `822C0F90`: `822C1020` | r7 word loaded from `fctiwz(clock+40)` becomes aligned ? 1 : 0 at x2; half-frame truncation otherwise freezes integer `+2292`. |
| `82370588`: `82370678`, `82370754` | f1 becomes `h / max(f0 - 1 + h, h)` with h=1/k and f0 the post-decrement clamped remaining timer; the later f0 displacement magnitude is divided by k. |
| `82370588`: `8237070C` | r11 service-vtable pointer and r10 loaded target are checked against `821AA770` / `824B2850` at x2 before dispatch. An unexpected callback fails explicitly. |
| `824C58F8`: `824C592C/594C/5968` | r8/r9/r11 loaded timer thresholds are divided by k only when r31 is clock+96 (`83E53870`). Positive values remain at least one tick; zero stays zero. Timer memory and original call/return ABI remain. |

The boarding callback chain is pinned but not rewritten: `824B24A8` installs
service/vtable; `824B2850` calls `8249A7E8` for each component; its `829337A8`
identity callback leaves f1 unchanged. The prepared image words at
`821AA774/821AA78C/821AA7F4` must match these three targets before generation.
The component result is `(1-alpha)*previous + alpha*target`, with no time read.
The remaining-time interpolation recurrence preserves the held-target
full-frame retention and alpha=1 endpoint; displacement is scaled separately.
`8224B750` and `8224F868` also have evidence-only pins, with their complete
bodies unchanged. The host uses their verified phase-8 readiness predicate
before publishing the first half step; no guest countdown branch is skipped.

All `core::logic_rate*` helpers are host calls with explicit scalar operands;
they do not read LR or hidden local registers. `logic_rate_counter` preserves
the race-entry phase, tracks observed raw advances, and includes post-publication
`+68` increments without inventing them on `824BB868`. Alignment is the last
unpaused substep in an integer-k group. Guest LR, MSR, original branch tests,
register localization, worker ordering, and memory validation remain original.

Later adaptations extend the same instruction-local ABI; the current handoff
is [LOGIC_RATE_NEXT.md](LOGIC_RATE_NEXT.md). Exact sites and pins are in
`scripts/logic_rate_rewrites.py` and its generated-fixture tests. `nominal_frame` replaces
only an initializer's loaded frame operand with 1.0 at k>1: its stored coefficient
or integer duration stays in original-frame units, while its consumer keeps the
fractional delta or aligned integer quantum. It is not a global clock override.
`lerp_alpha` takes the loaded scalar coefficient explicitly and returns a binary32
coefficient with retention `(1-alpha)^(1/k)`; its original 0.05 data word is pinned.
Both operations retain the original statement and bypass the helper at x1.

Timeline `824AE3E8` advances only on the last observed clock +76 substep, returning
zero on other substeps before its prologue saves. Its original playback speed,
fractional accumulation and integer-crossing callback remain intact, including
speeds above one. Clock +76 keeps advancing during pause, preserving pause UI
playback; the gameplay alignment flag deliberately freezes then. The integer tick
`824AE728`, evaluator, cursor/latch handling and callback table are evidence pins,
not additional gates. The image checker now covers those callback words as well
as the original boarding table. No rewritten operation reads hidden PPC locals.

`tests/test_logic_rate_hooks.py` verifies pins, rejects changed evidence, checks
the localization parser, and emits a directly compiled C++ fixture for all
guard kinds and rates 1/2/3/4. The fixture verifies x1 original arithmetic,
integer cadence, periodic suppression, scalar scaling, timer bounds/object
exclusion, callback rejection, unchanged boundary bodies, and boarding
remaining-timer recurrence through saturation. Runtime/full-race
equivalence still requires the operator's guest build and repeated runs; see
`docs/LOGIC_RATE_NEXT.md` for traced units and the supervised-run workflow.

The optional `core::race_step_completed()` bridge reuses the existing
`824B1588` wrapper; it is called by `logic_rate_clock` only for the verified
clock, before rate publication or input sampling. It has no PPC operands,
return value, or context access. It reads the completed controller observation
under `race_mutex` and guest telemetry after task phases have joined
(`824A00C8 -> 8249F048`, waits at `8249F110`). No guest call or write occurs.
The previous observation retains its rate even at a start/finish boundary.
`tests/nui_hooks_test.cpp` exercises the existing clock wrapper and its guest
register/return behavior; `tests/race_telemetry_test.cpp` covers the reader,
CSV writer and first/countdown/final progression. The disabled path returns
immediately; dynamic task ordering remains an operator trace check described
in `docs/LOGIC_RATE_TELEMETRY.md`.

The same `824B1588` wrapper saves input r3.u32 before calling its original and
passes that scalar clock address to `logic_rate_clock`. The bridge never reads
or writes PPCContext registers; original return registers/LR remain intact.
Only clock `83E53810` is accepted. At x2 it verifies vtable/forced/nominal/scale
and original applied values, then writes +32 milliseconds, +36 seconds,
+40 normalized frames and byte +91. At x1 its clock adapter reads/writes nothing.
Race construction reuses `82246818`'s saved input r3.u32 object, after the
original constructor. Rate policy and readiness inspect checked guest memory
but make no guest call. `logic_rate_test` covers the byte contract, boundary
selection, malformed readiness, fixed race selection, pause and raw ordinals;
the existing `nui_hooks_test` clock wrapper covers PPC ABI preservation.
