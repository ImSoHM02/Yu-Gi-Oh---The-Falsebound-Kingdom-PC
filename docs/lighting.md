# 3D lighting, colour and the missing ground (2026-10-08)

State: the title models, the Team Make Up previews, the battle demo (every arena and time of day that the demo
picks), the story map's ground and the first battle draw lit, in colour, with their arenas, and look like Dolphin's
output where a side by side was possible ("Comparison with Dolphin"). Before, every 3D surface was black or a
dim tint and the arena and map ground were missing. There were three independent causes, none of them in Aurora's
lighting shader.

## Causes and fixes

### 1. Aurora's `GXSetChanMatColor` and `GXSetChanAmbColor` overwrite the whole register (all lit surfaces black)

The SDK keeps one RGBA register per colour channel pair (XF 0x100A to 0x100D). A call with `GX_COLOR0` or `GX_COLOR1`
updates only the RGB part of it, a call with `GX_ALPHA0` or `GX_ALPHA1` only the alpha part, and only `GX_COLOR0A0` /
`GX_COLOR1A1` set all four components. HSD relies on that (`tev.c`, `HSD_SetupChannel`, called by
`HSD_SetupChannelMode` for every material): the diffuse channel is set with the material colour and then the alpha
channel is set with `{0, 0, 0, alpha}`. Aurora (commit 77997d4, `lib/dolphin/gx/GXLighting.cpp`) writes the whole packed
colour of the call to the register for either channel, so the second call turned the material black: lighting
multiplies the material colour, so every lit surface came out black and what showed was only a dim remainder (what
the specular channel lit, and the rim of a spot light). The green and olive tints came from cause 2 and from the
selected-monster pulse of the card menu (below).

`GXSetChanCtrl` is fine (the SDK writes separate registers for the colour and alpha halves, as Aurora does).

Fix, port side, no Aurora change: `port/src/gx_chan.c` keeps a shadow of the four registers and always hands Aurora the
complete merged colour on `GX_COLOR0A0` / `GX_COLOR1A1`, for which both of Aurora's code paths agree. The shim
`port/include/dolphin/gx.h` redirects `GXSetChanMatColor` and `GXSetChanAmbColor` to `port_GXSetChanMatColor` /
`port_GXSetChanAmbColor` for every decomp source. The same change belongs upstream: in Aurora's two functions (the `id`
is already `GX_COLOR0/1` or `GX_ALPHA0/1` there, `GX_COLOR0A0/1A1` recurse into both) the packed value written to
`__gx->matColor[n]` / `ambColor[n]` should be merged with the register's previous value, for example

    if (id == GX_COLOR0 || id == GX_COLOR1) packed = (packed & 0xFFFFFF00) | (__gx->matColor[n] & 0xFF);
    else                                    packed = (__gx->matColor[n] & 0xFFFFFF00) | (packed & 0xFF);

(`ambColor` likewise). The port carries no Aurora patch because the shadow in `gx_chan.c` does the same from outside and
works with any Aurora revision; it can go once Aurora fixes the two functions.
Found by tracing the calls (`PORT_TRACE_GX3D`, below): the trace showed `GXSetChanMatColor chan 4 ff ff ff ff`
followed by `GXSetChanMatColor chan 2 00 00 00 00` in front of every draw.

### 2. The arena and stage tables are `u32` words that the game reads as bytes (missing arena and map ground, garbage lights)

`ArenaDef[20]` (`.rodata 0x8015B230`, 0x990 bytes each) and the stage table (`0x80167170`, 0x7A0 bytes per record) had no
recovered layout (the heading below describes the state before the fix), so `src/game/card_tables.c` defines them as `const u32 name[]` holding the console's big-endian words
as numbers. The game reads them through overlay structs (`ModelPlacement`, `ArenaEnv`/`ArenaLight` in effect.c,
`StageRec` in unit_800060C8.c, `ArenaDef` in model.h): u8, u16, s16, u32 and f32 members at their byte offsets. On a
little-endian host the bytes of every word are reversed, so:

* every `ModelPlacement.flags_e/flags_f` (visibility, render flags) read the wrong byte, and the arena scenery and the
  map ground (`StageDef.place`) were never shown (the models were loaded, nothing drew them);
* the lights read garbage: type nibble, colour (the green `9b ff 2b` of the old battle demo), positions of 1e9, fog
  type and range;
* the camera paths and masks of the arena (`cam_pos_*`, `cursor_mask*`, `cam_max`) were wrong.

