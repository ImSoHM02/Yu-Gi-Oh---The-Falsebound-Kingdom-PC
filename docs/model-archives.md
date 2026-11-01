# HSD model archives on the host: conversion at load, lifetime, and what the first 3D scenes found

State (2026-10-08): every `Model/*.MRG` archive the game loads (MONSTER.MRG members, the BATTLE and LOCAL scenery
archives cut into 20 slots) is converted to host layout when the loader's read completes, through the type descriptors
generated from the `DAT_*` annotations (`dat-generator.md`). The three title models, the card menu's monster previews
and the battle demo's six monsters draw through the game's own HSD code and Aurora. `--selftest` loads all 186
MONSTER.MRG model ids through the game's loader. The story path stopped at the first mission script (a different,
non-HSD file format: "Where it stops"; converted since, see `file-conversion.md`), the challenge path runs to the team editor and survives soaks of thousands of
frames.

## The hook (`src/model_host.c`, no edit of `decomp/src/game/model.c`)

Same wrapping as `dvd_host.c` and `asset_host.c`: the decomp file is compiled as part of the port's unit (included, not
copied; `CMakeLists.txt` drops `model.c` from `decomp_game`) with four names redirected by macros:

| Call in `model.c` | Redirected to | What it does |
|---|---|---|
| `HSD_ArchiveParse` (in `model_parse_archive`, the one caller on the whole disc path) | `port_HSD_ArchiveParse` | validates the header, converts the object graph of the public symbol `scene_data` (`SceneData`: models, camera, lights, fog) with `dat_open` + `dat_convert_root(T_SceneData)`, records the set, fills the slot's `HSD_Archive` (host-order header, data and top pointers) |
| `HSD_ArchiveGetPublicAddress` | `port_HSD_ArchiveGetPublicAddress` | `"scene_data"` returns the converted root; no other symbol is described (a message says so) |
| `game_free` | `port_model_game_free` | `model_release_resources` frees the loader-allocated archive buffer with it; the set built from that buffer is marked dead there |

What the game gets: `m->scene_data` is a host `SceneData*` whose `models[i]->joint`, `anim`, `matanim`, `shapeanim`,
`camera->cobj` and so on are host pointers to host-layout structs (scalars swapped once). Display lists, vertex arrays,
texels, palettes and keyframe streams are not touched: the converted structs point into the big-endian buffer the DVD
loader read (`HSD_VtxDescList.vertex`, `HSD_PObj.display`, image data, `HSD_FObjDesc.ad`...), which is what Aurora
takes. `HSD_JObjLoadJoint`, the animation attach and every HSD draw function run unchanged on the converted data.

