# Interpolated race frames

knuckleslee's core (PR #467, `windows-core/src/live/`) keeps the game's logic
at 60 steps a second and shows races at the display's refresh rate: between
two game frames it draws extra images whose shader constants (camera, model
and bone matrices, light directions) are blended from the two frames. It is on
by default there, and only blends during the race proper; menus, pauses,
loading and camera cuts show real frames only. We are porting it in steps.
This differs from the Race step rate Test option
([high-frame-rate-races.md](high-frame-rate-races.md)), which shortens the
game's step instead.

## Step 1: pairing (2026-12-09)

`src/frame_pairing.*`, off unless `SFR_INTERP_PAIRING=1`; nothing on screen
changes. Blending needs each draw of a frame paired with the same draw of the
next frame, and his rules find what to blend by the names in the shader's
constant table. This step records both and logs, every 600 race frames:

`INTERP_PAIRING frames= measured= draws= pair_rate= lowest= below_95= with_view= with_bones=`

- **Pairing:** his order pairing (`pair_draws`): the k-th draw of a key in one
  frame pairs with the k-th draw of that key in the next. The key is his:
  draw function and caller, both shaders, primitive, count, and for an indexed
  draw where its indices start. Non-indexed draws have no source in the key:
  the ring effects (DrawVertices from 0x8280F2A8, his `ring_pc/ring_lr`) write
  their vertices to a new place every frame.
- **Race proper:** his `race_running` (race controller in state 10 or 11, not
  paused).
- **Rules:** his `rule_for` names (`u_ModelViewMatrix`, `gWvpMtx`,
  `u_ModelViewBoneMatrix`, ...), read from the constant table when a shader is
  made.
- `SFR_INTERP_PAIRING=2` also logs `INTERP_UNPAIRED`, the call sites of the
  draws that found no pair, most first.

Dolphin Resort Time Attack, Windows D3D12, 1280x720 (12 windows of 600 frames):

| | Pair rate | Frames under 0.95 | Draws with a view matrix | With bones |
| --- | --- | --- | --- | --- |
| Key with the vertex address | 0.937-0.989 | 97-436 of 600 | | |
| His key | 0.990-0.997 | 0-8 of 600 | 0.91-0.96 | 0.04-0.09 |

His fallback threshold is 0.95 ("cut had 0.82-0.91, ordinary frames >= 0.97",
`interp.h`), so with his key a blend would fall back on about 0.5% of race
frames. What still does not pair is the UP draws from 0x824C1558 and
0x82483350 and the indexed draws from 0x828097D8 and 0x82809528, whose counts
change from frame to frame. His core shows those from the next frame instead
of blending them (`take_next_draw`). The 2026-11-08 measurement
(98.6-99.0%) used a different key.

## Step 2: blend math and fallback policy (2026-12-10)

`src/frame_blend.*`, ported from his `interp.cpp` with his unit tests
(`tests/frame_blend_test.cpp`: the same cases and numbers):

- **Matrices:** a model-view step is taken rigidly (rotation and translation,
  a fraction t of the way) when it is rigid and under 60 degrees and 20
  units; a lerp when it is not rigid; not at all when it is larger.
- **Per constant (`blend_draw`):** model-view, normal matrix, the projection
  (the draw's own MVP * MV^-1, or the frame's), bones (each bone its own step,
  an outlier the body's), bone normals, light directions (normalized lerp),
  texture matrix (a wrapped scroll goes the short way), `u_TexBaseAlpha`.
  Everything else keeps frame N's value.
- **Draws that cannot pair (`take_next_draw`):** frame N+1's values with only
  the camera moved back; an orthographic (HUD) matrix is left as it is.
- **Policy (`decide`, `decide_live`):** real frames only when the pair rate
  is under 0.95, the camera cuts (over 30 degrees or 20 units), the camera's
  step or the zoom changes suddenly, or outside the race proper.

With `SFR_INTERP_PAIRING=1` the game now also reads each draw's model-view
and MVP, finds the frame's camera step and projection as his core does (the
most common value), and logs what `decide` would say for every race frame:

`INTERP_DECIDE frames= blend= no_previous= resized= pairing= camera_cut= camera_accel= fov_accel=`

Dolphin Resort, same run as above (13 windows of 600 race frames): 587-600
of 600 frames would blend. The others: pairing 0-8, camera_accel 0-4,
fov_accel 0-2, camera_cut 0-1, no_previous 0-8 (the first frame after a
pause or loading).

## Step 3: the pacer (2026-12-10)

`src/pacing/`: his display-time scheduler, copied from `windows-core/src/live/`
with only the namespace (`sfr::pacing`) and include paths changed, so it can be
compared with his line by line. `tests/pacing_test.cpp` is his
`live_pacing_test.cpp` the same way; it passes unchanged.

