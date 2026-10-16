# Cut-scenes on PC: read from the disc image (2026-10-17)

The cut-scene player (`src/game/unit_800CFFBC.c`) reads three tables: the offset table (`lbl_8017AF80`), the commands (`lbl_8017AFE8`) and
the ids (its own `.rodata`, `evt_ids`, plus the count 51). Before this change the port took the first two from the `main.dol` copied at
configure time (`port/tools/extract_dol_data.py`) and the ids from the compiled C, so an image changed by the toolkit's Cut-scenes tab played
the retail cut-scenes on PC. Now `port/src/port_events.c` reads all of it from the disc image's own `main.dol` at start (Aurora's
`DVDGetDOLLocation`), retail or with the toolkit's code patch "More cut-scene numbers" (`port/toolkit/EVENTS.md`; handbook 3.4).

## How it works

* `port_events_from_dol()` reads the player's 15 instructions that address the tables (`fn_800D2070` mark, `fn_800D20E4` call,
  `fn_800D2134` jump, `fn_800D34AC` start, `fn_800D378C` start by id). All retail: the tables at their retail places, 51 scripts. Only the
  16-bit immediates changed, the four command-base reads agree, the two counts and the search rounds agree, and the `FKEV` header of the
  area matches them: the code patch, its area read as one block (up to 255 scripts). Anything else (another tool's change, a damaged patch)
  is refused with one `[events]` line and the configure-time copy is used, as before.
* The player reads the result through the names it already had (CMake renames `lbl_8017AF80`/`lbl_8017AFE8` to `port_evt_offsets` (now
  256 entries) and `port_evt_code`) and, under `TARGET_PC`, three new ones: `port_evt_ids` and `port_evt_count` (the id search and the
  start-by-number limit) and `port_evt_light_ids` (the 51 ids at `0x801810B8` the 3D pass picks the god scenes' lights from).
* `PORT_EVENTS=build` forces the configure-time copy (for comparisons).
* Mods: `data/events.bin` still replaces the whole block; it may now also be in the extended (`FKEV`) format with its own ids
  (`mods.md`, "Event scripts").
* The text bank is still the configure-time copy (`text_host.c`): an image whose text was edited by the toolkit shows its new
  cut-scenes on PC with the retail messages. The code patch stores the text with identical messages once, which does not change any
  message, so the retail copy reads the same.

## Decomp edits (all `#ifdef TARGET_PC`, GameCube objects byte-identical)

`src/game/unit_800CFFBC.c`:

* after `evt_ids`: the `extern` declarations of `port_evt_ids`, `port_evt_count`, `port_evt_light_ids` and three macros,
  `EVT_ID_TABLE`, `EVT_ID_COUNT`, `EVT_LIGHT_ID(s)` (on the GameCube `evt_ids`, `EVT_SCRIPT_COUNT`, `evt_ids[s]`);
* `fn_800D378C`: the search runs over `EVT_ID_TABLE` up to `EVT_ID_COUNT`;
* `fn_800D34AC`: `index >= EVT_ID_COUNT` plays nothing;
* `fn_800D176C`: `switch (EVT_LIGHT_ID(g->script))`. On PC a script past 50 (and script -1, stored as 255) gets 0 instead of a read past
  the 51-entry array; the console reads other `.rodata` there, which holds no god id (handbook 3.4), so the lights are the same.

## Tests

* Self test (`port_selftest_moddata.c`, "events from the disc"): the retail image gives 51 scripts in the game's layout, equal to the
  configure-time copy, with the ids and light ids; a patched copy of the user's `main.dol` made in the test (two new scripts, ids 9100/0
  and 9100/10) gives 53 scripts, passes the player's check, installs and reads back; three damaged patches are refused; a retail-format
  `events.bin` on top gives back 51 scripts with the image's ids; three damaged `FKEV` files are refused.
* Retail image, paced, story 1's opening: frames 1000, 1100, 1200, 1290 and 1400 pixel-identical between the disc's block and
  `PORT_EVENTS=build`, and the `[evt]` trace identical.
* An image with the code patch (a new script 51, id 9100/0, started by `y01.lsc` after the opening, then the retail script 38 by its id):
  the opening, the new scene's three lines with their portraits, script 38 and mission 1's map talk play (`PORT_TRACE_EVT=1`).
* The same new scene from a mod on the retail image (`data/events.bin` in the `FKEV` format plus `files/y01.lsc`).
