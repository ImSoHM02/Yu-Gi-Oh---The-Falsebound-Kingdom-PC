# HSD model archives on the host: conversion at load and lifetime

Every `Model/*.MRG` archive the game loads (MONSTER.MRG members, the BATTLE and LOCAL scenery archives cut into 20 slots) is
converted to host layout when the loader's read completes, through the type descriptors generated from the `DAT_*` annotations
(`dat-generator.md`). The game's own HSD code then loads, animates and draws the models through Aurora. Mission scripts, map data
and the other big-endian data files the game reads raw are converted by a separate path (`file-conversion.md`).

## The hook (`src/model_host.c`)

Same wrapping as `dvd_host.c` and `asset_host.c`: the decomp file is compiled as part of the port's unit (included, not
copied; `CMakeLists.txt` drops `model.c` from `decomp_game`) with names redirected by macros:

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
number of bytes that were read. Truncated archives still fail.

## Memory and lifetime

* **Where the converted structs live: host `malloc`** (the `DatCtx`'s chunks, sized by the archive: a quarter of its data
  plus 16 KiB per chunk, 1 MiB at most), not the game's heap and not the MEM1 arena. They are about a fifth of the
  archive (14.4 MB if all 187 MONSTER.MRG archives were loaded at once; a loaded model costs 35 to 220 KB) and nothing
  addresses them by offset: every pointer into them is a host pointer made by the converter. `config.mem1Size` is 64 MB
  (about 48 MB of HSD heap) for the joint trees of props ([props.md](props.md) "The budget").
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
  until the next parse anywhere. The self test checks this (reload replaces, bounded count after 186 reloads), and
  `port_model_archive_stats` prints the counts at the end of every run (`model archives: N converted, N alive, 0 released but not freed`).

## Annotated types (the generator's input, PC port rule 4)

Roots in `tools/dat_types.toml`: `SceneData`, `TplPalette`. In the game's headers (`decomp/include/game/`), every type the
generator emits a descriptor for:

* `model.h`: `SceneData` (four roots: `ModelSetDesc** models DAT_TERMINATED(0)`, `SceneCamera* camera`,
  `SceneLightSet** lights DAT_TERMINATED(0)`, `SceneFogSet* fog`), `ModelSetDesc` (`joint`, `anim`, `matanim`,
  `shapeanim`, the three arrays `DAT_TERMINATED(0)`), `SceneCamera` (`cobj`, `anim DAT_TERMINATED(0)`), `SceneLightSet` and
  `SceneFogSet` (`{ HSD_LightDesc* light / HSD_FogDesc* fog; void* anim DAT_UNTYPED }`: the animation lists of 83 light sets and
  10 fogs are not worked out and stay reported as `untyped`).
* `asset_path.h`: `TplPalette`, `TplDescriptor`, `TplImage`, `TplClut`.
* The joint, mobj, pobj, animation, camera, light and fog descriptions come from the HSD headers
  (`decomp/src/sysdolphin/baselib/*.h`, 43 types, annotated).

The archives store four pointers in `SceneData` in all 601 files; the game reads only the first two.

Regression oracle for the converter: `archive_test --all --scan-models --no-stock --check-extents --tpl` prints digests of the
converted data (MONSTER, scene containers, TPL); a converter change that should not change the output must leave them equal.
About 74% of the relocations over the 187 MONSTER archives and 83% over the 414 stage archives are explained: the rest is
unreachable residue, see `dat-generator.md`.

## GXSetArray extents, display lists, and the asynchronous command stream

* `port_GXSetArray` (`src/compat.c`) passes `dat_blob_extent(base)` (the converter's record of where each vertex array ends:
  up to the next address any pointer of the archive refers to) with `le = false`, so the arrays stay big-endian.
  `(highest index + 1) * stride` fits inside the extent for all 34,622 indexed arrays of 10,182 PObjs on the disc
  (`archive_test --check-extents`). The extents survive `dat_trim`; a 64 KiB guess is only the fallback for arrays the game
  builds at run time (none seen). The self test checks per archive that every indexed array of every PObj of all 186
  MONSTER.MRG models and of two scenery archives has an extent and lies inside the raw image.
* `port_GXCallDisplayList` (`decomp/include/dolphin/gx.h` shim, `src/compat.c`): Aurora copies a display list into its command
  stream at the call (so the list only has to be right then), and the shim counts calls whose list lies outside the data of
  a loaded archive.
* **Aurora's command processor runs on its own thread** (`aurora::gx::fifo::worker_main`) and aborts the process on a
  malformed stream ("unknown opcode", "draw vertex data overrun", "Reader overrun", "indexed XF load from unmapped array":
  a command stream that lost its alignment). The port's `GXWaitDrawDone` is an empty stub (`sdk_gx.c`), so nothing the game
  thread does waits for the worker. Two diagnostics find the writer: `PORT_GX_SYNC=1` drains the stream (`AuroraGXSync`) after
  each phase of the frame and prints the phase, and `PORT_TRACE_PRIM=1` does it after every prim (`gxstate_host.c`), printing
  the prim and, for every type but the rectangle, the call stack.