- `PacingDriver` keeps a logic clock from the 60 Hz frame arrivals and shows
  display time D the logic time D - L (L = one logic step plus a margin that
  grows with how late frames arrive and what an image costs).
- `plan()` lists the images to present before the next logic frame: blended
  images at t between two real frames, and the real one; `admit()` checks
  each again just before it starts, skipping it when it would miss its
  refresh or push the next logic frame back.
- It follows the display: a reported rate, the composition clock, flip
  statistics, VRR ranges. At 61 Hz or less it presents real frames only.

Only `RefreshRange` came from `display_info.h`; his Windows queries come with
the step that runs the pacer. Nothing calls it yet.

## Step 4: the pacer on our present thread, logging (2026-12-10)

`SFR_INTERP_PACING=1` runs his `PacingDriver` (`src/pacing_probe.*`) on the
present thread: each real frame's arrival, whether it was the race proper,
and the window's display rate (once a second, from Windows or SDL). Every
5 s of racing it logs what the pacer would have planned:

`INTERP_PACING frames= hz= real_only= interval_ms_p50= p90= late_ms_p50= p90= margin_ms= blends_per_frame= reals_per_frame= hold_ms_p50= p90= reanchors= real_dropped= skip_passed=`

`SFR_INTERP_PACING_HZ=<rate>` plans as for a display of that rate (his
`CORE_LIVE_REFRESH_HZ`). No image cost is fed in yet (the margin is his
2 ms floor), and frames are taken as shown at their targets: what is real
here is the logic clock, not the presents.

Dolphin Resort, Windows D3D12, `tailsmachine`:

- The window's display reports 60 Hz, so his pacer shows real frames only
  (`real_only=1`, no blends): at 60 Hz interpolation adds nothing.
- The 60 Hz logic arrives steadily: interval p50 16.66 ms, p90 17.0-17.5 ms;
  arrivals later than the clock p90 under 1 ms; 0-3 reanchors per 5 s.
- As a 144 Hz display: about 2.2 blended images per logic frame and a real
  one in 10-18% of them (refreshes rarely fall on a real frame), each real
  frame held about 18.4 ms (one logic step plus the margin).

## Step 5: running a recorded frame again (2026-12-15)

His core draws a blended image by running the previous real frame's
recorded render list again, after writing blended values over its constant
buffers ("re-execute", `device.cpp`): nothing is recorded twice. The same
works here on D3D12 and Vulkan, since a Plume list is begun without
"one time" use and can be submitted again once the GPU is done with it.
Two things stand in the way:

- **Resource states.** A list's barriers name the state each texture is in
  before them, but after a run the textures are in the states the list
  leaves them in. `patches/plume-first-states.patch` lets a list note each
  texture's state before every transition; before a run, a small list moves
  each texture back to the first state noted for it (D3D12: textures only,
  buffers fall back to COMMON after every submission anyway).
- **The list must stay intact.** Its upload ring, descriptor sets and
  released texture slots have to outlive its last run, and the swap-chain
  copy and overlays must not be in it.

`SFR_INTERP_REPLAY=<n>` (1-8, present thread, D3D12 and Vulkan) is this
step's experiment: during the race proper each frame's list is submitted
and waited for, then run n more times unchanged before the present's own
work (the copy to the window and the overlays) is recorded into a fresh
list. Every 5 s of racing it logs

`INTERP_REPLAY frames= runs= first_ms= run_ms= restored=`

(the first run and each further run, submit to completion, and how many
textures went back to their first state). Running a frame again must give
the same image; whatever changes shows which passes read what they wrote
earlier in the frame.

First measurement (2026-12-16, Windows, D3D12, RTX 4090, Dolphin Resort,
`SFR_INTERP_REPLAY=1`): the frame's list took 1.8-3.1 ms from submit to
done and running it again 1.5-2.9 ms, about the same; no texture needed its
state given back (`restored=0.0`: on D3D12 every texture the list moves ends
where it began). The race ran at full speed. Its screenshots show the same
scene, drawn correctly; they differ from a normal run by a few hundredths of
a second of race time, since each frame now waits for the GPU twice before
it is shown.

## Step 6: keeping a frame to run it again later (2026-12-22)

His core runs the previous real frame's list again *after* the next real
frame has arrived: the images between frames N and N+1 need N+1's
constants, so they are drawn by running N's list once N+1 is recorded, and
N's list is let go only once N+1 is shown (`recorded`, `guards` and
`time_images` in `device.cpp`). Step 5 ran a list at once, before its own
present; this step keeps it until the next one.