**The size check.** The original parse succeeded when `header.file_size == size`, where `model_parse_archive` had clamped `size`
to `*(u32*)file` (the archive's first word is its file size). On the host that word reads byte-swapped, so the clamp can
cut the size to garbage. `port_HSD_ArchiveParse` takes the size from the header (big-endian read) and compares it with
the size it was given only when that is not the clamped value (`file_size != *(u32*)src`), i.e. when it really is the
number of bytes that were read. Truncated archives still fail; the false failure of the naive version cannot happen.

## Memory and lifetime

* **Where the converted structs live: host `malloc`** (the `DatCtx`'s chunks, sized by the archive: a quarter of its data
  plus 16 KiB per chunk, 1 MiB at most), not the game's heap and not the 24 MB MEM1 arena. They are about a fifth of the
  archive (20.0% over the 187 MONSTER.MRG archives, 14.4 MB if all of them were loaded at once; a loaded model costs
  35 to 220 KB) and nothing addresses them by offset: every pointer into them is a host pointer made by the converter.
  The arena (reserved 0xD38000 bytes plus XFBs and FIFO, about 8 MB left for the HSD heap) is untouched by them, so
  `config.mem1Size` stayed at 24 MB; no run, the 4000-frame soaks and the all-models run included, got near the limit. Since 2026-11-01
  it is 64 MB (about 48 MB of HSD heap), for the joint trees of props ([props.md](props.md) "The budget").
* **The raw buffer stays where the DVD loader read it** (the arena: slot `n` at `+0x170000 + (n << 19) - 0x8000`, the
  scenery at `+0xB70000 - 0x8000`, or a `game_alloc` block for loose files), big-endian and unmodified. The converted
  structs refer to it for every blob, so a set lives exactly as long as its buffer.
* **After the conversion, `dat_trim`** frees the converter's bookkeeping (per-word type and address maps, memo,
  relocation table, ranges: about four times the archive's data size while it exists). What stays per archive: the
  structs and the table of vertex-array extents (`dat_blob_extent`).
* **Release.** A set ends in one of three ways: (a) the game frees the loader-allocated buffer (`model_release_resources` ->
  `game_free`): marked dead, not freed at once, because `model_release_resources` unrefs the joint tree right after and nothing may
  read freed data on the way; (b) a new archive is parsed into the same slot's `HSD_Archive` or into memory that overlaps
  the old buffer (the bundled loads reuse one block per slot, the scenery loads cut 20 archives out of one block): the
  old set is dead by definition; (c) dead sets are freed at the start of the next parse. So at most one set per slot plus
  the dead ones of the last release are alive; a slot that is released and never reloaded keeps its set (about 80 KB)
  until the next parse anywhere. Checked by the selftest (reload replaces, bounded count after 186 reloads) and by
  `port_model_archive_stats` (printed at the end of every run: `model archives: 223 converted, 12 alive, 0 released but not freed`).

## Annotated types (the generator's input, PC port rule 4)

Roots in `tools/dat_types.toml`: `SceneData`, `TplPalette` (56 descriptors, the 57th, `PortSceneData`, is gone). In the
game's headers (`decomp/include/game/`), every type the generator emits a descriptor for:

* `model.h`: `SceneData` (**now four roots**: `ModelSetDesc** models DAT_TERMINATED(0)`, `SceneCamera* camera`,
  `SceneLightSet** lights DAT_TERMINATED(0)`, `SceneFogSet* fog`), `ModelSetDesc` (`joint`, `anim`, `matanim`,
  `shapeanim`, the three arrays `DAT_TERMINATED(0)`), `SceneCamera` (`cobj`, `anim DAT_TERMINATED(0)`), and the two types
  added on 2026-10-08, `SceneLightSet` and `SceneFogSet` (`{ HSD_LightDesc* light / HSD_FogDesc* fog; void* anim DAT_UNTYPED }`:
  the animation lists of 83 light sets and 10 fogs are not worked out and stay reported as `untyped`).
* `asset_path.h`: `TplPalette`, `TplDescriptor`, `TplImage`, `TplClut` (annotated on 2026-10-07).
* `decomp/include/game/` has no other archive-resident struct on the model path: the joint, mobj, pobj, animation, camera, light
  and fog descriptions come from the HSD headers (`decomp/src/sysdolphin/baselib/*.h`, 43 types, already annotated).

`SceneData` replaces the port's `PortSceneData` (`include/port_scene.h`, deleted): the archives store four pointers
in all 601 files and the game only reads the first two, but the type now says what is there. The change is two members
and two small structs in a header; the decomp build is unchanged (all 2,813 per-function `fuzzy_match_percent` values
identical to the values before the edit, compared from `build/GYFEA4/report.json`; `rm -f build/GYFEA4/ok; python
decomp/configure.py && ninja` prints `build/GYFEA4/main.dol: OK`; `decomp/tools/equiv_check.py --no-detail` keeps exactly the five
accepted WARNs `map_units_move`, `battle_build_arena`, `battle_setup_models`, `battle_update`, `battle_result`).

Regression oracle for the converter: `archive_test --all --scan-models --no-stock --check-extents --tpl` prints the same
digests after the `dat_trim` and chunk-size changes (MONSTER 0x38BEE48B2C21F203, scene containers 0x597664ACA9C7BDAE,
TPL 0x48030BDD2A243C0B; these include the lights and fog sets, so they differ from the 2026-10-07 digests that
converted only two roots). 72.85% of the relocations of MONSTER record 0 are explained (73.73% over all 187, 83.05% over
the 414 stage archives): the rest is unreachable residue, see `dat-generator.md`.

## GXSetArray extents, display lists, and the asynchronous command stream

* `port_GXSetArray` (`src/compat.c`) passes `dat_blob_extent(base)` (the converter's record of where each vertex array ends:
  up to the next address any pointer of the archive refers to) with `le = false`, so the arrays stay big-endian.
  `archive_test --check-extents` had already shown that `(highest index + 1) * stride` fits inside the extent for all
  34,622 indexed arrays of 10,182 PObjs on the disc. At run time the extents survive `dat_trim`, and the call is counted:
  **0 of 178,239 calls (all-models run), 0 of 69,096 (4000-frame challenge run) had no recorded extent**; the old 64 KiB
  guess is only the fallback for arrays the game builds at run time (none seen). The selftest checks the same
  per archive: every indexed array of every PObj of all 186 MONSTER.MRG models and of two scenery archives has an
  extent and lies inside the raw image.
* `port_GXCallDisplayList` (`decomp/include/dolphin/gx.h` shim, `src/compat.c`): Aurora copies a display list into its command
  stream at the call (so the list only has to be right then), and the shim counts calls whose list lies outside the data of
  a loaded archive: **0 of 414,090**.
* **Aurora's command processor runs on its own thread** (`aurora::gx::fifo::worker_main`) and aborts the process on a
  malformed stream ("unknown opcode", "draw vertex data overrun", "Reader overrun": a command stream that lost its
  alignment; the intermittent "indexed XF load from unmapped array 21" of the soak runs has the same signature, opcode
  0x20 read where a vertex should be, and was not seen again after the prim guard, which makes the same cause likely but
  does not prove it). The port's `GXWaitDrawDone` is an empty stub
  (`sdk_gx.c`), so nothing the game thread does waits for the worker. Two diagnostics find the writer:
  `PORT_GX_SYNC=1` drains the stream (`AuroraGXSync`) after each phase of the frame and prints the phase, and
  `PORT_TRACE_PRIM=1` does it after every prim (`gxstate_host.c`), printing the prim and, for every type but the
  rectangle, the call stack. With them the abort that reproduced on the challenge path was attributed in two runs.

## What this task found and fixed on the port side

1. **`gfx_draw_main_tex_fullscreen` overran its stack record** (`gxstate_host.c`): the fade quad's local `GfxQuadPrim` is 0x40 bytes and the
   texture block written after `prim_set_main_tex` ends at 0x42 (tag 0x48). Harmless on the console (the frame has slack), a
   `/GS` fail-fast on every fade quad on the host: pressing A on the hero select screen killed the process (exit
   0xC0000409, no exception, no abort). `crash_handler.c` now defines `__report_gsfailure` and names the culprit's frame; the unit
   `gxstate_host.c` (gxstate.c included with `GfxQuadPrim` renamed to a padded copy) fixed it at first; since the decomp pads the record under `TARGET_PC` (2026-10-08) the port no longer pads anything.
2. **Prims whose vertex program does not emit their vertices** (`gxstate_host.c`): see "Decomp-side findings" 3. Such a prim
   was skipped and logged instead of aborting Aurora; type 7 (the rectangle) is never affected. After the decomp-side fix
   (halves in host order under `TARGET_PC`) the check is only a counter and a log (2026-10-08, "drawn anyway"): the three submission
   functions (`gfx_draw_prim`, `gfx_submit_at`, `gfx_submit`) pass every prim on and the final summary line says how many had a bad program.
3. **Custom MObj classes**: redirected to `sizeof` here at first; `model.c` passes `sizeof` itself since 2026-10-08 and the redirect is gone.
4. `crash_handler.c` also prints the data symbol an access violation touched (when the PDB has one), `PORT_TRACE_EVT=1`
   traces the event script player (script id, position, window texts), `--debug-models` cycles all 186 models through
   model slot 0x10 on any scene (draws are submitted; none showed up on screen in the title's camera, see below).

## How far NEW GAME goes (screenshots under `<home>/AppData/Local/Temp/ps/fbkf_run/`, never in the repo)

Run commands (build in `<home>/AppData/Local/Temp/ps/fbkf`, scripted input from `input.md`):

    yugioh_fk.exe --disc <iso> --frames 560 --input-script "400:START,480:A,560:A" --shot-dir <dir> --shot 470,520,650

| Frames (script) | Screen | Screenshot |
|---|---|---|
| 400 | title with the three god-monster models, PUSH START | `frame_00400.png` |
| 470 (`400:START`) | NEW GAME / LOAD GAME | `s2/frame_00470.png` |
| 520 (`480:A`) | STORY / CHALLENGE | `s2/frame_00520.png` |
| 650 (`560:A`, STORY) | HERO: Kaiba / Yugi (the memory card has no save: `Failed to open file: Yu_Gi_Oh_FK`, handled by the game) | `s3/frame_00650.png` |
| 860 (`700:A`) | "WAR CAMPAIGN" | `s6/frame_00860.png` |
| 960 | the world map, then the first mission script: **crash** (below) | `s6/frame_00960.png` |
| 700 (`540:DOWN,580:A`, CHALLENGE) | LEVEL: SUPER EASY .. SUPER HARD | `s7/frame_00700.png` |
| 880 (`700:A`) | CHALLENGE hero select | `s8/frame_00880.png` |
| 1100 (`900:A`) | Marshal Select (textured prims, the PICTURE archive) | `s16/frame_01100.png` |
| 1450 (`1150:A,1350:A`) | Team Make Up: 12 monster pictures, 3D previews of selected monsters in the scene | `s17/frame_01450.png`, `s19/frame_03190.png` |
| idle title, frame ~1350 | after about 45 s without input the title starts a battle demo: arena archive BATTLE06.MRG, six monsters (slots 1, 0x10 to 0x13, 8), `GUARD` text | `s24/frame_01500.png` |

Soaks: the challenge path to the team editor for 4000 frames (29.95 frames/s, exit 0), the battle demo for 3000 frames,
the all-models run for 2500 frames (`--debug-models`, 186 models, exit 0). No FIFO abort in any run after the prim guard;
before it, every run of the challenge path (seven, with and without the diagnostics) aborted in Aurora's worker thread at the
same place.

## Where it stops (the next blockers)

1. **Mission scripts and map data are big-endian files the game reads raw** (design decision, a subsystem; **done 2026-10-08:
   converted at load, `file-conversion.md`**). The story path
   loads `map000_map_000.dat`, `map000W.dat` and `y01.lsc` through the plain file loader (`hub.c:145-154`, `HubCmd`
   records of 0x10 bytes: `u8 id, u8 op, union { u16 w[7]; u8 b[14]; } arg`), and the hub scene's script step shows its
   first message with `arg.w[0]` = 0x470A instead of 0x0A47: the text id is read byte-swapped and
   `text_get_message` indexes `text_msg_index` far past its 4,791 entries (crash at `text.c:149`, after the world map). The
   union's fields are bytes or halfwords depending on the opcode, so a swap needs a per-opcode layout table (or the
   interpreters' own reads wrapped); the same format feeds the map scene (`map.c`). This also covers the map
   files themselves and the other big-endian files the original read in place.
2. Decomp-side issues below (all small, all found by running).
3. Not reached: THP movies (`movie player 0`, the title falls back to the battle demo by itself), the memory card writes,
   real audio. The `voices ... running of N` figure of the status line grows by about one per 100 frames in menus
   (7 at frame 900, 42 at 4000 in the challenge run); if the silent audio never releases a voice that is a leak: not
   investigated here.

## Decomp-side findings (for decomp workers; none was edited except the annotation of `SceneData`)

1. **`model.c:641` and `:660`**: `hsdInitClassInfo(..., "custom_hsd_mobj0"/"custom_hsd_mobj1", 0x54, 0x24)` pass the console's
   class and object sizes as literals. On 64-bit `sizeof(HSD_MObjInfo)` and `sizeof(ModelMObj)` are larger and
   `class.c:94-95` (`obj_size >= parent->obj_size`) fires on the first model load. Fix: `sizeof(HSD_MObjInfo)`,
   `sizeof(ModelMObj)` (identical code on the console). Fixed on the decomp side (2026-10-08); the redirect in `model_host.c` is gone.
2. **`gxstate.c`, `gfx_draw_main_tex_fullscreen`** (`GfxQuadPrim q`): the prim is 0x44 bytes long with its texture block; the local is 0x40.
   Pad it like `gfx_draw_screen_copy` (`struct { GfxQuadPrim q; u8 tail[0x10]; }`) under `TARGET_PC` (it would change the matched
   frame otherwise). Worked around in `gxstate_host.c`.
3. **The 64-bit vertex program is split into two words in overlay structs.** `GfxPrim.vtx_prog` is a `u64`; the overlay
   structs that hand-built prims use declare it as `u32 vtx_prog_hi; u32 vtx_prog_lo;` (console order, high word first):
   `DrawQuad` (`gxstate.h`), the six `Hud*` structs of `hud.h`, `text.h:50-51`, `title.h:116-117`, the two
   local structs of `light.c` (lines 29, 45-46), and `q.vtx_prog_lo = 0x9B9B9B9B` in `map.c`. On a little-endian host
   the halves are swapped, so the program is 0 in its low nibble and draws no vertex. Only prim types 0 to 6 read it
   (the rectangle, type 7, does not): found with the trail effect (`hud_draw_trail`, type 2, flags 0x802). `math_prim_to_view`
   (`math.c`) reads the same program to find the vertex slots and returns 0 for such a prim, so it is not sent either.
   Fix: put the two members in host order under `TARGET_PC` (or declare a `u64`); the guard in `gxstate_host.c` then never fires.
4. **`event.c`, `evt_start`**: `game_memset(g, 0, 0x1D4)` clears the console size of `EvtState`. On x64 the struct
   is 0x1F8 bytes (`ret[4]`, `pc`, `mark`, `arena` are pointers) and the clear covers offsets 0 to 0x1D3, so `no_shadow`
   (host offset 0x1D4, "the shadow pre-pass is skipped while set") keeps its value from the previous script, as does
   `mark` (never read). Use `sizeof(EvtState)` minus the trailing members that are assigned right after, or a type
   that has the same size on both. Other literal-size clears to audit for structs with pointers:
   `game_memset(..., 0x...)` in `card_data.c`, `battle.c` (2), `fog.c`, `model.c`, `unit_8009C110.c`, `unit_800A2BA8.c`.
5. Mission scripts, map files and the other big-endian data files (above, "Where it stops" 1).

## Shape animations (2026-10-09: the battle demo's "flickering floor")

The idle title's battle demo (`PORT_SEED=1`: arena 8, mission 2, night, from about frame 2200) showed huge flat untextured polygons
(black and dark green wedges and walls) that changed every frame and hid the floor and the monsters behind them. First reported as the
floor alternating between textured and black each tick. It was not the floor, a texture, lighting or Aurora: the GX command stream of
two ticks was identical in everything but matrices and lights (diffed with `PORT_FRAMEGEN_DUMP_DIR`), and turning off the draws whose
vertices carry their positions as direct floats (`PORT_FRAMEGEN_KILL_VS=26`) gave a correct arena.

Those draws are **shape animations** (`HSD_ShapeSet`, `pobj.c` `drawShapeAnim`): the CPU blends the shape targets' positions and
normals into float buffers and `interpretShapeAnimDisplayList` emits them with `GXPosition3f32` and friends, 26 bytes per vertex
(direct position and normal, indexed texture coordinate). The targets' vertex arrays are archive data: they stay big-endian (the
rule for vertex arrays, Aurora reads them so), but `get_shape_vertex_xyz`, `get_shape_normal_xyz` and `get_shape_nbt_xyz` read them on
the CPU with `memcpy` and `u16`/`s16` loads, so every float was byte-swapped garbage: polygons thousands of units wide that moved with
the blend weights. The arena's scenery (the forest around the plaza) is such a mesh.

Fix: the three functions decode big-endian under `#ifdef TARGET_PC` (`decomp/src/sysdolphin/baselib/pobj.c`: `shape_be_f32`, `shape_be_u16`,
`shape_be_s16`; the console branch is the original text and `pobj.o` is byte-identical). It is the only CPU reader of a vertex array
(`grep '->vertex' decomp/src/` finds the two `GXSetArray` calls and these three). Nothing else changed: the title frames before the demo
are pixel-identical, the demo from frame 2200 is now the arena (stone plaza, forest, shadows).

Which archives have shape sets (`archive_test --scan-models --all` prints them): `BATTLE08.MRG` record 3 (arena 8) and `SCENE.MRG`
records 1, 11 and 14. Only the first was seen on screen. `PORT_TRACE_MODEL=1` now prints `N shape sets` after the conversion of
any archive that has them, so the first run through a scene that uses one shows up in the log.

## Not verified

* Colours and lighting of 3D models: **solved 2026-10-08, see `lighting.md`.** The dark title models, the olive previews, the
  dim green battle demo and the missing arena and map ground had three causes, none of them in the model conversion:
  Aurora's `GXSetChanMatColor`/`GXSetChanAmbColor` overwrote a channel's RGB when HSD set its alpha half (black material
  on every lit surface), the arena and stage tables were `u32` words read as bytes (no scenery drawn, garbage lights), and
  `tev.c`'s `u32` colour compare. The title and the battle demo match Dolphin side by side (the title scene and one arena at
  one time of day); the converted `HSD_LightDesc`/fog sets are still unread (the game builds its own lights, light.c).
  Still not compared with Dolphin: the Team Make Up previews, the story map and the first battle (no input source for Dolphin).
