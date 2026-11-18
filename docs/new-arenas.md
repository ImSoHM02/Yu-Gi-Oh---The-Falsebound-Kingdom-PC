# New battle arenas

On the PC a data mod can **add battle arenas** (ids 20 to 49) next to the 20 retail ones, and **take over the retail game's
empty arena 19**: scenery (pieces of retail arenas or stages by reference, or HSD archives of its own), the lights, fog and battle camera
of a retail arena it starts from, any arena member changed, and a "behaves like" arena for the places where the game's code tests an
arena number. A mod that defines such an arena may name it in its terrain cells, its mission scripts' engagements and the challenge
mode's duels. Without such a mod nothing changes: no file, no table entry, the retail game's arena 19 still hangs a battle.

Code: `src/port_arenas.c` (the arena entries: the donor copy, the offset tables, `like`, reset), the `[new_arena.<id>]` entries in
`port_data_tables.c` (`resolve_new_arena`), the plan of a set of mods and each mod's own view of the arena table in `port_mods_data.c`
(`port_dataset_plan_arenas`, `arena_view_of`), the scenery records and the stand-in file in `port_mods.c` (`add_arena_records`; the
`requires` line: `scan_all`, `order_by_requires` and the resolve's left-out entries), the judgement in `port_arena_check.c`
(`port_arena_usable`, `PortArenaView`, `port_arena_view_borrow`, `port_arena_borrow_take`, the hints), the archive layouts in `port_mods_layouts.c`, the hooks in
`tools/gen_pc_sources.py` (battle.c, map.c, card_data.c, model.c), `port_selftest_newarena.c`. **No decomp edit**: model.c is
compiled from the generator's copy (`model_host.c` includes it).

## What an arena is made of (from the code)

An arena id selects, without any other table (handbook 4.6, "Every place that tests an arena number"):

| What | Where | For a new arena |
|---|---|---|
| its `ArenaDef`: 20 scenery placements, three environments (fog, 8 lights), the battle camera (positions, cursor masks, `cam_max`) | `arena_def_get` (card_data.c), read by `battle_build_arena`, `battle_cam_setup`, `battle_cam_place`, `battle_cam_cursor_step`, `battle_cam_push_out`, `model_load_scene` | the port's table; the generated `card_data.c` asks `port_new_arena_def` past 19 (the original returns NULL there) |
| its scenery archive `Model/BATTLEnn.MRG` cut by its offset table | `model_load_scene`, `model_scene_load_done` (`g_arena_scene_offsets[20]`) | the mod loader serves the pieces as records of a stand-in file (the disc has no `BATTLE20.MRG`); the generated `model.c` asks `port_arena_scene_offsets` for the table |
| the trait terrain (Adept traits, the base defence bonus) | `battle_enter`'s switch: 0 road, 1 forest, 2 and 3 water, ... | the `like` arena's |
| the God-summon tint of scenery slots 0x14 and 0x15 | `battle_build_arena` (14, 17, 18) | the `like` arena's |
| the God-summon camera: centre, minimum distance, cursor start column 2 | `battle_cam_setup` (14, 17, 18) | the `like` arena's |
| the sea-shore sound cues (mode 1: not in arena 2, mode 2: only in arena 2) | `battle_mon_cues` | the `like` arena's |
| on the map, as a terrain cell: the spark emitter under a unit (5 / 2, 3 / 1), the rings held at height 0 over water (2), the status windows' trait terrain (the raw id, handbook 7.1) | `map_fx_update`, `unit_rings_draw`, `pointer_ring_draw`, `map_draw_range_ring`, `map_status_update`, `map_draw_unit_info` | the `like` arena's |
| the battle music | `battle_start_music`: by story, not by arena | nothing to do |
| saves | no saved byte holds an arena or a cell id (the saved part of `GameData` ends at `+0x114C`) | no key, no clamp |

## The ids

A terrain cell, an engagement command's arena byte (opcode 33, byte 11) and a duel's `scene_arg` are bytes, so an arena a map can
name must be a byte, and three values are taken: `0x11` (`map_terrain_at` reads it as 3), `0x63` (the wall: `move_blocked`,
`map_units_move`, the push step, `map_unit_leave_base` and `map_engage_step` keep units off it) and `0xFF` (opcode 33: "the terrain's
arena"). The retail scenery model ids are `100 * arena + piece` (0-1699 for arenas 0-16; 17 and 18 reuse 14's), the stages' `5000 + 100
* stage + piece` (5000-7899), the map's pointer 8000; `model_load_scene` reloads the scenery only when a placement's id differs from
what the slots hold, so a new arena's ids must be its own. **Ids 20 to 49** keep the retail numbering (`100 * 20` = 2000 up to 4919) clear of
the stages, and none of them is a special terrain value. 19 is the retail game's empty arena (taking it over needs no hook at all).

## The mod format

    mods/MyArena/
      mod.ini
      data/arena.toml
      arena/rocks.dat                        a scenery piece (an HSD archive), any folder inside the mod

`data/arena.toml`:

    [new_arena.20]
    donor = 1                          # optional: start as a copy of retail arena 1 (placements, lights, fog, camera); else empty
    like = 1                           # optional: the retail arena (0-19) it behaves like in the code's arena tests; default the donor, else 19
    scenery.0 = "battle:1:0"           # placement 0: piece 0 of the disc's Model/BATTLE01.MRG (nothing copied)
    scenery.1 = "arena/rocks.dat"      # placement 1: an HSD archive of the mod
    scenery.2 = "local:5:3"            # a piece of a map stage's archive works too
    env.2.fog_color = [200, 40, 40, 255]   # any [arena.N] member: place.*, env.*, cam_pos_a.*, cam_pos_b.*, cam_pos_c.*,
    env.2.light.0.color = [255, 80, 80, 255]   # cursor_mask, cursor_mask_b, cursor_mask_c, cam_max
    cursor_mask = [0, 1023, 0]

    [debug_duel.0.0]
    scene_arg = 20                     # the challenge mode's first duel in it

and a terrain file whose cells hold 20 (`files/mapNNN_map_NNN.dat`, for example a new stage's: [new-maps.md](new-maps.md)), or a script
engagement with byte 11 = 20.

Rules:

* **Ids**: 19 (takes over the empty retail arena) and 20 to 49 (new). 0-18 are refused (change them with `[arena.N]`), 50 and more too.
* **Donor**: a retail arena 0-18 (19 has nothing to copy). Without one the arena starts empty: no camera position, so the mod must give
  `cursor_mask`, `cursor_mask_b` and `cursor_mask_c` (and camera positions) itself, or nothing may name the arena.
* **like**: 0-19; the arena behaves like that retail arena wherever the code tests an arena number (the table above). 19 means none of
  the special cases (trait terrain "none", no sparks on the map, the normal camera start). A `like` of 14, 17 or 18 also moves the
  camera cursor's start to column 2, so the arena's masks are checked against that column.
* **Pieces**: a file (checked like a record of a scene archive) or a reference `battle:<arena 0-18>:<piece>` / `local:<stage
  0-26>:<piece>` (an empty piece is refused). Laid out in placement order on 32-byte boundaries, at most 0x2000000 bytes (32 MB on the PC, [props.md](props.md) "The budget"; the scene
  buffer battles and maps share; a piece past it is left out with a line).
* **Placements**: a placement with a piece gets the arena's own model id (`100 * arena + piece`), a placement the donor did not use the
  usual flags (`flags_e = 0x2B`, `flags_f = 0xC0`), a placement without a piece is emptied. Member edits apply after that.
* **Several mods**: the later mod wins per entry, conflicts are listed (the new-stage convention). A mod's pieces replace records another
  mod put into the arena's archive as files.
* **Apply now** redefines the arenas; a battle already running keeps what it loaded.

## The effective table

Every check judges an arena "usable" by the table a battle will really meet (the disc's table alone would refuse arena 19 and every id
from 20):

* **While a mod is scanned**, by the mod's own view: the disc's table with the mod's own arena entries (the masks it gives an arena over
  the disc's or its donor's, arena 19 taken over, the new arenas it defines, each with its `like`). So a mod may name its own arenas in
  its terrain files, whole-file scripts, new missions' scripts and duels, in any order of its files (its arena entries are read first).
  The view also holds the arenas of the mods its `mod.ini` requires (below). A mod that names an arena neither it nor a mod it requires
  defines is refused, even when another installed mod defines it (the message names that mod and says to add `requires`): each mod is
  checked on its own and with what it declares it needs, so removing one mod can never leave another pointing at a missing or hanging
  arena unnoticed.
* **At the resolve**, a new stage's terrain is judged by the arenas the set's mods make usable.
* **After the install**, by the live table (`--dump-data`, the self test).

Masks that pass in every mod alone but hang in the combination (the per-member merge) are put right at the install: a retail arena gets
the disc's masks back, arena 19 and a new arena get the masks of the last mod that gave the arena its camera (a donor or
masks), which passed that mod's own check.

## Arenas of required mods

One mod may use another mod's arenas: an "arena pack" defines `[new_arena.20]` to `[new_arena.25]`, a "mission pack" says
`requires = ArenaPack` in its `mod.ini` and paints those ids on its terrain, names them in its scripts' engagements and its duels. The
line and its rules for names, load order and cycles are in [mods.md](mods.md), "Requires".

* **The view** a mod is judged by: the disc's table, plus the arena entries of the mods it requires, plus its own. Before any mod's files
  are checked, the scan reads every mod's own arena entries (`port_moddata_arena_prepass`: the same view the mod gets for itself, its
  refused masks already back to the arena's start; a data file without the text `arena` is searched, not parsed). A required mod gives an arena from 19 up that is usable in its own view (exists,
  masks that pass for its `like`), so its masks have passed the same checks; with several required mods that define the same arena, the
  first on the line gives it to the view (at the install the later mod in the load order wins, as always: a conflict line). An arena the
  mod has an entry of its own for (a `[new_arena]` entry, arena 19's masks) is never taken from a required mod. The view applies to the
  terrain files, whole-file scripts, new missions' scripts and duels (`port_arena_view_borrow`); the set's view at the resolve and the
  live table after the install are unchanged (they already hold every installed mod's arenas).
* **What each entry takes:** a check that passes an arena taken from a required mod records it (`port_arena_borrow_take`, a bit per
  arena), so every accepted file and data entry knows which required mods it depends on (`ModEntry.arena_borrow`,
  `PortDataEdit.arena_borrow`).
* **A required mod that is not installed:** the scan gives the mod a warning, and every entry naming an arena the mod cannot use is
  refused with its usual message plus `the mod requires "ArenaPack", which is not installed`.
* **A required mod that is disabled:** the scan accepted the entries (the mod is installed), so the resolve leaves out every file and
  data entry that took an arena from it, with a warning and one line per entry on the mod (shown in the Mods tab after the scan's
  lines). The rest of the mod loads: a refusal is per file or entry everywhere in the loader, and a mission pack's own stages, monsters
  and text are still worth loading (a new stage whose terrain was left out plays on the terrain buffer as it was, as a stage without a
  terrain file does).
* **No requires line:** the refusal names the mod that defines the arena: `... arena 20 is not defined (the mod has no [new_arena] entry
  for it), so a battle in it would crash; "ArenaPack" defines arena 20: add `requires = ArenaPack` to this mod's mod.ini to use it`.

Messages (examples): `files/map027_map_027.dat: 1 terrain cell holds an id no battle can use as its arena; the first is id 20 (0x14) at
column 20, row 20: arena 20 is not defined (the mod has no [new_arena] entry for it), so a battle in it would crash ...`;
`data/arena.toml line 3: new_arena.21: refused cursor masks (cursor_mask = [0x0, 0x8, 0x0], ...): no row of cursor_mask allows the start
position 2, so the camera's cursor search can never end: every battle in arena 21 would hang; the arena keeps the masks of its donor,
arena 1`.

## Tests

`--selftest` (`port_selftest_newarena.c`): the entries and their refusals; the hooks without a mod (`arena_def_get(20)` NULL, `like`
the id itself, empty tables); the mods' own views (a mod repairing arena 19 or defining arena 20 names it in terrain, scripts, a new
mission and a duel; masks alone repair arena 19; masks that still hang are refused with the terrain; a mod that does not define an
arena may not name it; `like = 14` checks the masks against column 2); bad references; arena 19 and arena 20 through the mod loader
(a file the disc does not have) and the game's own scene loader; `like`, the fallback, the way back; and `requires` (present, by
`mod.ini` name, missing with the hint, not installed, a cycle, the load order, the required mod disabled).