`SFR_INTERP_KEEP=<n>` (1-8; present thread, D3D12 and Vulkan): a whole race
frame's list is kept after it has been shown, and when the next real frame
reaches the present thread its list runs again n times, before that frame is
submitted. With `SFR_INTERP_PACING=1` it runs as many times as the pacer
plans blended images for that step instead (none at 61 Hz or less;
`SFR_INTERP_PACING_HZ` plans for a faster display). Nothing is blended or
presented in between yet: the next frame draws over whatever the runs drew.
What it takes:

- **The draws in a list of their own.** A kept frame's present (the copy to
  the window, the overlays) is recorded into one of two present lists and
  submitted together with the frame's list, so the kept list holds the
  frame's draws only.
- **Three upload rings, and slots one frame longer.** Frame N runs again
  while N+1 is shown and the guest already fills frame N+2's ring, so N's
  ring comes round for N+3, and the texture slots released while N (or the
  frames after it) was recorded are given out again only once N+1 has
  completed, which was submitted after N's last run (`src/frame_keep.h`,
  `FrameLifetime`; `tests/frame_keep_test.cpp`). The renderer keeps three
  rings whenever the switch is on.
- **Three frame lists.** The kept list is the one in flight; the one before
  it, run just before that was submitted, rests a frame before it is
  recorded into again. A list is never run while a run of it is still on
  the GPU: each run waits for the one before (its own fence, waited exactly
  once).
- **States on both sides.** Around each run a small list moves the kept
  textures from where the present left them back to where the kept list
  found them, and a second from where the list leaves them to where the
  lists recorded since expect them (his `fixups(before)` and
  `fixups(after)`), without touching the states Plume tracks.
- **Dropping it.** A flush lets the renderer give out every ring and slot
  again, so it drops the kept frame, and a frame part of which a flush
  submitted is not kept; a present on the guest's thread (an overlay page
  shown) drops it too.

Every 5 s of racing it logs

`INTERP_KEEP frames= kept= runs= lag_ms= wait_ms= gpu_ms= before= after= unused=`

(race frames presented, frames kept, runs, from a kept frame's submission
to its first run, the wait for the run before, a run's GPU time from
timestamps, state changes before and after a run, kept frames that never
ran).

First measurement (2026-12-22, Windows, RTX 4090, 60 Hz display, Dolphin
Resort, 3600 race frames a run, warm shader caches):

| | Frame ms, mean (p99) | Race speed | Kept | Runs a frame | lag_ms | gpu_ms |
| --- | --- | --- | --- | --- | --- | --- |
| D3D12, off | 16.729 (16.686) | 0.996 | | | | |
| D3D12, `SFR_INTERP_KEEP=1` | 16.732 (16.747) | 0.996 | 99.9% | 1 | 16.5-16.9 | 2.0-2.9 |
| D3D12, `=1` with the pacer at 144 Hz | 16.730 (16.720) | 0.996 | 99.9% | 2.2-2.4 | 12.6-13.9 | 1.8-2.8 |
| Vulkan, off | 16.669 (16.733) | 1.000 | | | | |
| Vulkan, `SFR_INTERP_KEEP=1` | 16.671 (16.705) | 1.000 | 99.9% | 1 | 16.6 | 1.7-2.6 |

- Each race frame's list ran again about one frame (16.5 ms) after it was
  submitted and shown, while the guest recorded the frame after the next;
  the run cost what the frame itself costs on the GPU (step 5: 1.5-3.1 ms).
  The race kept full speed. The few frames not kept had part of their list
  submitted by a flush.
- With the pacer (`SFR_INTERP_PACING=1 SFR_INTERP_PACING_HZ=144`) the
  kept frame ran 2.2-2.4 times a step, as many images as it plans; each run
  after the first waits for the one before (`wait_ms` 1.1-1.7 ms), which is
  why its frames are submitted later and `lag_ms` is shorter.
- No texture needed a state change around a run on either backend
  (`before=0.0 after=0.0`): the present leaves the framebuffer where the
  frame's list found it, and the frame's other textures end where they
  began, as in step 5.
- The Vulkan validation layer (Vulkan SDK 1.4.363, core checks, errors,
  warnings and information written to a file) reported nothing over a
  whole race with `SFR_INTERP_KEEP=1` (3000 runs). The D3D12 debug layer is
  not installed on that machine (`NATIVE_D3D12_DEBUG layer=0`), so D3D12
  ran unchecked.
- Screenshots show the same scene, drawn correctly, with and without the
  switch, at the same race time; by the end of the first lap the rivals'
  places differ between the runs (two runs without the switch were not
  compared with each other).

## Step 7: blending the kept frame's constants (2026-12-22)

