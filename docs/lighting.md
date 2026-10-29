# 3D lighting, colour and the missing ground (2026-10-08)

State: the title models, the Team Make Up previews, the battle demo (every arena and time of day that the demo
picks), the story map's ground and the first battle draw lit, in colour, with their arenas, and look like Dolphin's
output where a side by side was possible ("Comparison with Dolphin"). Before, every 3D surface was black or a
dim tint and the arena and map ground were missing. There were three independent causes, none of them in Aurora's
lighting shader; a fourth (2026-10-10), the camera stack's light save on 64-bit, darkened the map under event dialogs.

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
as numbers. The game reads them through overlay structs (`ModelPlacement`, `ArenaEnv`/`ArenaLight` in battle.c,
`StageRec` in map.c, `ArenaDef` in model.h): u8, u16, s16, u32 and f32 members at their byte offsets. On a
little-endian host the bytes of every word are reversed, so:

* every `ModelPlacement.flags_e/flags_f` (visibility, render flags) read the wrong byte, and the arena scenery and the
  map ground (`StageDef.place`) were never shown (the models were loaded, nothing drew them);
* the lights read garbage: type nibble, colour (the green `9b ff 2b` of the old battle demo), positions of 1e9, fog
  type and range;
* the camera paths and masks of the arena (`cam_pos_*`, `cursor_mask*`, `cam_max`) were wrong.

Fix (decomp side, replaces the first port-side workaround of `static_tables.c` and `card_data_host.c`, now deleted): the
tables are typed C data. `include/game/scene_def.h` has the layouts (`ModelPlacement` with `u32 joint_mask[3]`,
`SceneLight` 0x38, `SceneEnv` 0x1D0, `StageDef` 0x7A0, `ArenaDef` 0x990, `BlankStageDef` 0x750 and `StageTable`), and
`src/game/card_tables.c` defines `ArenaDef arena_defs[20]` and `StageTable stage_table` with initialisers generated
from the original bytes, so the host's own compiler lays the fields out in its byte order and `main.dol` is
byte-identical (`data_check.py` clean). `battle.c`, `map.c`, `unit_8009C110.c` and `model.c` read them through
the same types (the private `ArenaEnv`/`StageRec_b0b4` overlays are gone); `arena_def_get` and `stage_def_get` return
`const ArenaDef*` and `const StageDef*`. The light descriptions keep their six words as `u32 desc[6]` (the three light
description types overlap, and C89 initialisers cannot select a union member); the readers cast the address as before.

What the stage table holds: 27 stage records (27 * 0x7A0 bytes, ids 0 to 26, model ids 5000 + 100 * id + n) and, up to the
monster table, 5,616 bytes (0x15F0) that are three identical records of 0x750 bytes: 20 placements of 0x18 bytes
(`MODEL_ID_NONE`, flags 7, -1, -1) and three empty environments. They are the same shape as a stage with a shorter
placement, nothing reads them, and `stage_def_get`'s bound of 30 is loose (ids 27 to 29 land inside this block at offsets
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
the decomp side should look for more.

### 3. `tev.c` compares and copies `GXColor` through `u32` masks (stale red in the channel cache)

`CompareRGB` and `CopyRGB` in `src/sysdolphin/baselib/tev.c` view a `GXColor` as a `u32` (0xRRGGBBAA on the console) and
mask `0xFFFFFF00`. On a little-endian host the same mask selects g, b and a: a change of the red component alone was
not seen by the channel cache (`HSD_SetupChannel`) and `CopyRGB` kept the old red. Not the cause of the black surfaces,
but it would have shown up as wrong tints for materials that differ only in red. Fixed in the decomp source under
`#ifdef TARGET_PC` (compare and copy by component); the GameCube branch is the original text (`strip_check.py`: identical;
`ninja` prints `main.dol: OK` with the original SHA-1; all 2,813 per-function `fuzzy_match_percent` values and the unit measures
are identical to a build of the same HEAD without the edit; `equiv_check.py --no-detail`: 243 OK, 52 NOTE, 5 WARN, the same five).

