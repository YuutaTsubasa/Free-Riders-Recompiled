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

## Next steps

1. Running the pacer on our present thread: real frames at display time,
   one game frame late.
2. Re-running a frame's recorded list with blended constants (Vulkan, D3D12;
   D3D11 keeps real frames).
3. Blending live, then a launcher setting. It is on by default in his core;
   ours will follow once it is measured on the Thor, Mac and Windows.