His core draws an image between frames N and N+1 by writing N's shader
constants, blended toward N+1's, straight into the constant buffers N's
recorded list reads, and running that list again (`patch_constants` in
`interp.cpp`, called from `end_frame_interp`/`time_images` in `device.cpp`).
This step does that with the frame step 6 keeps.

`SFR_INTERP_BLEND=1` (with `SFR_INTERP_KEEP`):

- **Each draw noted as it is drawn** (`src/frame_blend_live.*`). The
  renderer notes every draw of a frame: the pairing key of step 1, its
  shaders' named constants, the values of those that have a blend rule
  (copied from the device's big-endian registers), its model-view and
  projection matrices, and where in the upload ring the draw's vertex and
  pixel constants are. The frame goes to the present thread with its
  present.
- **Paired and decided on the present thread.** When frame N+1 arrives
  there, its draws are paired with N's, its summary (pair rate, camera
  step, projection) is made, and step 2's policy decides as his
  `decide_live` does with the fallback on: the race proper on both frames,
  at least 95% of the draws paired, no camera cut or sudden turn or zoom.
  A pair it turns down runs nothing: the two real frames are shown alone.
- **Blended into the kept ring.** Before each of the runs of N, every
  paired draw's constants with a rule are blended (`blend_draw`, step 2)
  at t = 1/(runs+1), 2/(runs+1)... and written over N's in its ring; the
  others keep N's. Each run starts again from the two frames' noted
  values. N's own submission has finished before N+1 is handed over, and
  each run waits for the one before, so the GPU is not reading what is
  written.
- **Images of their own.** The run draws into the frame's image like N
  did, so, as his `held` copy does, the image is copied aside before the
  first run and back after the last, and each run's image is copied into
  one of its own (eight at most). Nothing is presented from them yet.
- **Checking.** `SFR_INTERP_BLEND_DUMP=<folder>` writes, every
  `SFR_INTERP_BLEND_DUMP_EVERY`'th blended frame (300) after
  `SFR_INTERP_BLEND_DUMP_SKIP` (0), at most `SFR_INTERP_BLEND_DUMP_COUNT`
  times (10), the real frame before (`<present>-a-real.bmp`), each blended
  image (`<present>-b<run>-t<t>.bmp`) and the real frame after
  (`<present>-c-real.bmp`). It waits for the GPU, so it is for checking
  only.

Where it departs from his core:

