# Team departure and the first battle on PC (2026-10-08)

Task: in story mode's mission 1 map scene a team that was ordered out never left its base, so no battle started
(`file-conversion.md`, "How far story mode gets", blocker 2). State: **solved.** A scripted team now leaves its castle,
marches to the enemy castle, meets a wolf, fights the first battle (scene 3), gets the results and returns to the map scene.
Two causes, one of them in the input and one in the decomp's data.

## Cause 1: the scripted input never closed the base menu (category a, no code change)

Traced with `PORT_TRACE_UI=1` (new, `port_loop.c`: one `[ui]` line whenever the map menu state, the pointer or a player
unit's flags change):

* The old script pressed A every 40 frames in the base menu. A at "Where should the team go?" (phase 11) runs `map_send_unit`
  (unit `flags` 0x26: selected, destination set, bit 0x20 = "leave the garrison") and goes back to "Choose a team." (phase 10);
  the next A at phase 10 clears bit 0x20 again (`map.c` line ~3447, picking the team again) and goes to phase 11. So the
  unit alternated between `flags` 0x26 and 6 for ever, which is the state the earlier report saw.
* `map_unit_leave_base` (the code that actually sends a garrisoned unit out, called for every garrisoned unit with `flags & 0x20`) **returns 0
  while the base menu is open**: its first statement is `if (side == 0 && mode == 2 && (phase == 0xA || phase == 0xB || (0x1E..0x27)
  || (0x32..0x3B))) return 0;`. This is in the original (the asm at 0x80019638 has the same compares: `cmpwi 0x14(r4), 2`; `0x18(r4)`
  against 0xA, 0xB, 0x1E..0x27, 0x32..0x3B), so it is the game's design: the order is only carried out once the player leaves the menu
  (B). The C of `map_send_queue`, `map_send_unit` and `map_unit_leave_base` is right (the other order site, `map_input` phase 1, is for units that are
  already out on the map and correctly has no 0x20).
* Verified: with `B, B` after the order, unit 0 `flags` go 0x26 -> 7 (bit 0, out on the map), the unit walks at 0.5 map units per frame
  and is on its way for about 700 frames.

## Cause 2: the battle's command menu table was a zero placeholder (category c, decomp data; one decomp edit)

After the team met the wolf (map mode 3 event at about frame 9009, mode 9 engagement at 9157, scene 3 at 9278) the battle stayed in
phase 5 (the monster's command menu) for ever: A did nothing. `PORT_TRACE_BATTLE=1` (new, `port_loop.c`) showed the state machine
stuck at `phase 0x05` with no change of any kind. In `battle_turn_step` phase 5 reads `battle_menu[0].e[i]`, and takes a pressed button
only for entries with `e->name != NULL`. `battle_menu` is the original's 0x150-byte `.data` table at 0x8018C3E8 (4 rows of 7 entries
`{ button mask, enabled, kind, pad, name, message index, pad }`), which `src/game/battle.c` declared as
`static BattleMenuRow battle_menu[4] = { 0 };` ("the .data table holds pointers and is left zero here": a layout placeholder from
the coverage phase; battle.c is not linked in the decomp build, so nothing had ever used it). All names were NULL, so no command could
be chosen.

**The decomp edit** (`src/game/battle.c`, commit `22c6694`): the table is now defined with the original's contents, generated from the
dtk asm of the unit (`lbl_8018C3E8`): names are `&effect_rodata_head[off]` (the ten Shift-JIS strings already in that file) and, in
row 1, `battle_menu_skill_codes[0..2]` (the skills' glyph buffers; an `extern` declaration in front). The initializer lists the fields in order, so
the `enabled:1, kind:7` bit-field byte comes out as 0x80 | kind on the console (MSB first) and right on the PC (LSB first). Nothing else
changed. Match check: `python configure.py && ninja -j4` prints `build/GYFEA4/main.dol: OK`; `build/GYFEA4/report.json` before and
after: all 2,813 functions identical in `fuzzy_match_percent`, no unit measure changed; `equiv_check.py --no-detail`: 243 OK, 52 NOTE,
5 WARN (the same five as before: `map_units_move`, `battle_build_arena`, `battle_setup_models`, `battle_update`, `battle_result`).

## How far it gets now

`story_input.py --battle 30000` (the script of this task: the story timetable up to the base menu, the cursor to the enemy castle, the
order, B B, then A every 40 frames) in an unpaced run:

| Frame | What happens |
|---|---|
| 8020, 8060, 8100 | base menu opens on the castle, "Choose a team.", "Where should the team go?" |
| 8160 to 8265 | the stick moves the cursor from x -416 to the enemy castle at x 1024 (13 map units per frame at full stick) |
| 8300 A, 8340 B, 8380 B | order given (`flags` 0x26), menu closed, `flags` 7: the team marches |
| 9009 | map mode 3: the wolf's window "GRRRR..." waits for A |
| 9157 | map mode 9 (engagement), pointer flies to the foe |
| 9278 | scene 3 (battle, stack 2 over the map scene): wolf 750 hp against Feral Imp 800, Celtic Guardian 800, Kuriboh 480 |
| 9380 to 11900 | each monster's turn: A = attack; hit points go down on both sides (wolf 750 -> 8, Kuriboh 480 -> 357), energy drops to 0 |
| 11896 to 12027 | result phases 0x80 to 0x83: the experience window (Yugi Lv 1 Exp 14, Feral Imp 12, Celtic Guardian 14, Kuriboh 14) |
| 12500 | scene 6 again: the map scene is re-entered (the three map files reloaded through the load hook), the team stands on the map, command window "MOVE / ? TEAM" |
| 30000 | still running, no crash (441 frames/s; 9.75 million prims, 0 with a bad vertex program) |

Screens (all outside the repo): `<home>/AppData/Local/Temp/ps/fbki_shots/r4/frame_09500.png` (the wolf's window; r4 is the run
before the battle menu fix), `r7/frame_09700.png` and `r8/frame_11000.png` (battle commands in progress), `r8/frame_12000.png` (results),
`r8/frame_13500.png` (back on the map), `soak1/frame_12000.png` and `soak1/frame_29900.png` (the same flow through `--battle`).
In every battle screen of that session the 3D arena and the monsters are dark (the lighting problem that `lighting.md` solved the same
day: the same run now shows the arena and lit monsters); the HUD panels, hit points and results are right.

## Run commands

Build (build dir `<home>/AppData/Local/Temp/ps/fbki`; the first build takes a long time because of Aurora's dependencies):

    python port/tools/pcbuild.py --build-dir "<home>/AppData/Local/Temp/ps/fbki" --aurora "<main checkout>/build/port-eval/aurora" --dol "<main checkout>/orig/GYFEA4/sys/main.dol" configure
    python port/tools/pcbuild.py --build-dir ... --aurora ... --dol ... build yugioh_fk

Run (the traces are environment variables; `PORT_TURBO=1` is the unpaced retrace):

    python port/tools/story_input.py --battle 30000 > script.txt
    PORT_TURBO=1 PORT_TRACE_UI=1 PORT_TRACE_BATTLE=1 PORT_TRACE_MAP=300 yugioh_fk.exe --disc <iso> --frames 30000 --log-every 500 ^
        --input-script <contents of script.txt> --shot-dir <dir outside the repo> --shot 9400,12000,13500,29900

* `PORT_TRACE_UI=1`: `[ui]` lines in the map scene (mode, phase, hover side.unit and count, `pick_side/pick_unit`, base menu base/slot/kind, queue,
  pointer position, flags of the player units that are not 0).
* `PORT_TRACE_BATTLE=1`: `[battle]` lines in the battle scene (phase, turn queue head and position, acting mask, command window side
  and monster, banner, flags, skill slot, intro, and hp/energy of the six monsters). `cmd side` shows `256` while no window is open (the
  field is an `s32` holding a byte pair; harmless).
* `PORT_TRACE_MAP=<n>`, `PORT_TRACE_EVT=1` as before (`file-conversion.md`).

## Other findings

* `BattleMenuEntry` (`battle.h`) has a pointer, so its `sizeof` is 0x18 on x64 (0x0C on the console); nothing reads the table by raw
  offset (all access is by field), so this is fine. The `enabled`/`kind` bit-fields are LSB-first on the PC; only named access is used.
* A battle in which the monsters spend all their energy ends with the foe still alive (8 hp here) and the results: the scripted
  A (attack) costs energy, so this is the game, not a bug. Use other commands to win.
* No other zero data placeholder of that kind is left in `src/game/*.c` (grep for "left zero"/"placeholder"/"zero here").
* The three cleanups of the task were done (commit `43c223f`): `gxstate_host.c` no longer pads the `gfx_draw_main_tex_fullscreen` record (the decomp
  does under `TARGET_PC`), its bad-vertex-program check is a counter and a log ("drawn anyway", the number is in the final summary
  line), and `model_host.c` no longer redirects `hsdInitClassInfo`. Regression runs afterwards: `--selftest` (0 failures), the challenge
  path to the team editor for 6,500 frames (2.03 million prims, 0 bad, exit 0), the idle title's battle demo for 3,200 frames (54,164
  prims, 0 bad), the story path and the battle above.

## Not verified

* That the battle numbers, the experience values and the event windows are what the console shows (no side-by-side with Dolphin).
* More than the first battle: only one engagement was played. The second engagement, the defeat path of a battle and winning a mission
  were not run; mission 1's remaining script (units that appear, conditions) did not run beyond the wolf event.
* The 3D parts of the map scene and of battles (black ground and arena, dark models at the time of this note; fixed since,
  `lighting.md`).
* Whether a human's menu flow has other steps than the one scripted here (the flow was reproduced from the code and the trace, not by
  playing it).
