# Props: hand-placed disc assets on arenas and map stages

On the PC a data mod can place **props** on any battle arena (retail 0-18, a taken-over 19, new 20-49) and any map stage (retail
0-22, 23-26, new 23-28): disc assets (arena and stage pieces, cut-scene models, monsters) or HSD archives of the mod, each with a
position, a turn and a scale per axis, as many as the limits below allow. The game builds each **group** of props into one combined
model that fills one of the place's 20 scenery placements, so it loads, draws, fogs and animates like any scenery piece. Without a
mod that has props nothing changes (the scene archive is still read whole and cut by the disc's offset tables).

Code: `src/port_props_build.c` (the combined archive),
`src/port_props.c` (entries, plan, layout, install, the map's time of day, the scene buffer, the dump), `add_props_records` in
`src/port_mods.c` (the place's archive served from records), the generator rules for `model.c` in `tools/gen_pc_sources.py`,
`port_model_scene_is_props` in `src/model_host.c`, `src/port_selftest_props.c`. **No decomp edit.**

## The combined model

A group's combined model is **one big-endian HSD archive built on the PC** from the archives of its assets, then handed to the game as
the piece of a placement. The game reads it with its own scene loader (`model_load_scene`, `model_scene_load_done`,
`model_parse_archive`), the port converts it like any archive (`port_HSD_ArchiveParse`, the type descriptors), and HSD builds the joint
trees from it. So nothing of the loading, conversion, extents, lifetime or drawing code is new. The archive holds:

| Part | Content |
|---|---|
| every asset's data block, **once** | copied 32-byte aligned; its pointer words and relocations moved by the block's base. Twenty copies of a castle cost one castle (selftest: 20 castles and 10 torches of arena 6 make a 720 KB archive; one castle piece alone is about 600 KB) |
| one **model set per prop** (and per model set of its asset) | `ModelSetDesc { joint, anim, matanim, shapeanim }` |
| a **wrapper joint** per model set | `HSD_Joint` (0x40 bytes): no mesh, the three ROOT draw bits, the prop's rotation (radians), scale and position, `child` = the asset's root joint |
| wrapper animation joints | `HSD_AnimJoint` / `HSD_MatAnimJoint` / `HSD_ShapeAnimJoint` whose child is the asset's first animation set, as one-entry lists |
| `SceneData` | the model set list, the first asset's camera and light sets (nothing reads them), no fog |
| public symbols | `scene_data`, and `props_group` (the marker `port_model_scene_is_props` looks for) |

Settled questions:

1. **The descriptors' `next` links when one asset sits under several parents: untouched.** Each prop is its own model set, whose root is
   the wrapper (`next` = NULL, as `HSD_JObjAddChild` requires of a model set's root); the wrapper's `child` points at the asset's shared
   root description, and HSD loads that root with whatever `next` chain the file gives it (none in the retail scenery). No shared
   description is ever relinked, so any number of wrappers can name the same tree.
2. **Why one model set per prop, not one tree:** HSD resolves envelopes (skinned meshes), constraints (`HSD_RObj`) and instance joints
   through its ID table keyed by the *description's* address, and the table keeps the joint loaded last for an address
   (`HSD_IDInsertToTable` replaces). `model_build_joints` calls `HSD_JObjLoadJoint` (load, then `HSD_JObjResolveRefsAll`) once per model
   set, so with one model set per prop each copy resolves to its own joints. In one big tree every copy would bind the last copy's
   joints (two monsters would skin to the second one's skeleton). Selftest: two copies of Dark Magician (`monster:24`), every envelope
   of each copy binds a joint of that copy.
3. **Animations and material animations keep playing.** Each prop's model set carries its asset's first animation set (the set a scenery
   slot plays: `model_parse_archive` picks the first set with frames) as the group's set 0, so texture scrolls, texture swaps, shape
   animations and joint animations run as in the asset's own slot; each animation object loops at its own end frame, the slot's counter
   runs to the longest. One thing in the game's code had to follow: `model_attach_anim` steps from one model set's tree to the next with
   `cur = cur->child`, which only works for the first model set (every retail archive has one). A generator rule makes it step with
   `next` for a props archive only (`port_model_scene_is_props`); retail archives take the original path.
4. **A single mesh (DObj) of a piece** (`part = n`): the archive gets copies of the joints on the path from the root to the joint that
   holds the mesh (transforms and inverse bind matrix kept, siblings, other meshes and constraints left out) and a one-element copy of the
   mesh's `HSD_DObjDesc` (`next` = NULL) that shares the material and the geometry. The animation joints along the same path are copied
   too, the last one keeping only that mesh's entry of the per-mesh material and shape animation lists. Meshes are numbered in draw-tree
   order: model set 0 first, a joint's own DObjs, then its children depth first (the order `model_for_each_pobj` counts). Refused: a mesh
   skinned to other joints (envelopes; it cannot stand without them), a mesh under an IK joint (its matrix comes from the solver), a mesh
   on an instance, particle or spline joint.
5. **The PObj masks, bounds and passes.** A group's placement has no PObj mask (`joint_mask` 0 for all times of day); the mask of a
   placement a group replaces goes with it. Scenery slots (20-39) are never culled by bounds (`model_is_in_view` returns 1 for category 1),
   so the combined model's wide extent costs nothing. Inside one combined model every prop's opaque parts draw before any translucent
   part (`model_draw`: masks 5 then 2), which suits glows; the order between groups stays the placements' (the last placement first).
6. **Model ids.** Each placed group gets a model id of its own from 10001 up (`PORT_PROPS_MODEL_ID_FIRST`, a counter that advances at
   every install), above every scenery id (0-7899, the pointer 8000) and `MODEL_ID_NONE` (9999), so `model_load_scene` reloads the slot
   whenever a list changes (Apply now) and keeps it between battles otherwise. **10000 is taken:** the scenery loop of the 3D pass draws a
   slot holding model id `0x2710` as twelve quads of the main texture instead of a model (arena 10's screens, placement 2; handbook 4.6,
   "Model id 10000 is not a model").
7. **`monster:<id>` works**: a monster record of `Model/MONSTER.MRG` is an archive like the others; its envelopes, IK chains and
   constraints resolve within its copy (2. above), and it plays its first animation set (its idle) in a loop, as the scenery slot plays
   any piece's. It is not frozen in one pose: a pose needs a frame of an animation set, and the slot plays the set. A monster costs its
   whole archive (about 100 to 500 KB) once per group and an animated skeleton per copy every tick, so a place takes at most 16
   (`PORT_PROPS_MONSTERS_PER_PLACE`).

More scenery slots (a decomp change under `TARGET_PC`) are not needed.

Not shared between groups: each group's archive holds its own copy of an asset's data (a group is one placement's piece). Put copies of
one asset into one group to share them.

## The format

    mods/MyProps/
      mod.ini
      data/props.toml
      props/rock.dat                     a prop of the mod's own (an HSD archive with scene_data), any folder inside the mod

`data/props.toml`:

    [props.arena.6]                      # also props.arena.0-49 and props.stage.0-28
    group.0.show = [true, true, true]    # day, evening, night (default all)
    group.0.fog = true                   # the placement's fog flag (default true)
    group.0.shadow = false               # the shadow pass (default false)
    group.1.place = 9                    # the placement it fills (default: the first free one)
    group.1.replace = true               # it may take a placement that holds a piece (default false)
    prop.0.asset = "battle:6:2"          # battle:<arena 0-18>:<piece>, local:<stage 0-26>:<piece>, scene:<0-23>, monster:<id 0-186>,
                                         # or a file of the mod
    prop.0.pos = [120.0, 0.0, -340.0]    # world units (default 0)
    prop.0.rot = [0, 45, 0]              # degrees, X Y Z as the placements (default 0)
    prop.0.scale = [1, 1, 1]             # per axis, or one number; a minus sign mirrors (default 1)
    prop.1.asset = "battle:6:2"
    prop.1.part = 12                     # one mesh (DObj) of the asset
    prop.1.group = 1                     # default 0

Changes from the plan's sketch, and why:

* `group.<g>.replace` added: the owner's ruling lets a group take an occupied placement only when the mod says so.
* `prop.<n>.scale` may be one number (the common case).
* On a **map stage** positions are world units like on an arena: the map draws every scenery slot at scale 2, so the builder halves a
  stage prop's position, and a prop at scale 1 is drawn at the map's size, as the stage's own pieces are.
* `monster:<id>` is the monster id (its record of `Model/MONSTER.MRG`, the toolkit's monster numbering), 0 to 186.
* `scene:<n>` is model n of `Model/SCENE.MRG` (event.c's table, the cut-scene model ids 0-23).

Rules: prop numbers are 0 to 4095 and need not be consecutive; group numbers 0 to 19; a prop without an asset is left out; a group whose
props are all left out takes no placement.

## Free placements

A group fills a **free placement**: one whose piece is empty in the place's archive, and that the place's code leaves to scenery:

* battles: 0 to 18 (the battle always hides placement 19, `battle_build_arena`); not 0 and 1 in arenas 14, 17 and 18 and in a new arena
  that is `like` one of them (they take the God-summon tint); not arena 10's placement 2 (its screens: model id 10000, drawn as quads);
* maps: 0 to 8 and 18 (9 is the sky, 10 to 17 the base models, 19 the pointer).

With `replace = true` and a `place`, a group may take an occupied placement of those ranges; the piece there is left out.

The free placements of the retail places (from the disc's offset tables, as the selftest lists them):

| Arena | Free | Arena | Free |
|---|---|---|---|
| 0 | 8-18 | 10 | 5-18 (2 holds its screens: model id 10000) |
| 1 | 5-18 | 11 | 8-18 |
| 2 | 8-18 | 12 | 8-18 |
| 3 | 5-18 | 13 | 8-18 |
| 4 | 8-18 | 14 | 3-18 |
| 5 | 5-18 | 15 | 7-18 |
| 6 | 5-18 | 16 | 8-18 |
| 7 | 9-18 | 17 | 3-18 |
| 8 | 6-18 | 18 | 4-18 |
| 9 | 4-18 | | |

| Stage | Free | Stage | Free |
|---|---|---|---|
| 0 | 2, 4, 7, 8, 18 | 12 | 0-4, 7, 8, 18 |
| 1 | 0-4, 7, 8, 18 | 13 | 7, 18 |
| 2 | 0-4, 7, 8, 18 | 14 | 0, 1, 3, 18 |
| 3 | 2, 4, 8, 18 | 15 | 2, 4, 6-8, 18 |
| 4 | 2, 4, 7, 8, 18 | 16 | 0-4, 7, 8, 18 |
| 5 | 0-4, 7, 8, 18 | 17 | 0-4, 7, 8, 18 |
| 6 | 0-4, 6-8, 18 | 18 | 0-4, 7, 8, 18 |
| 7 | 0, 1, 3, 18 | 19 | 0-4, 6-8, 18 |
| 8 | 0, 1, 3, 7, 8, 18 | 20 | 0-4, 7, 8, 18 |
| 9 | 0-4, 7, 8, 18 | 21 | 0-4, 6-8, 18 |
| 10 | 2, 4, 6-8, 18 | 22 | 0-4, 7, 8, 18 |
| 11 | 0, 1, 3, 7, 18 | | |

A new arena or stage: every placement without a piece (of the ranges above).

## The budget

**The scene buffer.** On the console all pieces of a place share 0x1D0000 bytes at `arena + 0xB68000`, the last region of the reserved
game arena below the HSD heap; the card menu reads `Texture/PICTURE.MRG` into the same bytes, and the cut-scene player allocates its
`SCENE.MRG` models from the top of the arena down to `arena + 0xB68000` (`event.c`). On the PC the scene archive is read into **a host
buffer of its own, 0x2000000 bytes (32 MB, about 17 times the console's)** (`port_scene_buffer`, a generator rule on `model_load_scene`'s
two reads); the card menu and the cut-scenes keep their arena bytes, which no longer overlap the scenery. Nothing else addresses the
scenery by its place in the arena (the event player's own bound still tests `arena + 0xB68000`). Why 32 MB: the place's archive is read
whole at every reload and converted (the converter's bookkeeping is about four times the data while it runs, the converted structs about a
fifth of it afterwards, `model-archives.md`), and the textures go to the GPU; 32 MB is 17 of the largest retail places, a load of well
under a second, and more than the limits below let props fill. The new arenas' and stages' own pieces share it
(`PORT_STAGE_SCENE_ROOM`). A group that would pass it is left out with a line in the Mods tab.

**The game's heap.** Every prop is a joint tree of its own at run time, built from HSD objects of the game's heap (joints, meshes,
materials, textures, animation objects). The heap is what MEM1 leaves after the game's 0xD38000-byte reservation: about 8 MB of the
console's 24 MB, about 5.4 MB free in a battle. A base building costs about 14 KB of heap per copy (measured with the props trace below:
226 more building copies took 3.2 MB), so 400 of them would have run the heap out. **MEM1 is 64 MB on the PC** (`pc_main.c`), which
gives HSD about 48 MB; with 336 props (4,096 meshes) in arena 20 the heap still had 43 MB free.

**The frame time.** Each mesh of a prop is drawn every frame (HSD's material set-up and display list per mesh). The challenge duel in
arena 20 (4,736 frames, unpaced, this machine): no props 3.4 ms a frame, 49 props (about 600 meshes) 5.6 ms, 336 props (4,096 meshes)
19.4 ms: about 4 microseconds a mesh.

**The per-frame buffers** (the geometry drawn every frame). Meshes are not the whole cost: Aurora copies every drawn display
list into its per-frame vertex buffer each frame (and makes triangle indices for strips and fans), so a prop costs its display-list bytes
every frame it is drawn, and scenery is never culled. Arena 1's tree ring (`battle:1:3`, 2 meshes, 174,816 display-list bytes,
21,600 vertices) adds 170 KB of vertices and 84 KB of indices per copy to every frame (arena 1's own scenery is 0.93 MB and 0.54 MB).
Aurora's own buffers are 5 MiB of vertices and 2 MiB of indices per frame, and a frame past one ends the process (`abort()` in Aurora's
`push`): 20 tree rings on arena 1 (2.2 MB of indices) would do it. With Aurora patch 0004 the buffers grow between frames (up to 64 MiB of vertices and 32 MiB of indices; a draw that does not fit is
left out for that one frame), and the install asks Aurora for room for the heaviest place's props before they are drawn
(`aurora_reserve_frame_buffers`: 5 MiB plus the place's display-list bytes of vertices, 2 MiB plus the same of indices), so props within
the budget never lose a draw. The frame time grows about 0.8 ms per MB of display lists (arena 1 PREVIEW, unpaced, work time per frame:
2.6 ms with no props, 4.6 with 15 tree rings, 11.5 with 60, 20 with 120; the patch's own room checks add 0.0 to 0.25 ms of that).

**The limits**, per place, all mods together: **512 props** (`PORT_PROPS_PER_PLACE`), **16 monster props** (each animates a skeleton
every tick), **2,048 meshes** (`PORT_PROPS_MESHES_PER_PLACE`: about 8 ms a frame at most, so a paced 60 frames a second keeps its
headroom), **8 MB of display lists** (`PORT_PROPS_DL_BYTES_PER_PLACE`: about 7 ms a frame at most for the same reason, and well inside
Aurora's buffer limits; a part counts its own mesh's display lists; 47 tree rings, 56 of arena 6's castle at 147,744 bytes; the base buildings, 3,584 to
7,616 bytes, reach the 512 props first) and **8,192 joints**
(`PORT_PROPS_JOINTS_PER_PLACE`: the heap); one group per free placement (at most 18 on an arena, 10 on a map); per prop 0.001 to 1000
of scale and at most 100,000 units from the centre. A part counts as one mesh and eight joints. A group's shadow flag does not draw its
geometry again (the per-frame bytes are the same with it).

## The checks (Mods tab lines)

| Check | When | Line |
|---|---|---|
| a reference the disc lacks (an empty piece such as `local:0:18`, an arena above 18, `scene:24`, a monster record without a model) | scan | refused, the entry |
| a file that is missing, outside the mod, not an HSD archive with `scene_data`, with external symbols, or larger than the buffer | scan | refused, the entry |
| a bad id, member or value (`props.arena.50`, `prop.0.colour`, `scale = 0`, `show = [true, 1, true]`) | scan | refused, the entry |
| a part the asset lacks, or one that cannot stand alone (skinned, under an IK joint, on an instance joint) | resolve | "... the prop is left out" |
| a prop without a usable asset | resolve | a warning, left out |
| more than 512 props, 16 monsters, 2,048 meshes or 8,192 joints on the place | resolve | each extra prop left out |
| more than 8 MB of display lists on the place | resolve | "... would pass 8 MB of display lists (the geometry drawn every frame); the prop is left out" |
| a `place` that holds a piece without `replace`, the battle's placement 19, a map's fixed placement, a God-summon tint placement, arena 10's placement 2 | resolve | the group left out |
| no free placement left | resolve | the group left out |
| the place's scenery past the scene buffer | resolve | the group left out |
| props on an arena 19-49 or a stage 27-28 that no installed mod defines | resolve | a conflict line, the place's props left out |
| two mods' groups asking for one placement | resolve | a conflict line; the second takes the first free placement |

**Several mods on one place:** their props add up. Each mod's entries are its own (the set keys them by the mod), so two mods' `prop.0`
are two props. Groups are placed in load order. Two groups asking for the same placement: the first keeps it, the second takes the first
free placement, with one conflict line naming both. A mod's own record files for a retail scene archive stay the pieces of their
placements when props lay the archive out again.

## The log, the dump and the trace

* At the resolve, per group: `[props] props.arena.20 group 0 ("PropsArena20"): 24 props from 4 assets (each read once), a combined model
  of 182327 bytes`, and per asset its model sets, joints, meshes (with their display-list bytes) and animation set.
* At the install: `... fills placement 5 as model 10001 (182327 bytes)`.
* When the game reads the place's archive: `[props] built model 10001 for props.arena.20 placement 5: 24 props from 4 shared assets (each
  loaded once), 182327 bytes` (the group's archive is built again from the plan when it is read; the last four are kept).
* `--dump-data <dir>` adds the installed groups to `new_content.toml`: per group a comment with its props, shared assets (and how many
  props use each), bytes, placement and model id, then its `[props.*]` entries.
* `PORT_PROPS_TRACE=1` prints, once per loaded group, its slot, visibility, joint and mesh counts, animation set, the HSD heap's free bytes
  and where each copy's root stands (a development aid).

## How it is put together (for maintainers)

* `port_props_resolve` (called by `port_data_resolve` for `[props.*]`) makes one `PORT_EDIT_PROPS` edit per entry;
  `port_dataset_add_mod_ex` adds `#<load order position>` to the key so that the mods' props never replace each other.
* The scan checks each asset entry (`port_props_check_asset`: the reference against the disc's offset tables, the file inside the mod,
  both parsed by `port_props_asset_info`).
* The resolve (`add_props_records`, `port_mods.c`) plans the set (`port_props_plan`: the groups, the assets read once each, every group
  built once to check its parts and measure it), then lays each place out (`port_props_layout`) from its base pieces (the disc's, a new
  arena's or stage's plan, records of mods) and serves the place's archive whole from records: the pieces as `disc:` references or files
  at their new offsets, each group as a `props:<model id>` record that `port_props_record_read` builds when the game reads it.
* The install (`port_props_install`, after the table edits and the new places' definitions) writes the offset tables and the groups'
  placements (`port_props_reset` puts the retail tables back first). The retail places' disc tables are kept
  (`port_props_disc_offsets`), and `port_stages_parse_ref` reads references through them.
* `port_props_tick` (after `scene_update`, on the map only) hides and shows the stage's groups by the clock.
* Two generator rules on `model.c` (`tools/gen_pc_sources.py`): the scene buffer, and `model_attach_anim` stepping between a props
  archive's model sets with `next`.

## Tests

`port_selftest_props.c`: every member and its refusals; the free placements of every retail place; the scan's refusals (an empty
piece, a missing file); a mod without props leaves the place's table and archive alone; the resolve's lines (a part the asset lacks,
an occupied placement without `replace`, placement 19); groups in free placements with their flags per time of day; props sharing
assets; the combined model through the game's scene loader (one model set per prop, many copies from one description); an asset's
bytes once; single meshes of one DObj each; two Dark Magicians each skinned to its own joints; two mods on one placement (a conflict
line, both placed); a stage group replacing the ground and one shown in the evening and at night (the tick hides it by day); the
limits and the budgets (props, monsters and display-list bytes left out with a line).

In the game, props on arenas 19, 20 and 6 (base buildings, single meshes, torches by night, Dark Magicians playing their idle) and on
a new stage (groups by time of day) draw, and battles on them play to their end; up to 120 copies of a heavy tree ring play without a
crash (the ones past the 8 MB budget left out with a line). A mod without props leaves a place's pictures pixel for pixel as without
it. Not tried in the game: a group on a stage's ground placement (the self test covers it), props on a new stage 23-26 or 28, scene
models (`scene:<n>`) and files of the mod (the self test reads files only through the scan), the card menu over a place with props.
Props are PC-only, so there is no console comparison.

## The toolkit

The toolkit's New arenas and Stages tabs place props in a 3D view (asset browser with the format's references and parts, groups,
meters against the limits and the display-list budget counted as the game counts them) and write `data/props.toml`. For new stages it
also writes a prop's footprint as wall cells into the terrain; a retail stage's terrain cannot take them (props there are
walk-through).

**Static props from a glTF.** The toolkit's **Add glTF…** writes a file of the mod, `props/<name>.dat`, that the game takes as it
takes any file of the mod: a big-endian HSD archive with one public `scene_data` (`SceneData` with one model set, no camera, lights or
fog; `ModelSetDesc` without animations). Each glTF node with a mesh is a joint, each primitive a DObj with an MObj built like the
scenery's (`RENDER_DIFFUSE`, vertex colours, one texture), rigid PObjs (indexed `GX_F32` positions and normals, `GX_RGBA8` colours,
`GX_F32` texture coordinates; at most 65,535 vertices and 60,000 triangles per PObj; triangle strips). A glTF BLEND material goes to
the translucent pass, MASK to the texture-edge pass with an alpha test, OPAQUE to the opaque pass; single-sided meshes cull back faces
and their triangles are written clockwise (the game's front faces).