- **The runs come before N+1, not after it.** His core runs N+1's list
  first, copies its image to `held`, draws the blended images, and copies
  `held` back. Ours already has N+1's constants on the CPU before N+1 is
  submitted (the guest's thread recorded it), so the runs go first, as in
  step 6: the image held is N's, put back before N+1 draws, and N+1 is
  never drawn over.
- **Take-next is off**, as in his live patching: a draw whose data the game
  writes anew every frame (UP draws, the ring effects) keeps frame N's
  constants and vertices.
- **One thread.** He patches with up to four worker threads and patches the
  first image on his tracking worker; here it is the present thread, about
  0.7 ms a run (below).
- Pairing is his order pairing (step 1), not the position pairing his live
  core defaults to (`CORE_LIVE_INTERP_PAIR=1`).

Every 5 s of racing, after `INTERP_KEEP`, it logs

`INTERP_BLEND frames= measured= pair_rate= draws= pair_ms= considered= blended= <reasons> runs= written= patch_ms=`

(race frames handed over, those with a race frame before them and the
share of its draws they paired, draws a frame, the time to pair and
summarize, kept frames that could run and those that ran blended, why the
others did not, and per run the draws written and the time to blend and
write them).

Measured (2026-12-22, same machine and race as step 6: Windows, RTX 4090,
60 Hz display, Dolphin Resort, 3600 race frames a run, warm caches; the
blend lines are totals over the run's 5 s logs):

| | Frame ms, mean (p99) | Race speed | Ran blended | Runs a frame | patch_ms a run | lag_ms | gpu_ms |
| --- | --- | --- | --- | --- | --- | --- | --- |
| D3D12, off | 16.729 (16.684) | 0.996 | | | | | |
| D3D12, `SFR_INTERP_KEEP=1 SFR_INTERP_BLEND=1` | 16.729 (16.677) | 0.996 | 98.9% | 1 | 0.58-1.01 | 15.5-15.9 | 2.1-3.0 |
| D3D12, the same with the pacer at 144 Hz | 16.729 (16.677) | 0.996 | 98.5% | 2.1-2.3 | 0.65-0.89 | 11.0-12.6 | 1.8-2.7 |
| D3D12, `SFR_INTERP_KEEP=3`, blended, dumps | 16.730 (16.721) | 0.996 | 98.6% | 2.9-3.0 | 0.58-1.02 | 8.3-11.0 | 1.7-2.8 |
| Vulkan, off | 16.668 (16.712) | 1.000 | | | | | |
| Vulkan, `SFR_INTERP_KEEP=1 SFR_INTERP_BLEND=1` | 16.671 (16.766) | 1.000 | 98.8% | 1 | 0.67-1.03 | 15.5-15.9 | 1.6-2.8 |
| Vulkan, `KEEP=2`, blended, dumps, validation | 16.702 (16.763) | 0.998 | 98.9% | 1.9-2.0 | 0.69-1.12 | 11.5-13.5 | 1.0-1.8 |

- The race kept full speed. A frame has 680-940 draws; 99.0-99.9% of them
  pair with the frame before (5 s means), and almost all of those are
  written (`written=` is within a few draws of `draws=`). Pairing and
  summarizing a frame took 0.14-0.23 ms, blending and writing a run
  0.6-1.1 ms, both on the present thread before the real frame is
  submitted. The GPU time of a run (now with three image copies) is what
  step 6 measured.
- About 1.2% of the kept frames ran nothing: nearly all because fewer than
  95% of their draws paired (29-40 a race), the rest for a sudden turn (1)
  or zoom (2-4). No camera cut came up in this race's first lap.
- The Vulkan validation layer (written to a file, as in step 6) reported
  nothing over the whole race with two blended runs a frame, the copies
  and the dumps. D3D12 still ran without its debug layer.
- Looked at (`SFR_INTERP_BLEND_DUMP`, 6-7 dumps a run on both backends,
  1, 2 and 3 runs a frame): the scenery, the camera and the riders sit
  between the two real frames, in order (patches of the picture,
  block-matched in whole pixels against the real frame before, had moved
  a median 0.40-0.50 of the way to the frame after at t = 0.5 with one
  run; 0.21-0.25, 0.45-0.50 and 0.72-0.89 at t = 0.25, 0.5, 0.75 with
  three; 0.28-0.34 and 0.56-0.67 at 1/3 and 2/3 with two; the few outliers
  are dumps where the picture moved only a few pixels). The
  HUD and the other 2D (the timer, the place, the speed, the COM labels)
  are frame N's, unblended: the blended image shows the earlier frame's
  timer digits.

## Step 8: showing the images at the pacer's times (2026-12-22)

The launcher's **Smooth motion** switch (Graphics, off by default) sets
`SFR_INTERP_PRESENT=1`, which turns on steps 4, 6 and 7 with it and shows
their images. On a display faster than 61 Hz, during the race proper, each
image is presented at the refresh his pacer planned for it (his
`time_images`, `pace_enqueue`, `flush_time` and `pace_show` in
`device.cpp`):

- **The plan decides the runs.** When race frame N+1 reaches the present
  thread, the pacer plans the images before the next logic frame
  (`plan()`): blended slots at t in (0, 1) and, when a refresh falls on it,
  N+1 itself. Step 7's policy still decides whether N and N+1 can be
  blended; when it cannot, only the real slot is planned. Each blended
  slot is admitted again just before its run (`admit()`): one that would
  miss its refresh or push the next logic frame back is skipped. The run
  blends at the slot's t.
- **A pool of images.** A run's image is copied into an image of a pool
  (at most 16, made as needed), and N+1's image into another after its
  draws; each waits in the pacer's queue with its slot, and is given back
  once shown or dropped.
- **Shown when due.** The present thread looks at the queue between the
  work it records and while it waits for the GPU: an image whose Present
  is due is drawn into the window's next image (the usual blit, in a list
  of its own) and presented. Its idle wait ends a little before the next
  Present is due.
- **What it costs.** The pacer's margin follows what it is fed: the GPU
  time of each real frame (timestamps around its lists), of each run, and
  the time to blend its constants.
- **The window's clock.** On Windows the composition clock (DWM's vblank
  and period) is sampled once a second; D3D12's frame statistics are fed
  too, when the swap chain has them.
