# World Grand Prix cups and Story Mode (Issue #479)

Issue #479 asked for two things, as in Sonic Riders and Zero Gravity:

1. the game's story mode, called "World Grand Prix", is named **Story Mode**;
2. a new **World Grand Prix** mode races every course back to back for points,
   in two cups: a **Standard Cup** (the eight courses as they are) and an
   **Expert Cup** (their expert versions).

Neither the game's files nor its executable are changed: the name is changed
in the text files as the game reads them, and a cup is a run of the game's own
Free Races that the port chains together, with its points and standings drawn
by the port over the game (like the achievements page, [achievements.md](achievements.md)).

## Playing a cup

On Free Race's **course page** (Offline Mode › Free Race › Normal Race) a tag
in the bottom left says **RB World Grand Prix**. RB (or the key bound to it)
opens the cup choice:

| | Choose | Start | Cancel |
| --- | --- | --- | --- |
| Controller | D-pad up / down | A, START | B, BACK |
| Keyboard | arrow keys | Enter | Esc |

After choosing, the game goes on to the character and gear pages as for any
Free Race; the cup's first course replaces the one on the page. After each
race's results, **Return to Course Select** on the results ring (or any other
item that leaves the race for the menus) goes straight on to the cup's next
course, with the **standings** over its loading screen: each racer's place
and points in the race just run and their total. **Retry** runs the same race
again; only a finish that leaves the race counts. After the eighth race the
**final standings** come up over the menus; A closes them. Going back to the
main menu from the pause menu leaves the cup.

For testing, `SFR_GRAND_PRIX_RACES=<n>` makes a cup of the first n courses.

Points per place: 10, 8, 6, 5, 4, 3, 2, 1 (`src/grand_prix.h`). Equal totals
are ordered by wins, then by the place in the latest race.

## How it works

### The cup (`src/grand_prix_hooks.cpp`, `src/grand_prix.h`)

The scene manager (`[0x83E52E24]`) keeps the next scene asked for and its
settings, which the race reads when it is built:

| Offset | Meaning |
| --- | --- |
| +8740 | scene: 1 the menus, 2 a race, 3 the story |
| +8744 | course, 1..8 |
| +8749 | race type (0 Free Race, 1 the story) |
| +8750 | course kind: 1 standard, 2 expert |
| +8745..+8752, +8764 | the rest of the race's settings; +8768 the menu page to return to |

- **Start.** The menus' way out `8245E6B0` writes these from the menu's
  choices. When a cup was chosen and the request is a Free Race, the hook
  replaces the course with the cup's first and the kind with the cup's, and
  keeps all the settings.
- **Each race.** The race scene's update `82247528` leaves when its +164 is
  set (1 the story's next scene, 2/3 the menus). For a cup's race the hook
  reads every racer's place (the progress entries, +0x358) and whether it is a
  computer (+0x74), and the characters from the racers' settings
  (`[[0x83E52FDC]+4]`, 48 bytes each, +12 the character), adds the points, and
  once the game has asked for the menus asks the scene manager for a race
  again, with the kept settings and the next course.
- **Standings.** Shown when the next course is asked for, they close when its
  race starts (the plain loading's object `[0x83E52F48]` comes and goes).

### Story Mode (`src/font_text_patch.h`)

The game's texts are glyph numbers of a font each text file carries
([translation.md](translation.md)). The decompressing file read `824D3B10`
reads a pack's first 0x1000 bytes alone, then the rest in pieces into one
buffer that holds the whole file. Once its last piece is in, a pack with a
font has every string that is exactly the mode's name rewritten in place:
only into a text that is not longer and whose every letter the file's own
font has, padded with the end mark, so nothing moves and nothing is drawn
that the game does not have.

### The pages (`src/grand_prix_overlay.h`)

Drawn in software like the achievements page and shown over the frame on
their own screen layer (`ScreenLayerOwner::grand_prix`, under the
achievements'). While a page is up the game reads no input
(`set_input_held`). Choosing a cup says "ok" to the course page for the
player (`nui_say_soon`), which moves on as A would.

## Tests

- `tests/grand_prix_test.cpp`: points, ties, course order, a whole cup.
- `tests/font_text_patch_test.cpp`: a made-up pack: whole-string matches only,
  shorter texts padded, a longer text or a letter the font lacks left alone.
- `tests/achievement_ui_test.cpp`: the Grand Prix layer draws under the
  achievements' and only while shown.
