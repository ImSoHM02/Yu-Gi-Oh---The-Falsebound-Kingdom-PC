# Cut-scenes on PC: read from the disc image

The cut-scene player (`decomp/src/game/event.c`) reads three tables: the offset table (`evt_offsets`), the commands (`evt_commands`) and
the ids (its own `.rodata`, `evt_ids`, plus the count 51). `src/port_events.c` reads all of them from the disc image's own `main.dol` at
start (Aurora's `DVDGetDOLLocation`), retail or with the toolkit's code patch "More cut-scene numbers" (`toolkit/EVENTS.md`; handbook
3.4), so an image whose cut-scenes were changed by the toolkit plays its own cut-scenes on PC.

## How it works

* `port_events_from_dol()` reads the player's 15 instructions that address the tables (`evt_cmd_mark` mark, `evt_cmd_call` call,
  `evt_cmd_jump` jump, `evt_start` start, `evt_start_id` start by id). All retail: the tables at their retail places, 51 scripts. Only the
  16-bit immediates changed, the four command-base reads agree, the two counts and the search rounds agree, and the `FKEV` header of the
  area matches them: the code patch, its area read as one block (up to 255 scripts). Anything else (another tool's change, a damaged patch)
  is refused with one `[events]` line. There is no other copy (the program carries no game data, `dol-data.md`): the game then does not
  start, and the start check's message says why (`port_events_error`, `port_doldata_start_check`).
* The player reads the result through the names it already had (CMake renames `evt_offsets`/`evt_commands` to `port_evt_offsets`
  (256 entries) and `port_evt_code`) and, under `TARGET_PC`, three new ones: `port_evt_ids` and `port_evt_count` (the id search and the
  start-by-number limit) and `port_evt_light_ids` (the 51 ids at `0x801810B8` the 3D pass picks the god scenes' lights from).
* Mods: `data/events.bin` replaces the whole block; it may also be in the extended (`FKEV`) format with its own ids
  (`mods.md`, "Event scripts").
* The text bank comes from the disc too (`dol-data.md`): an image whose text was edited by the toolkit shows its cut-scenes on PC with
  its own messages, whatever layout the text has (the code patch stores it shared, below its area).
* `PORT_TRACE_EVT=1` traces the player's commands (`[evt]` lines).

## Decomp edits (all `#ifdef TARGET_PC`, GameCube objects byte-identical)

`decomp/src/game/event.c`:

* after `evt_ids`: the `extern` declarations of `port_evt_ids`, `port_evt_count`, `port_evt_light_ids` and three macros,
  `EVT_ID_TABLE`, `EVT_ID_COUNT`, `EVT_LIGHT_ID(s)` (on the GameCube `evt_ids`, `EVT_SCRIPT_COUNT`, `evt_ids[s]`; on PC
  `port_evt_ids`, `port_evt_count`, `port_evt_light_ids[s]`). The port always provides the disc's ids, so the compiled table is unused
  on PC and not in the executable (`dol-data.md`);
* `evt_start_id`: the search runs over `EVT_ID_TABLE` up to `EVT_ID_COUNT`;
* `evt_start`: `index >= EVT_ID_COUNT` plays nothing;
* `evt_draw_3d`: `switch (EVT_LIGHT_ID(g->script))`. On PC a script past 50 (and script -1, stored as 255) gets 0 instead of a read past
  the 51-entry array; the console reads other `.rodata` there, which holds no god id (handbook 3.4), so the lights are the same.

## Tests

The self test (`port_selftest_moddata.c`, "events from the disc") checks that the retail image gives 51 scripts in the game's layout,
with the ids and light ids; that a patched copy of the user's `main.dol` made in the test (two new scripts, ids 9100/0 and 9100/10)
gives 53 scripts, passes the player's check, installs and reads back; that damaged patches are refused; that a retail-format
`events.bin` on top gives back 51 scripts with the image's ids; and that damaged `FKEV` files are refused.