Fix (decomp side, replaces the first port-side workaround of `static_tables.c` and `card_data_host.c`, now deleted): the
tables are typed C data. `include/game/scene_def.h` has the layouts (`ModelPlacement` with `u32 joint_mask[3]`,
`SceneLight` 0x38, `SceneEnv` 0x1D0, `StageDef` 0x7A0, `ArenaDef` 0x990, `BlankStageDef` 0x750 and `StageTable`), and
`src/game/card_tables.c` defines `ArenaDef lbl_8015B230[20]` and `StageTable lbl_80167170` with initialisers generated
from the original bytes, so the host's own compiler lays the fields out in its byte order and `main.dol` is
byte-identical (`data_check.py` clean). `effect.c`, `unit_800060C8.c`, `unit_8009C110.c` and `model.c` read them through
the same types (the private `ArenaEnv`/`StageRec_b0b4` overlays are gone); `fn_800A592C` and `fn_800A5900` return
`const ArenaDef*` and `const StageDef*`. The light descriptions keep their six words as `u32 desc[6]` (the three light
description types overlap, and C89 initialisers cannot select a union member); the readers cast the address as before.

What the stage table holds: 27 stage records (27 * 0x7A0 bytes, ids 0 to 26, model ids 5000 + 100 * id + n) and, up to the
monster table, 5,616 bytes (0x15F0) that are three identical records of 0x750 bytes: 20 placements of 0x18 bytes
(`MODEL_ID_NONE`, flags 7, -1, -1) and three empty environments. They are the same shape as a stage with a shorter
placement, nothing reads them, and `fn_800A5900`'s bound of 30 is loose (ids 27 to 29 land inside this block at offsets
that are not record starts). The block is part of the table's single object (the linker drops an unreferenced separate
object, which an experiment showed), so the table is one `StageTable`.

`port/src/port_selftest_tables.c` (`--selftest`) checks the 20 arenas and 27 stages for plausibility (model ids, light
types, finite positions, fog ranges, camera paths), the console's flag bytes (arena 0, placement 0: `2B C0` at offsets 0xE
and 0xF), a light and a model id from the literals, and that the stage table is one object of 0xE3D0 bytes ending in three
empty records. `PORT_TRACE_TABLES=1 yugioh_fk.exe --disc <iso> --selftest` prints every placement and light (arena 0, for
instance: an ambient light, a directional light at (1000, 2000, -500) and a point light, three stories with their fog colours
and ranges).

A grep of every initialised scalar array in `src/game` (not a proof) for the same pattern, a table that a reader casts to a
struct: the model offset tables of model.c (`u32[21]`), `gxstate.c`, `asset_path.c`, `thp.c` and the event tables are read at the
type they are declared with; `card_tables.c`'s other tables are typed structs (`MonsterDef`, `SkillDef`...) whose initialisers give
the right host layout. These two were the only u32 blobs read through overlays that the grep found; the placeholder data sweep of
the decomp side (CLAUDE.md, next tasks) should look for more.

### 3. `tev.c` compares and copies `GXColor` through `u32` masks (stale red in the channel cache)

`CompareRGB` and `CopyRGB` in `src/sysdolphin/baselib/tev.c` view a `GXColor` as a `u32` (0xRRGGBBAA on the console) and
mask `0xFFFFFF00`. On a little-endian host the same mask selects g, b and a: a change of the red component alone was
not seen by the channel cache (`HSD_SetupChannel`) and `CopyRGB` kept the old red. Not the cause of the black surfaces,
but it would have shown up as wrong tints for materials that differ only in red. Fixed in the decomp source under
`#ifdef TARGET_PC` (compare and copy by component); the GameCube branch is the original text (`strip_check.py`: identical;
`ninja` prints `main.dol: OK` with the original SHA-1; all 2,813 per-function `fuzzy_match_percent` values and the unit measures
are identical to a build of the same HEAD without the edit; `equiv_check.py --no-detail`: 243 OK, 52 NOTE, 5 WARN, the same five).

No other colour word in the 3D path is kept in a `u32`: the 2D layer's `u32 color` parameters (HUD, `fn_800A04F4`...) are
packed 0xRRGGBBAA words that the 2D prims copy as words (those draw correctly), and every 3D colour (`HSD_LightDesc.color`,
the material, `HSD_TExpCnst` of `fn_8009AA04`, the constants of `HSD_TExpSetReg`, fog) is a `GXColor`.

## What was not wrong