Battles in arena 19 (from the debug menu's BATTLE row), in arena 20 (the challenge mode's first duel) and in both reached from a new
stage's terrain (`make_stage_mod.py`, `--start-mission`) start, play and end. The pre-pass that reads every mod's arena entries costs
well under 0.2 s at start, even with a 9,809-monster mod installed.

Not tried: an opcode 33 engagement naming a new arena (the self test's script scan accepts it; no retail script names one), the map's
spark emitters and water rings over a new arena's cells (`port_arena_like` is checked by the self test, the emitters were not looked
at). New arenas are PC-only, so there is no console comparison.

## Props

A new arena (and any retail one) can also take **props**: disc assets or files of the mod placed by hand with a position, a turn and a
scale, grouped into combined models that fill the arena's free placements (`[props.arena.<id>]`, [props.md](props.md)). Props on arena 19
or 20-49 need a mod of the set that defines the arena. A new arena's placements without a piece are free for props; placements 0 and 1
are not when the arena is `like` 14, 17 or 18 (the God-summon tint), and placement 19 never (a battle hides it).

## The toolkit

The toolkit's Arenas tab edits `[new_arena.<id>]` entries (donor, `like`, pieces, lights and fog, the camera with the mask rule
checked as you edit), offers the mod's own arenas and those of the mods it requires in its terrain painter and duel lists, applies
the loader's judgement before it writes the mod, and writes `requires` into `mod.ini`.

## Limits and open questions

1. **30 new arenas** (20-49): the `100 * id + piece` model ids reach the stages' 5000 at id 50. More would need another model id
   scheme for the new arenas (the ids only have to be unique among scenery slots).
2. **The debug menu's PREVIEW and BATTLE rows** offer arenas 0-19 (`debug_max[0]` and `[3]` are 0x14 in `scene.c`): a new arena
   is reached from a map, a script engagement or a duel, not from the menu (arena 19 is).
3. **Each mod is judged on its own** and with the mods its `mod.ini` requires: a mod names another mod's arena only through
   `requires` (above). A required mod's own requirements do not count (no chain): a mod that uses arenas of two packs
   names both.
4. **The map's status windows** use the raw cell id as the trait terrain (handbook 7.1); a new arena's cell gets its `like` arena's
   raw id there, so it shows what the same retail cell would show (not the battle's terrain).
5. **`like` of a God-summon arena** (14, 17, 18) also takes their tint of scenery slots 0x14 and 0x15 and their camera centre and
   distance; their scenery is built around that centre, other scenery may not be.
6. Arenas 17 and 18 share arena 14's model ids for their first three pieces (handbook 4.6); a new arena's ids are its own.