* `--debug-models` submits the draws of all 186 models (about 30 more display lists per frame in the title) and none
  appears on screen in the title's camera (re-run after the lighting fix: still none; the draw is submitted in the 3D pass
  with the scene's camera and lights, but nothing shows, so camera or scale of that scene hides it). The card menu, the title
  and the battle demo are the scenes with verified 3D output.
* Models with envelopes (skinned) and shape animations were loaded and built into joint trees by the selftest and drawn
  by the all-models run (no Aurora abort). The shape-animation path was fixed in the frame-rate follow-up ("Shape animations",
  below); envelope (skinned) pobjs need no CPU read of vertex data (the matrices go to the GPU) and drew correctly in every scene seen.
  Of the 601 archives, 4 have shape animations; only `BATTLE08.MRG` record 3 (arena 8) was seen on screen. `SCENE.MRG` records 1, 11
  and 14 also carry shape sets: the scenes that load them (`PORT_TRACE_MODEL=1` prints `shape sets` for each) did not come up in the
  title, the demo, the story to the first battle and its results.
* The light and fog descriptions are converted (their animation lists are `untyped`) but nothing reads them.
* The cross-fade tree `model_tick_anim` builds from the same `scene_data` is not tracked by the lifetime rules (a reload of a slot
  while a fade tree is alive would leave it pointing at freed structs).