Checked by tracing and by experiment, so that nobody looks there again: Aurora's light, spot and distance attenuation, its
normal matrix and vertex normals (`GX_F32` in the model archives, big-endian, `frac` ignored), `GXInitLight*` and
`GXLoadLightObjImm` (the light objects reach XF as the SDK would send them), the HSD light setup
(`HSD_LObjSetupInit`: positions and directions in view space, spot cutoff, `GX_DA_STEEP` attenuation, ambient
from the ambient light object), the converted archive structs (`HSD_LightDesc` is not used by the game; it builds its own
lights in light.c), fog (`GXSetFog` types 2 to 7 with the table's colours and ranges), z mode, alpha compare and culling
(the cull modes and z modes the game sets are the ones the trace shows and the geometry is complete).

## The trace: `PORT_TRACE_GX3D`

`PORT_TRACE_GX3D=<frame>` or `<first>-<last>` (game frames as counted by the port's main loop) prints, with the prefix `[gx3d]`,
every GX state call the decomp makes in those frames: channels (`GXSetChanCtrl`, ambient and material colours,
`GXSetNumChans`), lights (`GXInitLight*` and the contents of each `GXLoadLightObjImm`), TEV (stages, order, colour and
alpha inputs and ops, constants, K selects), texture generation, fog, cull, z, alpha compare, blend, matrices,
projection, viewport, vertex descriptors and formats, `GXSetArray` (with the first bytes of the array and the extent
the loader recorded) and each `GXCallDisplayList`. How it hooks in (nothing in the decomp is edited): the shim
`<dolphin/gx.h>` includes `port/include/port_gx3d.h` after Aurora's header; every traced function becomes a macro for a
static inline wrapper that logs and then calls the real function (`GXSetChanMatColor` and `GXSetChanAmbColor` go through
the port's merge first). `PORT_GX3D_TRACE` is defined for the decomp targets only and for C (not the sound driver's C++).
The cost when the variable is not set is a load and a branch per call. `port/src/gx3d_trace.c` prints; `port_loop.c`
calls `port_gx3d_begin_frame` once per game frame.

Added 2026-10-09 (the shape-animation bug, `model-archives.md`): the trace also prints texture matrices (`GXLoadTexMtxImm`), texture
objects with the data pointer, a hash of its first 64 bytes, size, format and wrap, TLUT objects and loads (with a hash of the entries),
EFB copies (`GXSetTexCopySrc`, `GXSetTexCopyDst`, `GXCopyTex`), scissors, immediate draws (`GXBegin`), a hash of every vertex array
and display list, and `PORT_DL_RANGE=<first>-<last>` (with `PORT_DL_FRAME=<frame>`, default 0) which draws only the display lists
numbered first..last of each game frame (counted from 0 in call order) and skips the rest: bisecting which display list draws what took
five runs. To compare two traced frames: mask the pointers and diff the lines (`gxdiff.py` in the scratch tools did it), and for the
stream Aurora actually received, `PORT_FRAMEGEN_DUMP_DIR` (`frame-rate.md`).

Experiments in the same file (documented because they answer "is it the lighting or the rest?" in one run):
`PORT_GX3D_NOLIGHT=1` turns lighting off in every channel (the surface shows texture times material), `=2` forces
`GX_AF_NONE` (no spot or distance attenuation), `=3` forces `GX_DF_NONE` (no N.L). With `=1` the title already showed the
three monsters and with `=2` and `=3` it showed none: black material, not a missing light.

`PORT_SEED=<n>` (and `PORT_SEED_FRAME=<frame>`, default 1300) sets HSD's random state at that frame and prints the demo's
mission, time of day and arena at frame + 450: the idle title picks its battle demo at random, so a seed makes a run
repeatable and different seeds show different arenas (the loop used for the comparison below).

## Comparison with Dolphin: how it was done

The installed Dolphin (`F:/Emulation/Emulators/Dolphin/Dolphin.exe`, 2609, Direct3D 11) run with its own user directory
(`-u <scratch>`, nothing of the user's configuration, saves or save state touched; the scratch directory is
`<home>/AppData/Local/Temp/ps/dolphin_user`) and the options `-b -e <iso>`. Its `Dolphin.ini` has `[Movie] DumpFrames = True`,
`DumpFramesSilent = True` and its `GFX.ini` `DumpFramesAsImages = True`, `InternalResolution = 1`, `FrameDumpsResolutionType = 2`
(raw internal resolution, 640x480, the same framing as the PC window; the first runs used 0, the window size, which squeezes the
image to 584x480), no vsync, audio off. With these Dolphin writes every presented frame as `Dump/Frames/framedump_N.png` (they
pile up at about 300 KB each, so a small watcher that keeps one in 120 and deletes the rest ran beside it). The idle title needs
no input: it shows the title and, after the intro cycle, the battle demo, so the title models and the battle demo can be compared
with no controller. The PC side is the same scene from `yugioh_fk.exe --shot-dir <dir> --shot <frames>`; contact sheets
(`PIL`) put the two side by side. All images are game content and stay outside the repository.

The demo picks its mission (arena) and time of day with `HSD_Rand`, so the frame numbers do not correspond and a Dolphin run shows
other arenas than a PC run at the same moment. `PORT_SEED` makes the PC side repeatable; `seeds` 1 to 200 cover every one of the 30
combinations (10 arenas by 3 times of day, printed as `demo: mission m, time of day t, arena a`; time 0 is day, 1 dusk, 2 night), and
the matching of an arena and time of day with what Dolphin showed is by eye.

What did not work, for the next person: scripted input for Dolphin. The Windows session was locked while this ran (`LockApp` was the
foreground window), so `SendInput` key events cannot reach Dolphin; Dolphin's `-m movie.dtm` with a hand-made header crashed at
start (access violation) with `bSaveConfig = 0` and started silently without effect (no input reached the game) with
`bSaveConfig = 1`; the user's save state did not load with `-s`. So only scenes that need no input can be compared.

## Results

Screenshots (all outside the repository, under `<home>/AppData/Local/Temp/ps/`):

| Scene | PC | Dolphin | Result |
|---|---|---|---|
| Title (models, logo, lighting) | `fbkj_report/cmp_title.png` (left Dolphin `dolphin_ref/raw/f1920.png`, right PC `fbkj_shots/final_title/frame_00420.png`) | same | the same picture: gold god monster, grey Obelisk behind the castle, red monster, black fade; only the logo animation phase differs |
| Battle demo, arena 5, day (rock wall, hill above the clouds), seed 105 | `fbkj_report/cmp_arena5_day.png` (bottom row; `fbkj_shots/final_demo5/`) | top row (`dolphin_ref/raw/`) | the same arena, terrain texture and tint, sky, haze towards the horizon, shadows, monster shading; sampled terrain colour (104, 91, 72) against (92, 84, 69) at different camera positions |
| Battle demo, arena 2, day (beach), seeds 17 and 28 | `fbkj_report/cmp_beach.png` (rows 2 and 3; `fbkj_shots/b17`, `b28`) | top row (`dolphin_ref/raw2/`) | the same: turquoise translucent water, dark sea at the horizon, dunes, sky; sky (146 to 195, 178 to 213, 172 to 227) against (132 to 174, 184 to 208, 214 to 225) |
| Other demo arenas and times of day (castle, hall, town, forest, desert, night, 30 combinations) | `fbkj_shots/seed1..64/frame_01700.png` | not shown by Dolphin in the runs made | lit and complete, plausible colours (dusk orange, night blue); not compared |
| Team Make Up previews | `fbkj_report/pc_teammakeup.png` | not available | white and silver dragons; the selected one pulses yellow: `fn_800C6D3C` blends an additive colour (0x80, 0x80, 0) scaled by a pulse into the selected monster's model (`fn_8009590C(slot, 1, &col)`), the pale yellow-green dragon is that effect, not a lighting fault |
| Story map ground | `fbkj_report/pc_story.png` (frames 8300 to 9100) | not available | grass ground, castle, road, lit; lights and fog come from the converted stage table |
| First battle (forest clearing) | `fbkj_report/pc_story.png` (frames 9400 to 11000) | not available | arena, monsters, shadows, HUD |

## Not verified

* The Team Make Up previews, the story map's 3D and the first battle were not compared with Dolphin (no input source for
  Dolphin, see above); they use the same material, channel and light code as the title and the battle demo, which do match.
* Effects of skills and hits: the effect modules are stubs, so a skill that darkens the arena (the arena and the monsters are
  blended to a dark colour by `effect.c`) leaves a dark frame with nothing drawn on it for a short while (seen in the first
  battle, once in a 14,000-frame run, and in demos: a dark frame range per skill). That is the missing effect, not the lighting.
* Specular lighting (`RENDER_SPECULAR`, the second colour channel) is set up and drawn but no side by side showed a
  specular highlight to judge.
* Shadow maps (battle) and the EFB copy textures they use draw; their softness and bias were not compared.
* Night and dusk arenas were not shown by Dolphin in the runs made (its first two demos were both day), so only the day
  lighting is compared; the night and dusk records of the tables converted the same way and read back sane (selftest) and look
  plausible.
* `GXSetChanCtrl` with more than four lights (`lightState >> 4`), the per-pixel lighting of Aurora (disabled in the build)
  and spot function `GX_SP_RING*` were not exercised by any scene seen.
* `--debug-models` still shows none of its models in the title's camera.
* **The map scene after START BATTLE can draw with its sun light missing, depending on the build** (2026-10-09, found by comparing the 30 Hz path
  of two builds): ground black and untextured, buildings flat brown, for a few hundred ticks until the next menu. The same sources show it or not
  according to code layout (an unused function flips it). It is a game-side difference in the light list (the second `HSD_LObjSetupInit` of a frame
  lacks the sun), not a TEV or Aurora problem. Details, the experiments that ruled things out and next steps: `frame-rate.md`, "State and open points", item 1.
  It may account for some of the dark 3D pictures of the earlier lighting reports.