- **Anything else** (menus, loading, pauses, 61 Hz or slower, a present on
  the guest's thread) is presented as before, and whatever was waiting is
  dropped. Before the swap chain is resized the queue is dropped and
  nothing is shown until it is done.
- **Nothing for nothing.** Where no image can be shown (61 Hz or less, a
  rate not known yet, a Vulkan swap chain in FIFO), the renderer notes no
  draws and no frame is kept, so the switch costs nothing there.

Every 5 s of racing it logs

`INTERP_PRESENT frames= hz= queued= real_only= blends_per_frame= reals_per_frame= dropped= skip_passed= skip_budget= real_dropped= late_calls= call_ms_p50= p90= max= present_ms_p90= max= hold_ms_p50= p90= interval_ms_p50= p90= margin_ms= blend_ms_p90= real_ms_p90= flips= flip_late_p50= p90= flips_late= gap1= gap2= gap3= flip_lag= flip_held= direct= composed= reanchors=`

(images shown per logic frame, those dropped from the queue or never run,
Presents more than 1 ms after their issue time, the time between Present
calls and how long a call took, how long a real frame waited from its
arrival to its Present, the logic frames' spacing, the pacer's margin and
costs, and D3D12's flip statistics).

Where it departs from his core:

- **The runs come before N+1** (as in steps 6 and 7), so the real image is
  copied out after N+1 draws instead of being held while the blends draw.
- **Images at the frame's size.** He blits each image into a swap-chain
  sized image when it is made; here the pool holds the frame's image and
  the blit to the window happens when it is shown, so a shown image costs
  one blit and no more copies.
- **Present calls.** He presents with sync interval 1 when the slot comes.
  Here, in a window on a 144 Hz display, that held the GPU's queue up:
  each Present waited for the one before to flip, the real frames waited
  behind them, and the race dropped frames (377 skipped of 3600, frame
  time p99 60 ms). D3D12 now presents a refresh ahead with sync interval 0
  and no tearing (shown at the next refresh) and only with room in the
  swap chain: its frame latency is 1, and an image waits until the swap
  chain's latency object says the last one is through (his latency
  token). Vulkan presents only with Vertical sync off (immediate), at the
  image's own refresh; with it on (FIFO) presenting ahead filled the swap
  chain's queue and the present thread waited for images (race speed
  0.988, 827 frames skipped), so there it shows real frames only.
- **Polled, not timed.** He waits on the latency object and a timer; here
  the present thread looks between its own work and wakes up shortly
  before the next Present.
- **No VRR, no composition-clock switching.** Only DWM's vblank on
  Windows; elsewhere the pacer keeps to its own clock and the reported
  rate. D3D12's frame statistics are nearly always late in a window that
  is composed (the image is shown a refresh or two after the call), so
  `flips` there says little.
- Patching stays on one thread, as in step 7.

