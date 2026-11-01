# New map stages (2026-10-30, lane NEWMAP)

State: on the PC a data mod can **add a map stage** (ids 27 and 28) or take over one of the retail game's four unused stages (23 to 26):
its own terrain, its own minimap, its own scenery models, its bases, and the lights and fog of a retail stage it starts from. A mission
is pointed at it with the mission table (`[mission.<story>.<n>] stage = 27`). Without such a mod nothing changes. A generator,
`port/tools/make_stage_mod.py`, writes a complete stage from scratch (no game file read): the prototype below.

Mission scripts, the mission table entries, the hub, the texts and saves are the NEWMISSION lane's (`port/docs/new-missions.md`); this file
is about what makes a map a map.

Code: `port/src/port_stages.c` (the stage table entries: base rows, offset tables, the donor copy, reset), the `[new_stage.<id>]` entries
in `port_data_tables.c` (`resolve_new_stage`), the plan of a set of mods in `port_mods_data.c` (`port_dataset_plan_stages`), the scenery
records in `port_mods.c` (`add_stage_records`, and `"disc:"` records for references), the minimap read in `asset_host.c` (`asset_load`),
`port_selftest_stages.c`. One decomp edit, guarded: `map_stage_nodes` has 30 rows under `TARGET_PC` (`include/game/map.h`,
`src/game/map.c`; the console build keeps 25 and still matches).

## Part A: what a stage is made of

The game has no "stage" record of its own: the stage id indexes seven places. Facts about the original game are in the handbook
(`docs/game-engine.md` 4.6, "What a map stage is made of" and "Stages 23-26"); this table adds what a new stage needs.

