# Team departure in mission 1's map scene: handoff notes (2026-10-08, interrupted)

Status: the task was interrupted early (machine restart). No run was made, no code was changed, and the
build in progress was killed. This file records what was read and the next steps. Nothing here is verified by a run.

## UPDATE after the restart: root cause found (category a, input flow)

Runs with `PORT_TRACE_UI=1` (new, `port_loop.c`: one `[ui]` line whenever the map menu state or a player unit's flags change):

* Scripted flow: frame 8020 A opens the base menu on the castle (mode 2, base 1), 8060 A (phase 10, "Choose a team."), 8100 A
  (phase 11, "Where should the team go?"), 8140 A at phase 11 runs `fn_80019C14` (unit 0 `flags` 0x26, destination set, phase back to 10),
  8180 A at phase 10 clears bit 0x20 again (line 3447, "pick the team again") and goes to phase 11. So the script alternates and the
  unit holds `flags` 6 or 0x26, exactly the state the earlier report saw.
* **`fn_80019638` refuses to move a unit while the base menu is open**: its first statement returns 0 when `side == 0 && mode == 2` and
  `phase` is 0xA or 0xB (or 0x1E..0x27, 0x32..0x3B). This is in the original (checked against the asm at 0x80019638: `cmpwi 0x14 == 2`,
  `0x18 == 0xA / 0xB / 0x1E..0x27 / 0x32..0x3B` then `li r3,0`), so it is not a port or translation bug. The unit departs only after the
  player leaves the menu (B).
* Verified: the same story script plus `8220:A,8260:B,8300:B,8340:B` (order again, then B out of the menu): at frame 8261 unit 0 `flags`
  0x26 -> 7 (bit 0 "out on the map" set, `fn_80019638` ran), 0xD, 0x9, then 0 at 8288 (the destination was the cursor, which sat on the
  team's own castle, so the unit walked out and back into its garrison) and the menu mode ended at 8301.

So the "team never leaves" report was the scripted input (category a): the real flow is base menu -> choose team -> choose destination (A)
-> **B to close the menu** -> the team marches. Nothing in region A's C or the port is wrong on this path. Remaining work: move the
cursor to the enemy castle with the stick before the A of the destination, then follow the march into the engagement and scene 3.

## Progress 2: the team marches, meets a wolf, and scene 3 starts (run r5)

Input timetable (story script cut at frame 8140, then): `8160:LX=100/105` (cursor right to the enemy castle, about 13 units per frame
of full stick: from x -416 to 951 in 105 frames), `8300:A` (order, phase 11), `8340:B,8380:B` (phase 10 -> 0 -> mode 0, menu closed), then
`A` every 40 frames from 9020 (a map event: the unit passes x about 78 and a wolf's window "GRRRR..." opens in mode 3, waiting for A).
Result: unit 0 `flags` 7 (marching at 0.5 units per frame), mode 3 event at frame 9009, mode 9 (engagement) at 9157, scene 3 (battle, stack 2)
by frame 9500: the battle HUD shows the wolf (750 hp) against Celtic Guardian's team (800, 800, 480); the arena itself draws black
(the known 3D lighting problem). Screens: `<home>/AppData/Local/Temp/ps/fbki_shots/r5/frame_09300.png`, `frame_09800.png`.

## The problem

Story mode, mission 1 map scene (scene 6) on PC: a team ordered out never leaves its base, so no battle starts.
From `file-conversion.md` ("How far story mode gets"): `PORT_TRACE_MAP=300` shows the first unit's `flags` become 6
(bits 1 and 2: selected, destination set), `target` = the cursor position, `flags` bit 0 clear (garrisoned), `pos`
and `vel` never change in 6,000 frames. `fn_80018318` skips units that are not out; `fn_80019638` (sends a garrisoned
unit out) runs only for `flags & 0x20`, and nothing set bit 5.

## Established by reading `src/game/unit_800060C8.c` (no run yet)

Departure path:

* `fn_80018318()` is called every map update (line 1190), then a loop at 1198-1210 walks every base's garrison list and calls
  `fn_80019638(owner, unit, u->unk14, u->unk15)` for each garrisoned unit with `TestBit(u->flags, 5)` (flag 0x20).
  `fn_80019638` (line 4889) finds a free spot in front of the base, clears `flags` bit 5 on success (line 4971), sets
  `unk11` (tkind) and removes the unit from the garrison list.
* Bit 5 is set only at three places: `fn_80019C14` (line 4853, "sends player unit to the pointer destination"),
  `fn_80019AAC` (line 4858, the queue panel: orders every unit in `sel_queue`), both under `if (!TestBit(flags, 0))`,
  and (cleared again) at line 3447 in the base menu phase 0xA.
* `fn_80019AAC` is called from `fn_8001CFEC` line 3122, in the branch of the A button (`PAD_cfec(1, 0x100)`) with
  `g->phase == 2` (the queue panel: units were queued with the d-pad/X path at line ~3130+, `flags |= 0x200`, `sel_queue`,
  `sel_count`). The A press in `phase 0 or 1` with `sel_side == 0` moves to phase 2.
* **A different order site sets exactly the observed state.** `fn_8001CFEC` lines ~2976-2990, `g->phase == 1`:
  `flags |= 2; fn_80096B14/fn_80096B38(unit, 4); phase = 0; unk11 = 0xFF; target_z/x = pointer.dest; unk28 = 1.0f; flags |= 4`.
  It has no `flags |= 0x20`, so a unit that is garrisoned (bit 0 clear) and ordered here ends with `flags` 6 and a target and
  never leaves. For a unit that is already out on the map this is correct (it only needs a new target). `fn_80019C14`
  is the same sequence plus the garrison clause (`unk14 = unk15 = 0xFF; flags |= 0x20`).
  The unit index is `g->unk31`, taken from `g->hover_unit` (set at ~2970 together with `unk30 = hover_side`, `mode = 2`).
* So the question is why a garrisoned unit reaches `phase == 1` with `unk31` = a unit that is not out. Either the real flow
  never lets you pick a garrisoned unit by hover (the hover/selection code `fn_800174AC` or the code that builds `hover_unit`
  /`hover_side` should skip units with `flags` bit 0 clear), or the scripted pad flow (A on the cursor over a base with a unit
  hidden in it) takes this path in the original too and the original relies on the queue panel instead.

## Current best hypotheses (none tested)

1. (c, decomp C) The hover pick (`fn_800174AC`, which also drives `hover_unit`/`hover_side`/`hover_count`) wrongly includes
   garrisoned units, or `fn_8001CFEC`'s phase-1 branch lacks the garrison clause of `fn_80019C14`. Compare both with the asm:
   `python tools/equiv_check.py --function fn_8001CFEC` and `fn_800174AC` (needs the build tools copied from the main checkout, see
   below). With `-inline deferred,auto` the original may have inlined `fn_80019C14` at this site; a decompiler that wrote
   `unk11 = 0xFF` instead of the inlined `unk14/unk15/0x20` clause would show up as extra or missing instructions in objdiff.
2. (a, input) The flow that a human uses is: cursor over a base -> A (base panel, mode 2, "Choose a team." phase 0xA, pick the
   unit from the garrison list with A, then "Where should the team go?" phase 0xB, move the cursor, A). Which of those
   branches gives `unit.flags = 6` has not been traced; `PORT_TRACE_MAP` prints `flags` per unit per frame, add a trace of
   `g->phase`, `g->mode`, `unk30`, `unk31` at each A press to see which branch of `fn_8001CFEC` runs.
3. (b, PC) A signedness/uninitialised/64-bit problem in the base menu: `MENU_NODE_cfec()`, `MON_ID_cfec()`, `FRAME_SNAP_cfec`
   are region A's byte-offset accessors (see CLAUDE.md "Later decomp tasks for PC": offsets into `MapScene` break on x64 when a
   pointer field precedes the offset). A wrong `garrison[g->menu_slot]` would explain a wrong unit being picked. Check
   `MENU_NODE_cfec` in particular.

Ruled out so far: `TestBit` itself (`unit_80026718.c`: `(flags & (1 << bit)) != 0`, fine on x64); the C of `fn_80019AAC` and
`fn_80019C14` (both read correct and set 0x20 when bit 0 is clear).

## Commands (nothing was run; these are the intended ones)

Build (a configure succeeded; the build of `yugioh_fk` was started and killed at about step 140 of 573, the Aurora/abseil/Dawn
dependencies; a restart resumes where it stopped):

    cd "<project>/.claude/worktrees/agent-a40f2ac183681fddc"
    python port/tools/pcbuild.py --build-dir "<home>/AppData/Local/Temp/ps/fbki" \
      --aurora "<project>/build/port-eval/aurora" \
      --dol "<project>/orig/GYFEA4/sys/main.dol" configure
    python port/tools/pcbuild.py --build-dir ...fbki --aurora ... --dol ... build yugioh_fk

(A faster start: copy the finished object tree of the main checkout's build `<home>/AppData/Local/Temp/ps/fbk64` is not
possible because it is configured for another source dir; Aurora's dependencies are the long part.)

Run (story into the map scene, then the order; frames from `port/tools/story_input.py`):

    PORT_TURBO=1 PORT_TRACE_MAP=300 PORT_TRACE_EVT=1 yugioh_fk.exe --disc "<project>/game/Yu-Gi-Oh! - The Forbidden Kingdom.iso" \
      --frames 12000 --log-every 100 --input-script "$(python port/tools/story_input.py)" \
      --shot-dir <home>/AppData/Local/Temp/ps/fbki_shots --shot 8300,8750

The story timetable ends at frame 8300 with the map scene's first command window "Where should the team go?". Orders to try after
it: the cursor is at the player's castle; `A` opens the base panel (phase 0xA "Choose a team."), `A` picks the first team
(phase 0xB), move the cursor with `LX=100/30` (stick), `A` to confirm. For the queue-panel route: cursor over a unit/base,
`X`/`Y` (the `0x400` button at line ~3128: `PAD_cfec(1, 0x400)`; check which pad bit that is in `fn_80092C84` terms) queues a unit,
then `A`. `/HOLD` defaults to 4 frames; the menu may need holds of 2 or more frames spaced at least 20 frames apart.

Comparing C with the original asm (the decomp build needs `build/compilers`, `build/binutils`, `build/tools` and `orig/GYFEA4`
copied, not junctioned, from the main checkout; the generated asm of the original is also under the main checkout's
`build/GYFEA4/asm`):

    python tools/equiv_check.py --function fn_8001CFEC
    python tools/equiv_check.py --function fn_800174AC

## Next steps

1. Finish the PC build (above) and run the story script with `PORT_TRACE_MAP=300`; add a temporary trace (not committed, or
   guarded by an env var in `port/`) of `g->mode`, `g->phase`, `g->unk30`, `g->unk31`, `g->hover_unit`, `g->hover_side` and each
   unit's `flags` when A is pressed, to learn which branch of `fn_8001CFEC` produced `flags == 6`.
2. Decide between hypotheses 1 and 2: if the hover pick can select a garrisoned unit, check `fn_800174AC` against the asm; if the
   scripted A went through the "wrong" branch, drive the real flow instead (base panel, pick unit, destination) and see whether
   `fn_80019638` then runs (break on `flags & 0x20`).
3. For every function on the path (`fn_8001CFEC`, `fn_800174AC`, `fn_80019AAC`, `fn_80019C14`, `fn_80019638`, `fn_80018318`,
   `MENU_NODE_cfec`) run `equiv_check --function` and read the objdiff diff for branch conditions, signedness, constants and
   field offsets; prefer functions with WARNs or large diffs as suspects.
4. Fix at the root: a decomp C fix goes in `src/game/unit_800060C8.c` (keep or raise every `fuzzy_match_percent`: snapshot
   `build/GYFEA4/report.json` before and after; `ninja` must print `build/GYFEA4/main.dol: OK`; `equiv_check --no-detail` may
   only lose WARNs); a 64-bit layout problem gets a small `#ifdef TARGET_PC` edit; anything else in `port/`.
5. Then follow the team to its destination and the engagement (scene 3), take screenshots, and do the three cleanups from the
   task brief (`port/src/gxstate_host.c`: drop the `fn_8009FCE8` record padding; turn the bad-vertex-program prim guard into a
   counter that only logs; `port/src/model_host.c`: drop the `hsdInitClassInfo` redirect). They were not started.
