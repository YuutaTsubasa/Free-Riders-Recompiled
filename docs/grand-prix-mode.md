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
opens the cup choice. The tag is only on that page: it goes the moment the
menus leave for a race, in the present after the page stops updating, and is
never drawn while a race (its pause ring, results and replay too) is running
or a cup page is up (`grand_prix::hint_shown`, Issue #485).

| | Choose | Start | Cancel |
| --- | --- | --- | --- |
| Controller | D-pad up / down | A, START | B, BACK |
| Keyboard | arrow keys | Enter | Esc |

After choosing, the game goes on to the character and gear pages as for any
Free Race; the cup's first course replaces the one on the page. After each
race's results, **Return to Course Select** on the results ring (or any other
item that leaves the race for the menus) goes back to the course page, where
the **standings** come up: each racer's place and points in the race just
run and their total. The first eight are listed (the places that score), and
the player in a ninth row when further down. A closes them and goes straight
on to the cup's next course. **Retry** runs the same race again; only a
finish that leaves the race counts. After the eighth race the **final
standings** come up instead; A closes them and ends the cup. Going back to
the main menu from the pause menu leaves the cup. While a cup is under way the
course page shows no tag and RB does nothing there, so a cup cannot be
restarted from its first course by accident (Issue #485); leave it through the
main menu to choose again.

For testing, `SFR_GRAND_PRIX_RACES=<n>` makes a cup of the first n courses,
and `SFR_GRAND_PRIX_AUTO_NEXT=<seconds>` closes the standings as A would once
they have been up that long, so an unattended run can play a whole cup.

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

- **Each race starts at the menus' way out.** `8245E6B0` writes these from
  the menu's choices. When a cup was chosen there (or one is under way) and
  the request is a Free Race, the hook puts the cup's next course and its
  kind (standard or expert) in place of the picked ones; the rest (rules,
  laps, characters, gear) stays as the player set it. Anything that is not a
  Free Race ends the cup.
- **Each race ends at the results.** The race scene's update `82247528`
  leaves when its +164 is set (1 the story's next scene, 2 the menus from the
  results ring, 3 the main menu). For a cup's race left with 2 the hook reads
  every racer's place (the progress entries, +0x358) and whether it is a
  computer (+0x74), and its character (+100, the number the Avatar code uses
  too, 17 for the Avatar, `avatar_state.h`), and adds the points.
  Left any other way, the cup ends.
- **Why not race to race.** Asking the scene manager for the next race
  straight from a race's end (rewriting +8740 after the race asked for the
  menus) builds the race without what the menus set up, and the game reads
  guest address 0x70 and stops (`GUEST_ACCESS_VIOLATION`). Each race
  therefore goes through the menus, as the game's own Free Races do.
- **Standings.** Shown over the menus the race goes back to; A closes them
  and picks the course page's course, which the cup's next one then replaces.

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

The cup choice, the standings and the final standings are drawn by the port
in software and shown over the frame on their own screen layer
(`ScreenLayerOwner::grand_prix`, under the achievements'). They are made to
look like the game's own menus:

- **Letters: the game's own font.** Every text file the game reads carries
  its font (glyph records and glyph pages, [translation.md](translation.md)).
  When the decompressing read `824D3B10` finishes a pack with a font, the
  port reads its glyphs and pages (`font_text::read_font`) and keeps the font
  with the most letters (`GrandPrixOverlay::offer_font`); the pages draw every
  letter from its cell (23 x 34 texels, drawn at 22 px, baseline 27), tinted,
  with a soft shadow. A letter the font lacks (say a kanji of 順位 that no menu
  text uses) is drawn with the host's font instead (Segoe UI on Windows,
  `overlay_canvas.h`), and so is everything until the game has read its first
  text file. A label too wide for its place is squeezed, as the game squeezes
  its own.
- **Shapes: the game's style.** Bars lean right with a gloss on their upper
  half and a light top edge, like the ring's labels; the title is a dark bar
  from the left edge with a yellow tab, like a page name; the cups are glossy
  ring bubbles in a white rim (yellow when picked) with a label bar; the
  rows of the standings step to the left as the game's lists do; ranks are
  large in gold, silver and bronze. These are drawn, not taken from the
  game's textures: its menu parts are DXT pictures laid out by the menu code,
  which the port would have to find and lay out again per language.
- **Background.** The standings wait until the menus are up after a race
  (the course page the results ring goes back to) rather than showing over
  the black loading screen. Under every page lies the game's menu blue,
  darker towards the bottom and opaque, so none of the course page (its
  records, its course names) shows through.
- **Racer names: the game's own.** The menu texts (the file with 901
  strings) name the racers at 276 to 292 (SONIC .. METAL SONIC, 293 the
  Avatar) in each language; the standings use those, written in the game's
  font. A rider's character number (+100) does not
  follow that order (7 is Dr. Eggman, 4 Jet): the game turns one into the
  other with a table of its own (32-byte records at 0x8217C7B4 whose first
  word is the text, and the same as halfwords at 0x82198940), which
  `grand_prix::name_text` repeats as 18 small numbers. Before the game has
  read its menu texts, English names stand in.
- **Nothing of the game is stored.** The font and the names are read from
  the player's own files in memory while the game runs; nothing is written to
  disk or kept in the repository.

### Languages

The Story Mode name and the pages' own words come in the game's six
languages. The menus name the story mode in three texts (316, 338 and 832
of the menu file); in each language they are:

| Language | The game's name | Renamed to |
| --- | --- | --- |
| English | World Grand Prix | Story Mode |
| Japanese | ワールドグランプリ | ストーリーモード |
| German | Weltmeister- / schaft (two lines) | Story-Modus |
| French | World Grand / Prix (English, two lines) | Mode Histoire |
| Spanish | World Grand / Prix (English, two lines) | Modo Historia |
| Italian | Gran Premio / Mondiale (two lines) | Modalità Storia |

Every new name is shorter than the old one, and is written only where the
file's own font has all its letters (`font_text::replace`); otherwise the
text is left as the game had it. The cups keep the game's own name for the
mode in each language (Weltmeisterschaft, World Grand Prix, Gran Premio
Mondiale, ワールドグランプリ). All six were checked in the game
(`SFR_GAME_LANGUAGE`): each renames its three texts, and the ring shows the
new name on one line where the old one took two. The mode's description
(which tells of the in-story World Grand Prix) is left as it is.

While a page is up the game reads no input (`set_input_held`) and hears no
words (`grand_prix_page_open`): a spoken "OK" would otherwise start a race on
the course page hidden under the standings. Choosing a cup
says "ok" to the course page for the player (`nui_say_soon`), which moves on
as A would; closing the standings between races does the same.

## Tests

- `tests/grand_prix_test.cpp`: points, ties, course order, a whole cup.
- `tests/font_text_patch_test.cpp`: a made-up pack: whole-string matches only,
  shorter texts padded, a longer text or a letter the font lacks left alone;
  the game's font read from a made-up page; the name in each language.
- `tests/achievement_ui_test.cpp`: the Grand Prix layer draws under the
  achievements' and only while shown.