Measured (2026-12-22, `tailsmachine`: RTX 4090, the game's 1280x720 window
moved to the 144 Hz display (2560x1440, DWM composed), Dolphin Resort,
3600 race frames a run, warm caches; Smooth motion columns are ranges or
totals over the run's 5 s logs, ten windows a run):

| | Frame ms, mean (p99) | Race speed | Images a frame (blended + real) | Late calls | Call interval p50 (p90) | Real frame held p50 |
| --- | --- | --- | --- | --- | --- | --- |
| D3D12, off | 16.728 (16.679) | 0.996 | | | | |
| D3D12, Smooth motion | 16.733 (16.712) | 0.996 | 2.35 (2.00-2.31 + 0.07-0.20) | 1.8% | 6.94 (7.07-7.46) ms | 15.7-18.5 ms |
| Vulkan, off | 16.668 (16.725) | 1.000 | | | | |
| Vulkan, Smooth motion | 16.668 (16.713) | 1.000 | 2.35 (2.08-2.34 + 0.05-0.15) | 1.1% | 6.94 (7.02-7.43) ms | 20.5-28.9 ms |
| Vulkan, Smooth motion, validation layer | 16.701 (16.762) | 0.998 | 2.33 (2.05-2.31 + 0.08-0.16) | 1.2% | 6.95 (7.07-7.55) ms | 21.3-29.6 ms |
| D3D12, Smooth motion, 60 Hz display | 16.729 (16.673) | 0.996 | real only, nothing kept or run | | | |
| Vulkan, Smooth motion, Vertical sync on (\*) | 16.670 (22.514) | 1.000 | real only, no runs | | | |

(\*) A build before the last change, which still kept the frames there
(now nothing is kept or noted where nothing can be shown).

- At 144 Hz a logic frame is 2.4 refreshes, and nearly all of them now
  show an image: 2.35 a frame on both backends, none dropped from the
  queue, 53-71 blended slots a race skipped because their refresh had
  passed (about 1%). The Present calls are 6.94 ms apart (one refresh) at
  the median and 7.0-7.6 ms at p90; a call more than 1 ms after its issue
  time is 1.1-1.8% of them.
- The real frames are not late for the race: frame time, race speed and
  skipped frames (6-11 a race) are those of the runs without it. A real
  frame is shown 16-30 ms after it reached the present thread (one logic
  step plus the pacer's margin, 3.1-11.1 ms), which is the "about a frame
  later" the launcher's hint mentions.
- The pacer's costs: a run 0.6-3.5 ms of GPU time (p90 a window), a real
  frame 0.8-3.8 ms.
- At 60 Hz nothing changes: the pacer is `real_only`, no frame is kept or
  run, and frames are presented as before (the same frame times as off).
- Vulkan with Vertical sync on shows real frames only; its frame times are
  the 144 Hz refresh steps of a VSync-on window, and were not compared
  with a VSync-on run without Smooth motion.
- The Vulkan validation layer (written to a file) reported nothing over
  the whole Smooth motion race. D3D12 ran without its debug layer.
- The window was moved by a script onto the 144 Hz display, so it ran
  windowed and composed; full screen (independent flip) was not measured.

The Thor (AYN Thor, Android, Vulkan, 120 Hz; the release checks' case a:
Dolphin Resort with kicks, 9600 race frames, the 0.10.82 harness; the
branch's APK was installed over 0.10.82, and 0.10.82 put back after with
its settings unchanged):

- The pacer saw 120 Hz and was not `real_only`, but no frame was paced:
  the swap chain stays FIFO there with Vertical sync off (the driver
  appears to offer no immediate mode, and Plume keeps FIFO then), so
  Smooth motion shows real frames only on the Thor.
- A first build still noted every draw and kept every frame there for
  nothing (`drawn_ms` mean 10.35 against 9.70 without it). Now nothing is
  noted or kept when nothing can be shown, and the race matched the run
  without Smooth motion: `drawn_ms` mean 9.72 (9.70), 1.78 CPU cores
  (1.79), race speed 0.999 both; 39 and 20 frames skipped (0.10.82's own
  case a runs skip 28-37).
- Whether blended images would fit its GPU (about 10 ms a frame) is
  untested.

## Step 9: a Present behind a late flip (2026-12-23)

His `pace_flip_pending` (`windows-core/src/live/device.cpp`, PR #467) and the
composition clock's rate (`PacingDriver::composition` and `flip_lag`, in
`src/pacing/pacing_driver.h` since step 3, now fed).

- **His hold.** A D3D12 Present gives its latency credit back when it
  leaves for the display, not when it is on screen. With his sync interval
  1 and images that flip directly, a Present sent behind one that missed its
  refresh queues behind it, and so does every image after it: they stay a
  refresh late. So a due Present waits while more than `flip_lag` of the
  Presents before it are still to flip (`GetFrameStatistics` against
  `GetLastPresentCount`), shortly after the last Present only (2.5 +
  `flip_lag` refreshes).
- **Here it is off** (`SFR_INTERP_FLIP_PENDING=1` turns it on). Step 8
  presents with sync interval 0 and no tearing: at each refresh the newest
  finished image is shown, so a late flip does not keep the next ones late.
  Measured below, the hold made Presents late and dropped images.
- **Only with direct flips.** A window here is composed most of the time:
  its statistics succeed, but move a few times a second and jump several
  Presents at a time, a refresh or two late. His check, ported as it was,
  then held every Present for 2.5 refreshes (images a frame fell from 2.35
  to 0.92). The hold, and `composition`'s `direct`, now need at least 1 in
  4 Presents in each half second seen flipping on its own (the count one up
  since the last look): 40% or more of them when the window flipped
  directly, 6% at most composed. After the window was moved and resized
  during a race it sometimes flipped directly (independent flip), on main
  as well.
- **The flips and the composition clock** are looked at on every flush of
  the present thread (at most once a millisecond): each flip says how many
  refreshes after its target the image was shown, and a run of 30 at the
  same lateness is the window's `flip_lag`. DWM's vblank is fed to
  `PacingDriver::composition`: when its deltas are not multiples of the
  mode's refresh, the images leave at its rate (he saw 60 Hz under a 144 Hz
  mode), until the mode's refreshes are seen again. The reported mode now
  reaches the pacer only when it changes (his `pace_poll`), so it does not
  undo that every frame; the rate the two threads set is behind a mutex.
  On this desktop the composition clock ran at the mode's 144 Hz, so
  nothing switched.
- The report gains `flip_lag=`, `flip_held=` (images that waited) and
  `direct=`/`composed=` (half seconds of each). Vulkan is unchanged: its
  swap chain has no such statistics.

Measured (2026-12-23 and 24, `tailsmachine`: RTX 4090, D3D12, the 1280x720
window on the 144 Hz display, Dolphin Resort, 3000 race frames a run, warm
caches; sums over the race's 5 s logs). "Disturbed" moved the window 60 px
and back every 2 s and made it 80 px wider and back every 10 s, from the
race's first 5 s on. A 5 s log counts as direct when flips seen one
Present after another (`gap1` to `gap3`) are at least a quarter of the
images shown, for every build alike. Repeated refreshes: of the refreshes
between such flips, those that showed the image before again. A few runs on
both builds had a GPU dip from outside the game for some seconds
(`skip_budget` in the hundreds).

| Runs | Windows (5 s) | Flips | Images a frame | Dropped | Slots passed | Late calls | Present calls apart p50 / p90 / max | Flip late p50 (refreshes) | Repeated refreshes | Race speed |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| calm, main (3 runs) | 30 composed | 801 | 2.345 | 0 | 184 | 0.9% | 6.94 / 7.20 / 59.5 ms | 1.65 | - | 1, 1, 1 |
| calm, branch (hold off) (2 runs) | 20 composed | 1607 | 2.334 | 0 | 163 | 1.2% | 6.95 / 7.24 / 54.6 ms | 1.55 | - | 1, 0.999 |
| calm, hold on (2 runs) | 20 composed | 156 | 2.336 | 0 | 151 | 1.2% | 6.95 / 7.16 / 58.5 ms | - | - | 1, 1 |
| disturbed, main (6 runs) | 39 composed | 2842 | 2.316 | 13 | 556 | 1.2% | 6.95 / 7.22 / 68.9 ms | 1.50 | - | 1, 0.999, 1, 1, 0.998, 0.999 |
| disturbed, main (6 runs) | 21 direct | 11747 | 2.285 | 6 | 241 | 0.9% | 6.95 / 7.15 / 34.8 ms | 0.04 | 12.2% | 1, 0.999, 1, 1, 0.998, 0.999 |
| disturbed, branch (hold off) (9 runs) | 55 composed | 5114 | 2.308 | 22 | 828 | 1.2% | 6.95 / 7.19 / 76.2 ms | 1.54 | 8.7% | 0.996, 1, 1, 0.998, 0.995, 0.996, 0.999, 1, 0.999 |
| disturbed, branch (hold off) (9 runs) | 35 direct | 18582 | 2.276 | 20 | 337 | 1.2% | 6.95 / 7.20 / 34.8 ms | -0.08 | 18.7% | 0.996, 1, 1, 0.998, 0.995, 0.996, 0.999, 1, 0.999 |
| disturbed, hold on (5 runs) | 36 composed | 1327 | 2.197 | 1393 | 1774 | 3.4% | 6.95 / 7.21 / 57.0 ms | 1.61 | - | 1, 1, 0.999, 0.999, 1 |
| disturbed, hold on (5 runs) | 14 direct | 8883 | 2.200 | 408 | 550 | 31.3% | 6.95 / 7.48 / 37.3 ms | 0.10 | 6.7% | 1, 1, 0.999, 0.999, 1 |
| his check as ported (no direct test), calm (1 run) | 10 composed | 17 | 0.918 | 4137 | 4315 | 78.7% | 17.88 / 18.67 / 50.0 ms | - | - | 0.996 |

- **The hold did not pay.** Where the window flipped directly it waited
  for flips that had happened but were not in the statistics yet (they
  show a flip a little after its refresh, and the next Present is due
  0.5 ms after it): 31% of the calls came late and 408 images were
  dropped, 2.20 images a frame against 2.29 on main. It did line the
  Presents up with the flips (fewer repeated refreshes, 3% and 11% in its
  two direct runs), but in composed logs, where statistics moved in jumps
  of a few, it held images too and 1393 were dropped.
- **Without it** a late image does not keep the next ones late (sync
  interval 0). The branch with the hold off is main's pacing plus the
  looks at the flips and the clock (0.5 us a call for DWM's): images a
  frame, dropped and late calls are those of main, composed and direct.
  Repeated refreshes in direct logs spread widely on both (main 4%, 15%
  and 22% in its three runs that flipped directly; the branch 10% to 22%
  in five), with a higher median on the branch (22% against 15%): both
  had stretches with the flips a third of a refresh before their targets,
  where Presents shared a refresh.
- Race speed is the same in every group.

## What remains

The port's steps are done; Smooth motion is off by default. Left open:

1. **On by default** (his core's default) is for the maintainer to decide.
2. **Full screen** (independent flip, where a Present is not composed) and
   **VRR** displays were not measured, and his VRR switching was not
   ported: the pacer plans for the fixed refresh rate it is told, or the
   composition clock's (step 9). A window that flipped directly was
   measured only after being moved and resized (step 9).
3. **Vulkan with Vertical sync on** shows real frames only (above), and
   so does every Vulkan swap chain without an immediate mode, the Thor's
   among them: pacing FIFO would need presenting at the image's refresh
   without filling the queue, or a mailbox mode.
4. **The Mac** used for checks has a 60 Hz display only, where nothing
   changes; ProMotion displays are untested, and macOS has no composition
   clock fed to the pacer.
5. Still as in step 7: the HUD and other 2D of a blended image are frame
   N's, take-next is off, and patching is on one thread.