* Everything about HSD ID tables (`HSD_IDInsertToTable`) after an archive is freed.

## The game's IK and constraints on PC (2026-10-17)

`src/port_selftest_ik.c` (part of `--selftest`) loads Dark Magician (MONSTER.MRG member 24) through `model_load`, plays
every animation set one frame at a time the way a battle does (`model_select_anim`, `model_set_anim_rate`, `model_jobj_anim_all`) and sets the joint
matrices up in `HSD_JObjDispAll`'s order. It checks that the six constrained IK targets land on their goals in every frame, that
the staff (joint 88) stays in the hand in sets 0 and 2-4, and that in set 1 (which throws the staff along the hidden joint 144,
`decomp/docs/game-engine.md` 2.2) joint 144 meets the hand's grip at both hand-overs (frames 0 and 107, within 0.002): that only holds
when the arm's IK solve matches the animation's, so it covers `resolveIKJoint1/2`, `HSD_RObjGetGlobalPosition`, RObj animations
and the RObj/IK-hint conversion on x64.

`PORT_DUMP_JOINTS=<member,...>` (MONSTER.MRG members, as the toolkit numbers monsters) with `PORT_DUMP_JOINTS_DIR=<dir>` also
writes, during `--selftest`, `joints_monster_NNN.bin` in the format of the toolkit's `--dump-joints` (rest pose, then every frame
of every set) and `joints_monster_NNN.txt` (per joint: index, parent, flags, IK goal, rigid PObj, its RObjs as
`r<type>:<constraint>:<on>[@joint|:limit|:bone length:twist]`, and its description's translation/rotation/scale). On 2026-10-17
the game's matrices and the toolkit's were equal bit for bit for all 187 monsters, every set and frame.