No other colour word in the 3D path is kept in a `u32`: the 2D layer's `u32 color` parameters (HUD, `gfx_cmd_color_update_record`...) are
packed 0xRRGGBBAA words that the 2D prims copy as words (those draw correctly), and every 3D colour (`HSD_LightDesc.color`,
the material, `HSD_TExpCnst` of `model_mobj1_make_texp`, the constants of `HSD_TExpSetReg`, fog) is a `GXColor`.

### 4. The camera stack saved the lights as a console-sized byte blob (map lights lost under event dialogs, by link layout) (2026-10-10)

Symptom (`frame-rate.md`, open point 1 of 2026-10-09): in the story map scene while an event dialog is up (story script ticks
about 7094 to 7900, again at about 9100 for "Is it an ambush?!"), one build drew the ground black and untextured and the
buildings flat brown, and another build of the same sources drew them lit but too dark. Which one a build showed depended on
code and data layout; an unused function flipped it.

Cause: the event script player draws its models between a camera push and pop (`evt_draw_3d` in `event.c`, every frame
while an event runs): `cam_push` (camera.c) saves the eight light slots, the event replaces the light set (slot 3 and up),
and `cam_pop` restores each slot with `light_restore(i, &save->lights[i])`, which reads the record as a `GameLight*`. The
record type `CamLightSave` (`include/game/camera.h`) was `u8 data[0x5C]; u8 type; u8 pad[3]`, the console's 0x60 bytes. On
64-bit `GameLight` holds pointers (`HSD_LightDesc`, two `HSD_WObjDesc`) and is 0xA0 bytes with `type` at 0x88, so the save
copied only the first 0x60 bytes and the restore read every field past them, `type` among them, from the next record: slot
i's `type` was byte 0x28 of slot i+1's copy, the low byte of `desc.u`. So

* slot 0 (the map's ambient light) read the sun's `desc.u` (NULL for an infinite light), type 0: the ambient light was
  removed in every build (the "good" build's darker picture);
* slot 1 (the sun) read the low byte of `&g_lights[2].u` (slot 2 is a point light): an address in `.bss`. When that byte was
  0 the sun was removed too and only the point light lit the scene (the black ground); when it was 7 or more,
  `light_restore` returned without touching the slot and the sun survived. `g_lights` at `.data` offset 0x1C2850 in the
  build of main (`llvm-pdbutil dump -symbols`): 0x1C2850 + 0x1B0 = 0x1C2A00, low byte 0, the black ground; 0x48 bytes of
  padding in front of `g_lights` moved it to a low byte of 0x50 and reproduced the other picture;
* slot 2 and the slots past it read their parameters from the wrong place as well (the self test below sees the point
  light come back wrong).

Not the heap, the stack, timing or ASLR (the experiments of `frame-rate.md` were right to rule them out): the value read is
the address of a static array, fixed per link.

Fix (decomp side, guarded, GameCube text unchanged): under `#ifdef TARGET_PC` `CamLightSave` has `GameLight`'s members up to
`type` (`HSD_LightDesc desc; HSD_WObjDesc position, interest;` the parameter union, `u8 type`), so the save copies the same
fields as on the console (everything before `shadow`) and the restore reads them at the right offsets. camera.c is unchanged.
`port/src/port_selftest_lights.c` (`--selftest`) checks the offsets against `GameLight` at compile time and runs the event's
push, light swap and pop on the map's light set (ambient, sun, point): before the fix 2 of its 4 checks fail (ambient and
point light), after it all pass.

Verified: the build of main (low byte 0) and the shifted build (low byte 0x50) draw ticks 7000, 7500 and 8100 pixel-identical
with the fix; the map under the event dialog is lit with ambient, sun and point light (`fbkr_shots/fix/frame_07501.png`,
outside the repository). The 30 Hz story run (21 ticks from 150 to 11800, `--battle 9500`) is pixel-identical to main except
the ticks with an event dialog over the map (7100 to 7900, 9100). Not compared with Dolphin (the scene needs input); the fix
follows the console's semantics (all three map lights survive the pop, which is what the console's 0x60 byte copy does).
No other game struct copies a pointer-bearing struct into a byte blob (grep of `*(Type*) ptr` copies and `u8 x[0x..]`
members in `include/game`).