## Port-side guards and diagnostics

1. **Prims whose vertex program does not emit their vertices** (`gxstate_host.c`): counted and logged ("drawn anyway"); the three
   submission functions (`gfx_draw_prim`, `gfx_submit_at`, `gfx_submit`) pass every prim on and the final summary line says how
   many had a bad program. The overlay structs that build prims by hand split the 64-bit `GfxPrim.vtx_prog` into two `u32`
   halves; the decomp puts them in host order under `TARGET_PC`, so on a little-endian host the program is whole and the
   counter stays 0. Only prim types 0 to 6 read it (the rectangle, type 7, does not).
2. `crash_handler.c` defines `__report_gsfailure` and names the culprit's frame of a `/GS` fail-fast, and prints the data symbol
   an access violation touched (when the PDB has one).
3. `PORT_TRACE_EVT=1` traces the event script player (script id, position, window texts); `--debug-models` cycles all 186 models
   through model slot 0x10 on any scene.

## Shape animations

Shape animations (`HSD_ShapeSet`, `pobj.c` `drawShapeAnim`) blend the shape targets' positions and normals on the CPU into float
buffers, and `interpretShapeAnimDisplayList` emits them with `GXPosition3f32` and friends, 26 bytes per vertex (direct position
and normal, indexed texture coordinate). The targets' vertex arrays are archive data and stay big-endian, but
`get_shape_vertex_xyz`, `get_shape_normal_xyz` and `get_shape_nbt_xyz` read them on the CPU with `memcpy` and `u16`/`s16` loads.
Read as host values every float is garbage: polygons thousands of units wide that move with the blend weights (arena 8's forest
around the plaza is such a mesh).

The three functions decode big-endian under `#ifdef TARGET_PC` (`decomp/src/sysdolphin/baselib/pobj.c`: `shape_be_f32`,
`shape_be_u16`, `shape_be_s16`; the console branch is the original text). They are the only CPU readers of a vertex array
(`grep '->vertex' decomp/src/` finds the two `GXSetArray` calls and these three).

Which archives have shape sets (`archive_test --scan-models --all` prints them): `BATTLE08.MRG` record 3 (arena 8) and `SCENE.MRG`
records 1, 11 and 14. `PORT_TRACE_MODEL=1` prints `N shape sets` after the conversion of any archive that has them.

Diagnostics that found it: `PORT_FRAMEGEN_DUMP_DIR` dumps the GX command stream of a tick for diffing, and
`PORT_FRAMEGEN_KILL_VS=26` turns off the draws whose vertices carry direct float positions.

## Not verified

* `SCENE.MRG` records 1, 11 and 14 (shape sets) have not been seen on screen.
* `--debug-models` submits the draws of all 186 models (about 30 more display lists per frame in the title) and none
  appears on screen in the title's camera; the camera or the scale of that scene probably hides them.
* The light and fog descriptions are converted (their animation lists are `untyped`) but nothing reads them: the game
  builds its own lights (`light.c`, see `lighting.md`).
* The cross-fade tree `model_tick_anim` builds from the same `scene_data` is not tracked by the lifetime rules (a reload of a slot
  while a fade tree is alive would leave it pointing at freed structs).
* HSD ID tables (`HSD_IDInsertToTable`) after an archive is freed.

## The game's IK and constraints on PC

`src/port_selftest_ik.c` (part of `--selftest`) loads Dark Magician (MONSTER.MRG member 24) through `model_load`, plays
every animation set one frame at a time the way a battle does (`model_select_anim`, `model_set_anim_rate`, `model_jobj_anim_all`)
and sets the joint matrices up in `HSD_JObjDispAll`'s order. It checks that the six constrained IK targets land on their goals in
every frame, that the staff (joint 88) stays in the hand in sets 0 and 2-4, and that in set 1 (which throws the staff along the
hidden joint 144, `decomp/docs/game-engine.md` 2.2) joint 144 meets the hand's grip at both hand-overs (frames 0 and 107, within
0.002): that only holds when the arm's IK solve matches the animation's, so it covers `resolveIKJoint1/2`,
`HSD_RObjGetGlobalPosition`, RObj animations and the RObj/IK-hint conversion on x64.

`PORT_DUMP_JOINTS=<member,...>` (MONSTER.MRG members, as the toolkit numbers monsters) with `PORT_DUMP_JOINTS_DIR=<dir>` also
writes, during `--selftest`, `joints_monster_NNN.bin` in the format of the toolkit's `--dump-joints` (rest pose, then every frame
of every set) and `joints_monster_NNN.txt` (per joint: index, parent, flags, IK goal, rigid PObj, its RObjs as
`r<type>:<constraint>:<on>[@joint|:limit|:bone length:twist]`, and its description's translation/rotation/scale), for comparing
the game's matrices with the toolkit's.
