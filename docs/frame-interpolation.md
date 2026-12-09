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

## Next steps

1. The blend math and fallback policy with his unit tests (pure code).
2. A pacer that shows real frames at display time, one game frame late.
3. Re-running a frame's recorded list with blended constants (Vulkan, D3D12;
   D3D11 keeps real frames).
4. Blending live, then a launcher setting. It is on by default in his core;
   ours will follow once it is measured on the Thor, Mac and Windows.