| Part | Where (symbol, address) | What it fixes | A new stage on the PC | On the console |
|---|---|---|---|---|
| Scenery placements, lights, fog | `stage_table` `0x80167170` (`StageDef` 27 x 0x7A0, then three `BlankStageDef` of 0x750); `stage_def_get` accepts 0-29 | 27 records; ids 27-29 land in the blank block, and a whole id-29 record would end 0xF0 bytes past the table | `[new_stage.<id>]`: `donor`, `place.*`, `env.*` (written into the table at the id's place: 27 and 28 fit, 29 does not, so it is not offered) | ids 27 and 28: a `main.dol` data patch into the blank block; 23-26: their records exist |
| Base geometry (position, radius, type, heading of 8 bases) | `map_stage_nodes` `0x80181540` (`.data`, 25 x 8 x 0x10), read by `map_build_bases` without a bound | 25 rows: stages 25 and up read past the table (`map_radar_blink`, then jump tables) | `base.<0..7>.<member>`; the PC table has 30 rows (the decomp edit), rows 25-29 start with no base | 23 and 24: rows exist (unused) and take a data patch; 25 and up need a code patch (a bigger table moved elsewhere) |
| Scenery archive | `Model/LOCALnn.MRG` (on the disc for 0-29; 27-29 are 0 bytes), cut by `g_stage_scene_offsets[30]` -> `scene_offsets_localNN[21]` (`.data`) | 20 pieces, the whole file at most 0x2000000 bytes on the PC (the scene buffer: 0x1D0000 bytes at arena + 0xB68000 on the console, a 32 MB buffer of its own on the PC, [props.md](props.md)); every piece's jobs are fixed (handbook 4.6: 0-8 ground and scenery, 9 sky, 10-17 the base models, 18 unused, 19 the pointer) | `scenery.<piece> = "<file>"` or a reference `"local:<stage>:<piece>"` / `"battle:<arena>:<piece>"`; the port serves the pieces as records of the stage's `LOCALnn.MRG` and sets its offset table | a rebuilt disc with the new file and a `main.dol` data patch of the offset table |
| Terrain | `mapNNN_map_NNN.dat` (`sprintf("map%003d_map_%003d.dat")`), read whole into arena + 0x148000 | 0xA120 bytes: 91 x 91 big-endian `f32` heights (row stride 0x16C), 90 x 90 terrain ids at +0x8164, 24 zero bytes; the map is always 90 x 90 cells of 32 units from -1440 | a whole file of the mod, `files/mapNNN_map_NNN.dat` (the mod loader takes exactly 0xA120 bytes, mods.md stage 1) | a new file on a rebuilt disc |
| World file | `MAPnnnW.DAT`, read with every mission into a buffer nothing reads | 1236 bytes | `files/MAPnnnW.DAT` (zeros are fine); without it the read fails and nothing else happens (stage 26) | a new file, or nothing |
| Minimap | record `stage` of `Texture/MINIMAP.MRG` (`asset_load(2, 0, stage)`, archive mode: offset `stage * 0x1240`) | 23 records; `asset_load` refuses ids from 0x17 | an appended record `files/Texture/MINIMAP.MRG/0NN.tpl` (90 x 90 CMPR TPL of 0x1240 bytes); the record layout accepts up to 28 and the port's `asset_load` reads ids 23-28 when a mod gives the record | the bound is code: needs a code patch |
| Base names and descriptions | messages `0x856 + 8 * stage + node` and `0x90E + 8 * stage + node` (seven call sites in `map.c`) | stages 0-22 (184 messages each); stage 23 and up read other stages' texts | `base.<n>.name`, `base.<n>.desc` (generated `map.c`: the seven sites ask `port_stage_base_msg`; stages 23-28 have messages of their own, 5383 on; without an entry the name is "Base 1" ... "Base 8" and the description a space) | code patch |
| Base pictures, base arena, defence tier | by node type: `BASE.MRG` image `type`, `map_base_arena`, `game_set_terrain_bonus` | 10 types (0-9) | a new stage chooses types | the same |
| Battle arenas | `ArenaDef` 20 x 0x990, `Model/BATTLE00..19.MRG`; the map hands the arena as debug variable 3: the grid id at the engagement point (`map_terrain_at`, 0x11 read as 3), the base's node type, or opcode 33's byte | 20 arenas (17-19 not reachable from a map) | the stage's terrain ids pick among the retail arenas 0-5, 10, 15, 16 (or 6-9 and 11-13 through base types); a terrain whose ids no battle can use (19, 20 and more, other than the wall 0x63) is refused, and a new stage left on such a grid (25 on the disc's `map025`) gets a line among the conflicts ([mods.md](mods.md), "Arena values the mod loader refuses"); new arenas are a separate job | the same |
| Spark emitters, unit rings | `map_fx_update` by the id under the unit: 5 -> a, 2/3/0x11 -> b, 1 -> c; rings held at height 0 over id 2 | | from the terrain ids | the same |
| Walls | id 0x63 under a unit's centre (`move_blocked`); a battle point between two units can land on one (below, "Walls and the battle's arena") | | from the terrain ids | the same |
| Map size, camera, border | camera eye clamped to +-1440, the pointer to 1440 - (2 + margin), units to 1408 - radius | fixed for every stage | the same | the same |
| Music | the mission script's sound opcode | not per stage | NEWMISSION | |
| Time of day | `StageDef.env[3]` (lights 0-2 and fog blended between 07:00, 17:00, 19:00) and the sky (placement 9, its frame set from the clock) | | `env.*` or the donor's | the same |
| Map cut-scenes | event scripts call `map_stage_setup(stage)` (the stage's placements) | | follows the stage | |
| Hub world map | marker positions per **mission** (`hub.c`) | not per stage | NEWMISSION | |

**Console verdict.** Taking over stage 23 or 24 is possible with data and disc files only (their `StageDef`, base row, `LOCAL` archive and
terrain exist; a `main.dol` data patch for the placements, base rows and offset table, and new disc files), but they would have no minimap
and wrong base names: those two need code patches in any case. A new id (25 and up) also needs a code patch for the base table. The PC
does all of it with a data mod.

## Part B: the unused stages 23-26

Tested on the PC with a data mod `[mission.0.0] stage = N` (Yugi's first mission on stage N), unpaced through `--autoplay`, in-app
screenshots (`build/newmap/stageplay.py` of the lane, kept in `build/cw/worker_tools/newmap/`). The mission range check already accepted
0-26; it now accepts 0-28 (below).

| Stage | What draws | Units and terrain | Battles | What is missing |
|---|---|---|---|---|
| 23 | the seven base models of node types 0-6 piled at the origin (they look like one castle), in a black void; no ground | the player's two teams start garrisoned in base 1, which does not exist (no bases): they never come out | none possible | ground, sky, bases (the row is unused), minimap, texts; the terrain is all water at -10 |
| 24 | a grass ground and a sky (the ground is a mesh over the terrain's own 91 x 91 height grid, so it matches where units walk) | no bases, so the same; with bases added by a mod (`[new_stage.24] donor = 24`, four `base.*` and stage 0's base models by reference) units walk over it and fight | with bases: a base battle in arena 9; open-field battles would all be arena 0 (the whole grid is road) | bases, base models, minimap, texts |
| 25 | before this lane the PC read the base row past the table (NaN positions: the camera went to NaN, nothing drew); with the PC's empty row: a flat brown ground and a starry sky | no bases | none | bases, minimap, texts; the terrain grid is `map025`'s nonsense (handbook 4.6) |
| 26 | only the pointer, in a black void | no terrain file: the buffer keeps the previous stage's (here zeros, all road) | none | everything but the pointer |

**Can new missions use them today?** Not as they are: none has bases. Stage 24 becomes playable with a stage entry that adds bases (and
base models by reference); its terrain is one big road, so every open-field battle is in arena 0. 23, 25 and 26 have no usable ground. A new
stage (27, 28) is the better base for new missions. On the console a stage 25 or 26 mission would read garbage bases (the bytes after the
table), as the PC did before this lane.

Screenshots: `<scratch>/work/newmap/shots/b_stage23.png`, `b_stage24.png`, `b_stage24_with_bases_walk.png`, `b_stage25.png`, `b_stage26.png`
(scratch; nothing committed).

## Part C: the prototype

`python port/tools/make_stage_mod.py --out <mods dir> --mission y01` writes the mod `NewStage27`:

* a terrain of its own (hills, a mountain massif with snow, foothills (4), a river (2) with a road bridge, forests (1), fields (16), roads (0),
  and a walled compound (0x63, one cell thick) round the enemy headquarters with one gate), in the file's own layout and byte order;
* a minimap made from it (CMPR, one pixel per cell);
* scenery: one HSD archive with the terrain mesh (one quad per cell, coloured by terrain id, split along the same diagonal
  `map_terrain_at` interpolates over, so the ground is where the units walk), the walls as blocks and the forests as trees; a sky dome; two
  forts (large for the headquarters, small for the others);
* the stage entry: donor stage 0 (its lights and fog), the pieces, four bases, the pointer as a reference to stage 0's (`local:0:19`, read from
  the user's disc), and `[mission.0.0] stage = 27`.

The HSD writer is a small one in the tool (scene_data -> model set -> joint -> DObj -> MObj with a material -> PObjs with indexed `f32`
positions and normals and `RGBA8` vertex colours, display lists of quads or triangles, a relocation table in ascending order, the public
symbol `scene_data`): the mod loader's record checks and the game's own loader accept it. Lit materials only: the unlit vertex-colour path
of the HSD material drew black here, so the sky is lit with a white ambient and inward normals (it follows the stage's time of day).

**Verified on the PC (2026-10-30, build `<scratch>/review2`, every run windowed at 2900,500, muted, unpaced, scratch card and settings):**

| Check | Result | Screenshot (`<scratch>/work/newmap/shots/`) |
|---|---|---|
| y01 on stage 27 (a new game, and `--start-mission y01`, both through `--autoplay`) | the map loads: `[mods] new stage 27 ("NewStage27"): starts as a copy of a retail stage, 7 scenery piece(s), Model/LOCAL27.MRG 0xAD2A0 bytes`; 0 refused; 4 bases at the stage's positions; the minimap; the sky | `c_hq_fort_minimap.png`, `c_wall_gate_sky.png`, `c_mountains.png` |
| a team walks over the terrain | its height follows the terrain file (`MapUnit.y` from `map_terrain_at`) and the mesh it stands on | `c_river_sparks.png` |
| water and forest | the water emitter (splashes) on the river, the forest emitter (leaves) in the forests | `c_river_sparks.png`, `c_forest_sparks.png` |
| walls stop them | a team ordered across the compound's west wall stops against it (x = 288.0, the wall cell's edge) and stays; ordered to the gate and on, it goes through | `c_wall_stops_unit.png`, `c_through_the_gate.png` |
| a base engagement | the team attacks the enemy headquarters (node type 5): the battle is in arena 9, twice (the two defending teams) | `c_battle_base_arena9.png` |
| an engagement in the open picks the arena from the grid | Yugi's fourth mission on stage 27 (`--start-mission y04`, its enemy walks out): the two teams meet over forest cells, the battle is in arena 1 (the forest arena) | `c_battle_grid_forest_arena1.png` |
| `--selftest` | 1,727 PASS, 0 FAIL (1,698 before the lane; `port_selftest_stages.c` adds 29) | |
| no mod | the self test's "no mods" checks (rows of 23-29 without bases, empty offset tables of 27-29, 23's as the disc's, the blank record), and the retail stage 0 map unchanged | `a_stage0_reference.png` |

Not compared with a run of the build before the lane pixel by pixel; the decomp edit changes only the array's size on the PC.

**Base names (2026-10-30, NMPOLISH):** with `make_stage_mod.py --mission y01` (it now writes `base.<n>.name` and `.desc`), the unit list's
bases tab on stage 27 shows the four names and the full status window the description; without them a new stage's bases are "Base 1" to
"Base 8" (self test). Scratch screenshots `<scratch>/work/nmpolish/runs/basenames_*.png`.

## The mod format (a modder's view)

    mods/MyStage/
      mod.ini
      data/stage.toml                      the stage entry (and the mission that uses it)
      files/map027_map_027.dat             the terrain, exactly 0xA120 bytes
      files/MAP027W.DAT                    1236 bytes (zeros; nothing reads it)
      files/Texture/MINIMAP.MRG/027.tpl    the minimap, a 90 x 90 CMPR TPL of at most 0x1240 bytes
      stage/ground.dat ...                 the scenery pieces (HSD archives), any folder inside the mod

`data/stage.toml`:

    [new_stage.27]
    donor = 0                         # optional: start as a copy of retail stage 0 (lights, fog, placement flags, bases); else empty
    scenery.0 = "stage/ground.dat"    # placement 0: the ground (a file of the mod)
    scenery.9 = "stage/sky.dat"       # placement 9: the sky
    scenery.10 = "stage/fort.dat"     # placements 10-17: the model of base 0-7 (the map moves it to the base)
    scenery.19 = "local:0:19"         # placement 19: the map's pointer, by reference to the disc (nothing copied)
    base.0.x = 450.0                  # base 0: the table holds half the world position (the map doubles x and z)
    base.0.z = -450.0
    base.0.y = 4.5                    # world height of the base model
    base.0.radius = 13                # x 10 world units
    base.0.type = 5                   # node type 0-9 (arena, picture, defence tier); 255 = no base
    base.0.heading = 0                # degrees
    base.0.name = "Iron Keep"        # the base's name on the map (the status window, the base list, the popups)
    base.0.desc = "The enemy's last stronghold."   # its description (the status and base windows)
    place.9.flags_f = 0               # any StageDef member, as [stage.N]: place.<0-19>.*, env.<0-2>.*
    env.1.fog_end = 9000.0

    [mission.0.0]
    stage = 27                        # Yugi's first mission is played on it

Rules:

* **Ids**: `[new_stage.27]` and `[new_stage.28]` are free; 23-26 take over the unused retail stages (their own content is replaced as a
  whole). 29 is refused (its record would end past the stage table). A mission may name stages 0-28.
* **Pieces**: a file (an HSD archive, checked when the mod is scanned like a scene archive's record) or a reference to a piece of a disc
  archive, `local:<stage 0-26>:<piece>` or `battle:<arena 0-18>:<piece>` (an empty piece is refused). The pieces are laid out in placement
  order on 32-byte boundaries; the whole must fit the scene buffer, 32 MB on the PC (a piece past that is left out, with a log line).
* **Placements**: a placement with a piece gets the stage's own model id (5000 + 100 * stage + piece), so the game reloads the scenery when
  the stage changes; a placement the donor did not use gets the usual flags (shown at every time of day, fog: `flags_e = 0x2B`,
  `flags_f = 0xC0`); a placement without a piece is emptied. `place.*` entries apply after that.
* **Base names**: `base.<n>.name` and `base.<n>.desc` are texts (strings or glyph codes, as `[text]`); a base without them is named
  "Base <n + 1>" with an empty description (never another stage's text). Stages 23-26 without an entry get the same defaults.
* **Bases**: `base.<n>.*` apply after the donor copy. A base row with type 255 ends the list (`node_count` is the first unused node).
  The mission's script decides owners, garrisons and facilities of nodes 0-7 (y01 has four).
* **Several mods**: the usual rule (the later mod wins per entry; conflicts are listed). A stage entry's pieces replace any records a mod
  put into that `LOCALnn.MRG` as files.
* **Apply now** redefines the stages; the scenery already loaded stays until the map is entered again (not tested).

`[mods] mission y05 is played on stage 27, which no installed mod defines ...` in the log says that a mission names a new stage without
its mod.

## Props

A new stage (and any retail one) can also take **props** (`[props.stage.<id>]`, [props.md](props.md)): disc assets or files of the mod
placed by hand in the map's world units, grouped into combined models that fill the stage's free placements (0 to 8 and 18 without a
piece; 9 is the sky, 10 to 17 the base models, 19 the pointer). The map reads only the day bits of a placement, so the groups' times of day
(`group.<g>.show`) are applied by the port as the clock runs (07:00 day, 17:00 evening, 19:00 night). Props are scenery only: units are
stopped by wall cells of the terrain, not by props.

## What the toolkit would need

Done since (2026-10-30): the toolkit's **Stages** tab and `fk_stage` (`port/toolkit/STAGES.md`) paint terrain and heights, place bases
with names, generate the scenery and minimap, check the stage and write it into a mod folder in the layout above (the entry file is
`data/stage<id>.toml`). Still open from this list: lights and fog edited per stage (the tab copies a donor's), textures on the generated
mesh. The list as this lane wrote it:

* a **terrain painter and height editor** over the 90 x 90 grid: paint ids (with names: road, forest, water, wasteland, mountain, field,
  wall, the base-arena ids, and the mod's own arenas 19-49: [new-arenas.md](new-arenas.md) "What the toolkit would need"), raise and
  smooth heights on the 91 x 91 vertices, preview the diagonal split the game walks on;
* a **base placer**: up to 8 bases (position, radius, type, heading) with the arena and defence tier the type gives, and the half-scale
  storage hidden;
* a **stage entry** editor: donor, lights and fog per time of day, placements and their flags, pieces (own file or a reference to a
  retail piece, with the piece's job shown);
* **scenery generation** from the terrain (what `make_stage_mod.py` does), plus importing own models into pieces (the model importer);
  textures on the mesh instead of vertex colours (an HSD texture object; not done here);
* the **minimap** made from the painted grid;
* writing all of it in the mod folder layout above (TKSYNC).

## Vanilla grounds and stages started from a retail one (2026-11-01, lane VGROUND)

[vanilla-ground.md](vanilla-ground.md): how the retail grounds are built (the tile rule, the overview, forests, water), texture references
(a mod's archive takes a texture slot's pixels from a disc image, so a generated ground wears a retail stage's atlas with no disc pixels in
the mod), and `vanilla = <stage>` (a new stage starts as a retail stage by reference: its terrain, world file, minimap, scenery, bases and
base texts, with a compact terrain patch `terrain.cells` / `terrain.heights` on top).

## Walls and the battle's arena (2026-10-31, lane WALLFIGHT)

A team that touches an enemy team fights it at a point the map picks (`map_unit_check_contact`): the midpoint when both teams are moving, else the position of the one standing still; the cell id there is the battle's arena. The movement code keeps every team's centre off the wall (0x63), but the touch test uses the teams' radii (10 x the leader's size nibble: 20 to 110 units), so two teams pressed against the two faces of a wall can touch through it, and the midpoint can be a wall cell. In the original that hands arena 0x63 to the battle and `battle_build_arena` crashes (handbook 7.1: the retail corridor maps 016 and 017 have such places at their corners; a mod stage with a wall two cells thick made it happen, frame 5990 of NEWMAPTEST's run). On the PC:

* **The point rule** (`port_engage_arena`, `port/src/port_engage.c`, hooked into the generated `map.c`): a midpoint whose cell cannot hold a battle (the wall, or an id with no arena) takes the nearest cell that can along the line between the two teams, in one-unit steps from the midpoint outwards; at equal distance the player team's side. A midpoint on a usable cell is left alone, so every battle the original can fight keeps its arena. The camera still looks at the midpoint. Why this rule: it is the original's own choice (the point between the teams) moved off the wall by the least amount, and the arena it gives is ground one of the two teams really stands on, so the battle's trait terrain (Adept traits, the defence bonus) is that of a side of the wall. The log says when it acts: `[arena] engagement between (633, -531) and (640, -640): the point between them is on cell id 99 (the wall); the battle takes arena 16 from the nearest cell on the line between the units, at (636, -575)`.
* **The guard** (`port_battle_arena_guard`, the generated `battle.c`'s `battle_enter`): an arena with no `ArenaDef` (`arena_def_get` NULL: the wall, an id past the table, an undefined new arena) is fought in arena 0, with a line `[arena] battle_enter was handed arena 99, which has no ArenaDef (...); the battle is fought in arena 0 instead`. The point rule makes this a last resort (a script that moves a unit onto a wall, say). The retail arena 19 has an `ArenaDef` and still hangs the camera search, as on the console ([known-issues.md](known-issues.md), K5: left as the game's own).

A wall of any thickness is therefore safe; a modder who wants a battle across a wall to be fought on a given side paints that side's id next to the wall. Tests: `port_selftest_engage.c` (19 checks: synthetic grids with walls one and two cells thick, the tie, ids with no arena, a corner of the disc's map 016, the guard); live on the NEWMAPTEST stage with walls two cells thick (the battle in arena 16, played to its end, the map back) and one cell thick (arena 16 as before, the rule silent).

## Limits and open questions

1. **Base names and descriptions**: done 2026-10-30 (NMPOLISH): `base.<n>.name`/`.desc`, through the generated `map.c`, no decomp edit.
2. **More than two new stages** needs the stage table widened (`stage_def_get`'s bound and stride, `g_stage_scene_offsets[30]`, the
   minimap bound): the same kind of groundwork as the new monsters' `MON_*` macros. Taking over 23-26 gives six stage ids today.
3. **Textures**: the generated scenery of `make_stage_mod.py` is vertex-coloured. Since 2026-11-01 (VGROUND) a ground can wear a retail
   stage's own tile atlas by texture reference and follow the retail recipe: [vanilla-ground.md](vanilla-ground.md).
4. **Unlit materials** (RENDER_DIFFUSE clear) with vertex colours drew black in this build; not investigated (Aurora's lighting channel
   or the HSD path); the generator uses lit materials everywhere.
5. **The disc check** of `port_dol_data.c` still requires mission stages 0-26 in the disc's own table (a toolkit-edited disc cannot name
   27 there); mods are the way.
6. Other missions on stage 27: y02-y05, s01 and j01 start there, and y04 was played to an open-field battle; their scripts' units can sit in
   nodes the stage does not have (y02's enemies in nodes 4 and 5), and their start positions were made for their own maps.

## Suggested next lanes

* textured terrain scenery: done the retail way (VGROUND, [vanilla-ground.md](vanilla-ground.md)); imported models as pieces;
* the toolkit's terrain painter and stage entry (above);
* a stage table wide enough for a whole new story (`STAGE_*` macros like `MON_*`).