### 5. A sub-viewport with fractional edges leaves the shadow map's edge unrendered (battle scenery solid black at some sizes) (2026-10-11)

**Symptom (user report).** The battle demo on the castle rooftop at night (arena 6, time of day 2; `PORT_SEED=15` gives it): the near parapet and the stone floor lit and
textured, the walls, trees and towers beyond solid black against the starry sky. The user's settings: wide, internal resolution 4x, MSAA 8x, 144 fps. The first suspicion was the night
fog (the arena table's fog is near black: arena 6 night `(7,5,23)`, 0 to 5000), listed in `known-issues.md` as "unconfirmed".

**Fog is not the cause (conclusion: correct night fog, not the black).** `PORT_GX3D_NOFOG=1` (new, a restart switch like `PORT_GX3D_NOLIGHT`: every `GXSetFog` becomes `GX_FOG_NONE`) draws the same frames
with no fog, at the default settings and with the user's: the black scenery is the same with and without fog, and at the default settings (4:3, 1x, MSAA off) the same frames
show the trees, wall and tower dim but visible. The fog the game sets for that arena is `GXSetFog type 2 (linear) start 0 end 5000 near 0.1 far 16384, colour 07 05 17`
(`PORT_TRACE_GX3D=2600`); its effect at the walls' distance is a small blend towards a dark navy, which is what the picture shows at the default settings.
**Aurora's fog follows the GX formula** (checked on paper, `lib/dolphin/gx/GXPixel.cpp` `GXSetFog` and `lib/gx/shader.cpp`): for a perspective linear fog it computes
`a = far*near / ((far-near)*(end-start))`, `b = far/(far-near)`, `c = start/(end-start)` as the SDK does, and the shader's `fogBase = a / (b - z)`, `fogF = clamp(fogBase - c, 0, 1)`, `fogZ = fogF`
(`z` the window depth) is, with `z = b*(1 - near/d)` for an eye distance `d`, exactly `(d - start) / (end - start)`; for this arena (0 to 5000) a wall 1500 units away is blended 30 % towards
the fog colour (7, 5, 23), a tower at 3000 units 60 %. With the black strip fixed (below) the scenery shows, darkened that way.

**Bisect.** One setting at a time (seed 15, frames 2600 and 3000, `fixup/msaa_crash_fog/seed_sweep.py`): MSAA 8x alone fine, internal resolution 4x alone at 4:3 fine, wide alone at 1280x720 fine,
144 fps fine; **wide at a 16:9 framebuffer with internal resolution 1x, 2x or 4x broken, 3x fine** (framebuffers 853x480, 1706x960, 3413x1920 broken, 2560x1440 fine), and by window size
(wide, default resolution) 1366x768 broken, 1280x720, 1600x900 and 1920x1080 fine. The traced GX streams of a fine and a broken run are identical, so the difference is inside Aurora.
Dropping the shadow-map copy (the frame's first EFB copy, `GXSetTexCopySrc 0 0 512 512`, format 0x20, `fmt 32` in the trace) removed the black (and left banded garbage on the floor: the
shadow texture unwritten): the black is the **shadow texture** sampled by the receivers (walls, trees, towers: the shadow map is a 512x512 orthographic pass, `GXSetViewport 0 0 512 512`,
`GXSetScissor 0 0 512 512` then `2 2 508 508`, copied with `clear 1`), not lighting.

**Cause.** Aurora maps a logical viewport to the framebuffer by a float scale (`map_logical_viewport`, no rounding) but rounds scissors and EFB copy rectangles outwards
(`map_logical_scissor`). Where `512 * framebuffer width / 640` (or the height) is not a whole number (853: 682.4, 1366: 1092.8, 1706: 1364.8, 3413: 2730.4; the sizes that work give 1024,
2048, 1280, 1536, 800 exactly) the viewport ends inside a pixel while the scissor and the copy rectangle include it, so the last pixel column and row of the shadow map are never drawn
and keep what was in the EFB. That edge is what every receiver outside the map's frustum samples (clamp to edge), and it was in shadow: black.
(That a strip a pixel wide gives black scenery rests on the experiments above: exact sizes fine, fractional sizes broken, whole-pixel viewport fixes it, the copy removed shows it is the
texture; the texture itself was not dumped.)

**Fix (port, `port_display_gx.c`).** `port_GXSetViewport` widens every viewport that is not the full 640x480 frame to whole pixels of the current framebuffer before handing it to Aurora
(`port_display_snap_viewport`: left and top down, right and bottom up). A viewport already on pixel borders is unchanged, so the exact sizes (the default 4:3 window, 1280x720, 1920x1080)
produce the same pictures as before: pixel-identical at the default 4:3 window and at wide 1280x720 and 1920x1080, frames 300, 1500, 2300, 2500 and 2600 of the battle demo (seed 15, paced). At
the broken sizes the scenery is back (review sheets below). `PORT_VIEWPORT_SNAP=0` turns it off for a comparison. It applies to the model previews (Team Make Up) too, which are sub-viewports.
The upstream fix is the same rounding in `map_logical_viewport` (`fixup/msaa_crash_fog/aurora_viewport_snap.diff`, 25 lines, not applied).

Review sheets (game content, outside the repository): `<home>/AppData/Local/Temp/ps/fbkfix_review/`: `night_sweep1.png` and `night_a6_a7.png` (the night arenas), `a6_night_fog_onoff.png` (fog on and off at the default
settings: no difference), `a6_night_user_settings.png` (the user's settings, fog on and off: black both), `a6_night_bisect.png` and `a6_night_bisect2.png` (one setting at a time), `a6_scales.png`, `a6_windows.png`
(which sizes break), `a6_shadowcopy_exp.png` (shadow copy dropped), `a6_snap_fix.png` (before and after the fix at 1366x768 and 4x wide).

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
| Team Make Up previews | `fbkj_report/pc_teammakeup.png` | not available | white and silver dragons; the selected one pulses yellow: `cmenu_draw_3d` blends an additive colour (0x80, 0x80, 0) scaled by a pulse into the selected monster's model (`model_set_color_b(slot, 1, &col)`), the pale yellow-green dragon is that effect, not a lighting fault |
| Story map ground | `fbkj_report/pc_story.png` (frames 8300 to 9100) | not available | grass ground, castle, road, lit; lights and fog come from the converted stage table |
| First battle (forest clearing) | `fbkj_report/pc_story.png` (frames 9400 to 11000) | not available | arena, monsters, shadows, HUD |

## Not verified

* The Team Make Up previews, the story map's 3D and the first battle were not compared with Dolphin (no input source for
  Dolphin, see above); they use the same material, channel and light code as the title and the battle demo, which do match.
* (2026-10-29: the effect modules all run their C now, so the item below is of its date. Arena 6 by night, the castle rooftop, was
  compared with Dolphin on 2026-10-29 and matches: `release-checklist.md` D2.)
* Effects of skills and hits: the effect modules are stubs, so a skill that darkens the arena (the arena and the monsters are
  blended to a dark colour by `battle.c`) leaves a dark frame with nothing drawn on it for a short while (seen in the first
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
* Fixed 2026-10-10 (cause 4 above): the map scene under an event dialog drew without its sun (black ground) or without its ambient
  light (too dark), depending on the link layout. The earlier dark 3D of the title models and the Team Make Up previews was causes 1 to 3:
  the only caller of the camera push (`cam_push`) is the event script draw, the title and intro frames of the story run are
  pixel-identical before and after the fix, and the Team Make Up menu sets its own lights (`card_menu.c`) without the camera stack
  (not rerun on screen).
* Long thin low-sun shadows (2026-10-14, Dolphin against PC, arena 1 by day with the same monsters, steered with `[OnFrame]` patches of the demo's random choices; `effects.md` "Console comparison"): the console draws thin
  long shadow lines of staffs and spears as the PC does, and compact body shadows. One long wedge on PC (the purple mage at game frames 2490 and 2610) has no console picture at the same camera; probably the
  shadow camera's rectangle following the monsters' spread, the game's own. Dusk arena 5 matched earlier. Not a PC bug as far as compared.
