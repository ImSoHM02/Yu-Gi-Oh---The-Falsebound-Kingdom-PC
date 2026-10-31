# New battle arenas (2026-10-31, lane NEWARENA)

State: on the PC a data mod can **take over the retail game's empty arena 19**: its own scenery (the pieces of retail arenas by
reference, or HSD archives of its own), lights and fog of a retail arena it starts from, and the battle camera that arena 19 lacks. A
mod that does so may name arena 19 in its terrain cells, its mission scripts' engagements and the challenge mode's duels. Without such a
mod nothing changes.

Code: `port/src/port_arenas.c` (the arena entries: the donor copy, the offset table, reset), the `[new_arena.<id>]` entries in
`port_data_tables.c` (`resolve_new_arena`), the plan of a set of mods and each mod's own view of the arena table in `port_mods_data.c`
(`port_dataset_plan_arenas`, `arena_view_of`), the scenery records in `port_mods.c` (`add_arena_records`), the judgement in
`port_arena_check.c` (`port_arena_usable`, `PortArenaView`), `port_selftest_newarena.c`. No decomp edit.

## Arena 19

The code is sized for 20 arenas (handbook 4.6, "The empty ids"): `arena_def_get` accepts 0-19, `Model/BATTLE19.MRG` is an empty
file with an offset table of 21 zeros, and arena 19's `ArenaDef` is all zeros. A battle in it hangs at once (the camera cursor search of
`battle_cam_setup` never ends with zero masks: [mods.md](mods.md), "Arena values the mod loader refuses"). Taking it over needs no hook:
the port fills arena 19's record (the writable arena table) and its offset table, and serves the pieces as records of the empty
`BATTLE19.MRG`, exactly as a new stage's (`new-maps.md`).

    [new_arena.19]
    donor = 1                          # optional: start as a copy of retail arena 1 (placements, lights, fog, camera); else empty
    scenery.0 = "battle:1:0"           # placement 0: piece 0 of the disc's Model/BATTLE01.MRG (nothing copied)
    scenery.1 = "arena/rocks.dat"      # placement 1: an HSD archive of the mod
    env.2.fog_color = [200, 40, 40, 255]   # any [arena.N] member: place.*, env.*, cam_pos_a.*, cursor_mask, cam_max ...
    cursor_mask = [0, 1023, 0]

* **Pieces**: a file (checked like a record of a scene archive) or a reference `battle:<arena 0-18>:<piece>` / `local:<stage
  0-26>:<piece>` (an empty piece is refused). Laid out in placement order on 32-byte boundaries, at most 0x1D0000 bytes (the scene
  buffer battles and maps share).
* **Placements**: a placement with a piece gets the arena's own model id, `100 * arena + piece` (the retail arenas' numbering: arena 3's
  pieces are 300-319), so the game reloads the scenery when the arena changes; a placement the donor did not use gets the usual flags
  (`flags_e = 0x2B`, `flags_f = 0xC0`); a placement without a piece is emptied. Member edits apply after that.
* **Camera**: a donor brings its camera; without one the arena has no camera position, and the mod must give `cursor_mask` (and
  `cursor_mask_b`, `cursor_mask_c`, `cam_pos_*`) itself. `[arena.19]` member edits write the same record.
* **Several mods**: the later mod wins per entry (conflicts are listed); a mod's pieces replace records another mod put into
  `BATTLE19.MRG` as files.

## The effective table

ARENACHECK judged an arena "usable" by the disc's table, so arena 19 was always refused. Now every check judges by the table a battle
will really meet:

* **While a mod is scanned**, by the mod's own view: the disc's table with the mod's own arena entries (the masks it gives an arena over
  the disc's, or over its donor's; arena 19 taken over). So a mod that repairs arena 19 may name it in its own terrain files, whole-file
  scripts, new missions' scripts and duels, in any order of its files (the arena entries are read first). A mod that does not repair it
  may not, even when another installed mod does: each mod is checked on its own, and a mod that names an arena it does not define
  stops working the day the other mod is removed.
* **After the install**, by the live table (`--dump-data`, the self test).
* **At the resolve**, a new stage's terrain is judged by the arenas the set's mods make usable.

Masks that pass in every mod alone but hang in the combination (per-member merging) are put right at the install: retail arenas get the
disc's masks back (as before), arena 19 gets the masks of the last mod that gave it its camera (its donor or masks), which passed that
mod's own check.

## Tests

| Check | Result |
|---|---|
| `--selftest` | 1,918 PASS, 0 FAIL (1,895 before; `port_selftest_newarena.c` adds 23: the entries and their refusals, the mods' own views (a mod repairing arena 19 names it in terrain, scripts, a new mission and a duel; masks alone repair it; masks that still hang are refused with the terrain; a mod that does not repair it may not name it), bad references, arena 19 through the mod loader and the game's scene loader, the fallback, the way back) |
| debug menu BATTLE 19 after ROUTE, day and night (`--debug-menu`, a test mod: donor 1, six pieces by reference, a red night fog) | both battles start, play and end (148 and 139 phase changes); before this a battle in arena 19 hung on the first frame; the night shows arena 1's forest in the red fog |
