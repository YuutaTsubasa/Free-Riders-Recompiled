# Photo mode

A free camera for a paused one-player race, with the HUD and the pause menu
hidden, and the screenshot key (or Start) saving the picture. Ported from
knuckleslee's photo mode in PR #467 (GPL-3.0:
`windows-core/src/live/photo_mode.h` for the camera and its controls,
`photo_probe.h` for how draws are moved). Code: `src/photo_mode.*` (pure,
tested in `tests/photo_mode_test.cpp`) and `photo_present` / `photo_draw` in
`src/guest_graphics_hooks.cpp`.

## Turning it on and getting in

- It is off unless the launcher's **Photo mode** switch (Screenshots section,
  `photo_mode=1`, `SFR_PHOTO_MODE=1`) is on. Off, nothing of it runs and the
  shaders read no constant tables for it. Phones never get it.
- Then **F9** enters it, and only while a one-player race is paused by its
  own pause menu: the race controller in state 10 or 11 with its pause owner
  held (his `race_running(read, true)`; the same addresses as the frame
  interpolation's `race_running`), and not a split-screen frame. F9 anywhere
  else is refused (`PHOTO_MODE refused` in game.log).
- No pad button, touch or Kinect gesture enters it: a race can't fall into it.
- F9 is photo mode's alone while it is on. The launcher refuses F9 for the
  screenshot key and for a player's keys (an error sound and the reason).
  Settings that already have it: a screenshot key on F9 gives way (the game
  gets none, kept for when photo mode is off); a control on F9 keeps it, as
  with the screenshot key, and the game then gets no photo mode. The launcher
  says which under that row.
  His core entered from the pause ring, where it took the Kinect Guide item's
  place; that ring is not ported.

## In photo mode

| | Pad | Keyboard |
| --- | --- | --- |
| Move (the camera's own axes) | Left stick | W A S D or the arrows |
| Look | Right stick | I J K L |
| Down / up (the game camera's up) | LT / RT | Q / E |
| Roll | LB / RB | Z / C |
| Speed (slow, medium, fast: 2, 10, 40 units a second) | R3 | Shift |
| Back to the game's camera | Back | Backspace |
| Save a screenshot | Start | Enter (or the screenshot key) |
| Show the controls again | X | H |
| Leave | B | Esc or F9 |

- The controls show on entering, a line at a time (2.5 seconds each) in the
  notice corner, and again with X or H. A notice is drawn after the frame is
  copied, so it is never in the screenshot.
- The game reads no input while photo mode is up, and after leaving until
  everything is let go (his Quarantine): the B that leaves would otherwise also
  close the pause menu. The pause menu takes no Kinect hand, touch pointer or
  spoken word meanwhile (the menu update `824578F0` is skipped, as his core
  does).
- The race leaving its pause leaves photo mode.

## How the camera moves

Nothing is written to the game. The game's camera stays where the race
stopped; each draw's vertex constants are changed on their way to the GPU:

- The free camera is an offset in the game camera's view space: a position and
  yaw, pitch and roll. `back` is its inverse.
- A draw that names a model-view (`u_ModelViewMatrix`) gets `back * MV`, and
  its `u_ModelViewProjectionMatrix` / `gWvpMtx` becomes `P * back * P^-1 * MVP`,
  with P = MVP * MV^-1. A draw with only an MVP uses the scene's P from the
  draws before it (the CPU-built view-space sprites, whose MVP is P).
- Skinned draws move each bone of their palette (`u_ModelViewBoneMatrix`), and
  their bone normals by the rotation.
- Normal matrices and light directions (`g_olsSunDir`, `u_LightSource[3]`,
  `g_hlGroundUp`, in vertex and pixel shaders) turn with the camera.
- Shadow receivers: the four shaders he verified (by XXH64 of the shader
  container) take the view position to the shadow map through rows of
  `u_TextureMatrix`; those rows get `T * forward` so the shadows stay on the
  ground. The 2026-12-24 run found two of his hashes in a Dolphin Resort race
  (`PHOTO_MODE shadow_projector hash=44cf78cc2ca135eb` and `f50534a3751c9e13`),
  which also checks our XXH64 and that our shader bytes are his.
- Only targets of the frame's size are moved: a shadow map keeps its light
  camera.

What is left out:

On the back buffer or a surface of its size:

- 2D: pixel-space draws (no viewport transform) and draws with an
  orthographic projection. On the back buffer that is the race HUD; the pause
  menu's top bar (the Kinect figure, the microphone) is drawn into a
  frame-sized surface first.
- The pause ring. Its buttons are 3D, drawn with only a `gWvpMtx` through a
  camera of their own (45 degrees, not the race's projection), so they don't
  fit the scene's projection (`Result::own_camera`).
- Kept: a quad over the whole screen (a fade) and a draw that samples a
  resolved frame (the scene's composite).

In the 2026-12-24 Dolphin Resort run (D3D12, 1280x720, the race paused just
after its start), a frame in photo mode had 778 draws moved and 71 left out:
20 of the race HUD, 39 2D draws into the top bar's surface and the ring's 12
buttons. 21 full-screen composites were kept as they were. Vulkan gave the
same picture. F9 while the race was running was refused.

## Limits

- The game culled the scene for its own camera: moving far shows holes.
- No field-of-view change, no orbit around the player, and no options menu
  (his has MSAA, anisotropic filtering, shadow size, render size, camera speed
  and FOV there).

## Checks

`SFR_TEST_PHOTO_AT=<present>[,...]` presses F9 at those presents;
`SFR_PHOTO_TRACE=1` logs what each draw of the first frame in photo mode did
(`PHOTO_DRAW`). game.log has `PHOTO_MODE enter / exit / refused / speed /
reset` and, once a second, `PHOTO_MODE frame` with the counts of draws moved,
hidden and left alone.
