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

Fix, port side, no Aurora change: `src/gx_chan.c` keeps a shadow of the four registers and always hands Aurora the
complete merged colour on `GX_COLOR0A0` / `GX_COLOR1A1`, for which both of Aurora's code paths agree. The shim
`include/dolphin/gx.h` redirects `GXSetChanMatColor` and `GXSetChanAmbColor` to `port_GXSetChanMatColor` /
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
recovered layout (the heading below describes the state before the fix), so `decomp/src/game/card_tables.c` defines them as `const u32 name[]` holding the console's big-endian words
as numbers. The game reads them through overlay structs (`ModelPlacement`, `ArenaEnv`/`ArenaLight` in battle.c,
`StageRec` in map.c, `ArenaDef` in model.h): u8, u16, s16, u32 and f32 members at their byte offsets. On a
little-endian host the bytes of every word are reversed, so:

* every `ModelPlacement.flags_e/flags_f` (visibility, render flags) read the wrong byte, and the arena scenery and the
  map ground (`StageDef.place`) were never shown (the models were loaded, nothing drew them);
* the lights read garbage: type nibble, colour (the green `9b ff 2b` of the old battle demo), positions of 1e9, fog
  type and range;
* the camera paths and masks of the arena (`cam_pos_*`, `cursor_mask*`, `cam_max`) were wrong.

Fix (decomp side, replaces the first port-side workaround of `static_tables.c` and `card_data_host.c`, now deleted): the
tables are typed C data. `decomp/include/game/scene_def.h` has the layouts (`ModelPlacement` with `u32 joint_mask[3]`,
`SceneLight` 0x38, `SceneEnv` 0x1D0, `StageDef` 0x7A0, `ArenaDef` 0x990, `BlankStageDef` 0x750 and `StageTable`), and
`decomp/src/game/card_tables.c` defines `ArenaDef arena_defs[20]` and `StageTable stage_table` with initialisers generated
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

`src/port_selftest_tables.c` (`--selftest`) checks the 20 arenas and 27 stages for plausibility (model ids, light
types, finite positions, fog ranges, camera paths), the console's flag bytes (arena 0, placement 0: `2B C0` at offsets 0xE
and 0xF), a light and a model id from the literals, and that the stage table is one object of 0xE3D0 bytes ending in three
empty records. `PORT_TRACE_TABLES=1 yugioh_fk.exe --disc <iso> --selftest` prints every placement and light (arena 0, for
instance: an ambient light, a directional light at (1000, 2000, -500) and a point light, three stories with their fog colours
and ranges).

A grep of every initialised scalar array in `decomp/src/game` (not a proof) for the same pattern, a table that a reader casts to a
struct: the model offset tables of model.c (`u32[21]`), `gxstate.c`, `asset_path.c`, `thp.c` and the event tables are read at the
type they are declared with; `card_tables.c`'s other tables are typed structs (`MonsterDef`, `SkillDef`...) whose initialisers give
the right host layout. These two were the only u32 blobs read through overlays that the grep found; the placeholder data sweep of
the decomp side should look for more.

### 3. `tev.c` compares and copies `GXColor` through `u32` masks (stale red in the channel cache)

`CompareRGB` and `CopyRGB` in `decomp/src/sysdolphin/baselib/tev.c` view a `GXColor` as a `u32` (0xRRGGBBAA on the console) and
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
record type `CamLightSave` (`decomp/include/game/camera.h`) was `u8 data[0x5C]; u8 type; u8 pad[3]`, the console's 0x60 bytes. On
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
`src/port_selftest_lights.c` (`--selftest`) checks the offsets against `GameLight` at compile time and runs the event's
push, light swap and pop on the map's light set (ambient, sun, point): before the fix 2 of its 4 checks fail (ambient and
point light), after it all pass.

Verified: the build of main (low byte 0) and the shifted build (low byte 0x50) draw ticks 7000, 7500 and 8100 pixel-identical
with the fix; the map under the event dialog is lit with ambient, sun and point light (`fbkr_shots/fix/frame_07501.png`,
outside the repository). The 30 Hz story run (21 ticks from 150 to 11800, `--battle 9500`) is pixel-identical to main except
the ticks with an event dialog over the map (7100 to 7900, 9100). Not compared with Dolphin (the scene needs input); the fix
follows the console's semantics (all three map lights survive the pop, which is what the console's 0x60 byte copy does).
No other game struct copies a pointer-bearing struct into a byte blob (grep of `*(Type*) ptr` copies and `u8 x[0x..]`
members in `decomp/include/game`).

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

### 6. The shadow map is taller than the PC's EFB (long shadow streaks, shadows displaced) (2026-10-30, lane SHADOW; release checklist D5)

**Symptom.** In mission 1's first battle, with the same pose on both sides, the PC drew three thin shadow lines and a wedge from
the marshal to the screen edge that the console does not draw ("Mission 1 against the console", item 5, the old "long wedge" of
2026-10-14); the wolf had a thin line to the left edge. In the night castle pair of the title's battle demo the floor shadows
differed at their edges by a few pixels, and the streaks were there too (from the monsters at the back to the top right).

**Cause.** The battle's shadow map is 512x512 (`light_shadow_create_default`): HSD's pass sets the viewport and scissor
`0 0 512 512`, then the inner scissor `2 2 508 508`, and copies `0 0 512 512` (`GX_CTF_R4`, clear) (`decomp/docs/game-engine.md` 2.5).
The console's EFB has up to 528 rows, so the pass fits. Aurora's EFB is the window's 640x480 frame (in the game's logical units):
- the scissors and the copy rectangle are clamped to the frame (`map_logical_scissor`), so the bottom 32 rows of the map are
  never drawn;
- the copy then scales the 512x480 rectangle it has over the 512x512 texture (`resolve_pass_into`: `scale = rect / source size`).

So the texture held the map stretched by 512/480 downwards: a caster drawn at map row y appeared at row 1.067 y, up to 34 rows
(6.7 %) off at the bottom. Its bottom row was EFB row 479, inside the inner scissor, so where a caster crossed it the map's edge
was dark. The shadow texture clamps to its edge (`makeShadowTObj`: `wrap_s = wrap_t = GX_CLAMP`), and every receiver point beyond
that edge samples it, so each dark edge pixel became a line from the caster to the end of the floor.

**Evidence.**
- With the pass drawn into a 512x512 framebuffer of its own (the fix below), the streaks are gone at every frame of the battle
  range and in the night castle demo, and nothing else in the picture changes. Only shadow pixels differ: mission 1's map frames
  9700 and 10500 and battle frame 11141 are identical with the fix on and off.
- The shadows now line up with the console. A dark-pixel mask of the floor (rows 240-390), PC shot against the Dolphin dump at the
  best offset (the console's battle runs 26 to 40 frames later), over frames 11149-11197: IoU 0.40-0.53 before, 0.67-0.80 after.
  At frame 11165 / dump 11193 the best shift between the masks is (0, 0); the rest is the monsters' animation phase.
- The maps themselves. Console: Dolphin's EFB copy dumps (`DumpEFBTarget` in the scratch user dir's `GFX.ini`, one 512x512 I4
  copy a frame, matched to the frame dumps by time). The console's map (dump 11193) has no dark pixel in its border rows and
  columns. PC: the fixed build drew its last shadow copy over the frame (an uncommitted overlay experiment); its map has the same
  scale and layout as the console's and a clean border. Squeezing its top 480 rows into 512, as the old copy did, puts 28 dark
  pixels into the bottom row (the marshal's cape), the streaks' source.
- The night castle pair of the title's demo (PC frame 2735, Dolphin dump 2844, steered as in RR1): mean difference to the console
  1.64 before, 1.38 after. In the floor rows (200-480) it is 1.84 before and 1.42 after, and 3,380 pixels differing by more than 24
  drop to 2,621. The long shadow from the back monsters to the parapet is gone, and the shadows' outlines in the difference picture
  shrink to the animation phase.

**Fix (port, `port_gx_copy.c`, `port_display_gx.c`).** The shim sends `GXSetTexCopySrc` to `port_GXSetTexCopySrc`. A copy source
that reaches below row 480 or right of column 640 cannot come from the PC's EFB. HSD's shadow pass sets its source before it draws
(`HSD_ShadowInit`), so such a source opens an offscreen framebuffer of the source's extent (Aurora's `GXCreateFrameBuffer`, 512x512),
and the copy that clears it (`HSD_ShadowEndRender`'s `GXCopyTex(..., GX_TRUE)`) closes it again (`GXRestoreFrameBuffer`). Aurora maps
logical units 1:1 in an offscreen framebuffer, so the pass is drawn and copied exactly as on the console, at any window size,
resolution or aspect.
- While the pass is open, the display layer maps its render scissors 1:1 and does not snap its viewports (cause 5: the snap is
  for the scaled EFB).
- The blur's copy without clear (`light_shadow_prepass`, off in normal play) stays inside the pass.
- A pass still open when the frame ends (a game that set such a source and never cleared it) is closed at `GXDrawDone` and logged
  once (Aurora aborts on an open pass at the end of a frame).
- `PORT_COPY_OFFSCREEN=0` turns the fix off for a comparison.
- The self test checks which sources need the offscreen pass (`port_selftest_gxcopy.c`).

Consequences:
- The shadow map is now always the console's 512x512. Before, at internal resolution 2x to 4x, it was rendered at that scale, still
  stretched. A sharper map than the console's would need an Aurora change: in an offscreen framebuffer, logical units are its
  pixels and the copy rectangle is not scaled.
- The pass has no multisampling (Aurora's offscreen passes are single-sampled), like the console's. It no longer clears the EFB's
  top left 512x480 at its copy; the scene pass that follows clears and fills the frame as before (the pictures above are identical
  outside the shadows).

Checked (shots before and after, fix off and on in the same build, `<scratch>/review/files/shadow/`: 01-02 and 07 the battle, 03 and 10
the night castle against the console, 04-06 and 08 other seeds and settings, 09 the shadow maps):
- mission 1's map and first battle (the slowfight tape, 640x480);
- the title's battle demo at seeds 15 (castle rooftop, night), 5, 2 and 1, 640x480;
- seed 15 at 1366x768 wide (a cause 5 size), at 1280x720 wide with internal resolution 4x and MSAA 8x (the owner's settings), and
  paced at `graphics.fps = 144` (frame generation; the 60 Hz display held it at two presents a tick, no crash, shots as at 30 fps).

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
`<dolphin/gx.h>` includes `include/port_gx3d.h` after Aurora's header; every traced function becomes a macro for a
static inline wrapper that logs and then calls the real function (`GXSetChanMatColor` and `GXSetChanAmbColor` go through
the port's merge first). `PORT_GX3D_TRACE` is defined for the decomp targets only and for C (not the sound driver's C++).
The cost when the variable is not set is a load and a branch per call. `src/gx3d_trace.c` prints; `port_loop.c`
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

## Mission 1 against the console (2026-10-30, lane CONSOLE34; release checklist D3, D4)

**How.** The same pad on both sides, frame by frame, from power-on: GLITCH2's `slowfight` tape ([glitchbot.md](glitchbot.md)), which
stays in step with the console through NEW GAME, the hub, START, the map entry, an order and mission 1's first battle (the same
`HSD_Rand` state on every frame up to 11,128, the frame before the battle). PC: `build/cw/worker_tools/console34/pcshots.py` replays the
tape on the review build (`<scratch>/review4`) at `--window 640x480 --aspect 4:3`, MSAA off, `graphics.fps=30`, and takes autoplay `SHOT`s
every 4 frames of the map (8392-11128) and every 2 of the battle (11129-12400). Console: `gb_dolphin.py --dump 1 --dump-range
8300-12400` (Dolphin's raw 640x480 frame dumps; dump N is game frame N, 0.04 mean difference on a still frame). Moments are paired by
state: a fade, a camera move or a menu opening, never a still picture (a still scene matches any offset). Sheets (game content, not in
the repository): `<scratch>/review/files/console34/sheet_d3.png` (map) and `sheet_d4.png` (battle), numbered crops beside them; all frames
in `<scratch>/work/console34/` (`runs/pc3/shots`, `dol/out_fine`).

| Moment (PC frame / console dump) | Mean abs diff (0-255) | Result |
|---|---|---|
| Map entry, loading mascot (8400 / 8400) | 0.04 | the same |
| Briefing dialogue over the map (8600) | 3.9 | the same after fix 1; the console's map fades in 62 frames later (below) |
| Map idle with its HUD: minimap, TIME LIMIT gauge, COMMAND / ICON MODE / CURSOR / CAMERA plates (9700 / 9700) | 4.2 | the same after fix 1; ruled lines see difference 3 |
| The base panel (JAKHUD, team slots, TEAM and COMMENT, cursor frame) (10000 / 10000) | 4.6 | the same after fixes 1 and 2; its ruled lines and cursor frame see difference 3 |
| The march, castle in view (10500 / 10500) | 7.6 | the 3D view is 10 px to the side: difference 4 |
| Contact dialogue (10900 / 10907) | 2.6 | the same |
| First battle: arena before the first command (11165 / 11193) | 5.6 | the same arena, lighting, fog, monsters and HUD; shadow streaks: difference 5 |
| Command menu (11201 / 11249) | 5.4 | the same menu and status plates |
| Attack and the hit's fire effect (11301 / 11344, 11381 / 11420) | 5.4, 6.7 | the same effect; animation phase and the battle's own rolls differ (the console's battle starts 28 frames later) |

**Differences and their causes.**

1. **PC bug, fixed: the window palette was byte-swapped** (every window, dialogue box, button plate and the minimap frame opaque pink on
   the PC, translucent lavender on the console; crops `01`-`03`). `ui_frame_set_palette` and `ui_font_set_palette` store RGB5A3 entries into
   the TPL's palette data with halfword stores; on the PC that data stays in the disc's big-endian order (user decision 2026-10-07), so
   `0x386C` (purple, alpha 3/7) landed as `0x6C38` (pink, alpha 6/7). Fix: `decomp/src/game/ui.c` under `TARGET_PC` stores and reads the
   entries as big-endian halfwords (`PAL_ENTRY`, the console expansion is the plain store; a guarded decomp edit, reported). The four
   `get` functions are converted too, so `unit_8009C110.c`'s save-and-restore of the entries still round-trips. Pixel check: the CAMERA
   plate (300,440) went from (194,60,128) to (131,110,132) against the console's (129,108,132).
2. **PC bug, fixed: the full-width HUD labels were missing** (TEAM and COMMENT on the base panel; crops `04`, `05`). The decomp's sources are
   UTF-8 and the console build passes them to the compiler as Shift-JIS (`sjiswrap`); the PC compiler kept the UTF-8 bytes, which the game's
   Shift-JIS text code cannot draw. `tools/gen_pc_sources.py` now writes every non-ASCII character inside a string literal of a
   generated unit as its Shift-JIS bytes (`\x82\x73...`). `map.c` has all 20 such literals of the PC-built game code (TEAM, COMMENT, ITEM,
   ABILITY, BATTLEARTS, BATTLE-P, LIFE-P, ACTION-P, PROPERTY, ON SALE, CLOSED, the gold suffix `Ｇ`, `／`); `card_tables.c` has two more but
   is not built for the PC (R1).
3. **Aurora bug, fixed by Aurora patch 0001 (2026-10-30, lane AURLINES): textured GX lines** (the panels' ruled double lines faint and dotted, the selection frame thin and hatched,
   the TEAM COMMAND highlight; crops `06`, `07`). The game draws them as 2-pixel GX lines whose texture crosses the line's width through
   the line texture offset (`decomp/docs/game-engine.md` 2.4). Aurora's line expansion (`lib/gx/shader.cpp`) adds the offset to t instead of s,
   and expands perpendicular to the line with the offset on the left of its direction, where GX (and Dolphin) expand along x or y only
   (wide lines up and down, tall lines left and right) and offset the lower or right side. Checked by an experiment in the review build's
   Aurora copy (`console34/aurora_lines_exp.py`: offset on s, axis-aligned, lower/right side): the ruled lines and the cursor frame became
   the console's pixel for pixel (frame 10000 rows 96-99 identical to a few units; mean difference 4.64 to 3.94), then the file was
   restored. **Fixed (AURLINES):** the pin now applies patches (`link-bringup.md` "Aurora pin"), and
   `cmake/aurora-patches/0001-gx-lines.patch` expands lines the way Dolphin's `GenerateLineOffset` does: the slope is compared in
   render pixels (`|dy| > |dx|`: left and right, otherwise, 45 degrees included, up and down), the odd vertex of each pair is the right
   or lower side and takes the line texture offset on s; points take their t offset on the lower row (Aurora had the upper one).
   Widths stay in EFB pixels times the smaller render/logical scale (a 2-pixel line is 8 pixels at 4x, as Dolphin draws it at a higher
   internal resolution; the line's texture spans its width, so a line kept at 2 render pixels would show only part of its cross
   profile), and the same in widescreen, where the HUD is squeezed and the smaller (vertical) scale keeps lines as thick as the
   4:3 picture's. Checked on the `slowfight` tape (re-recorded, 10,800 frames; Dolphin dumps 8400-10800): the ruled lines and the
   selection frame (frame 10020: mean difference in the ruled-line rows 24.6 before, 7.9 after, the rest the map's dither behind the
   translucent panel; pixel columns equal to a few units), the TEAM COMMAND highlight (9960 against the console's 9994: 16.5 to 7.4,
   the frame's own animation phase), and the route line ("Where should the team go?", 10080: hatched stripes before, the console's
   round dots after) are the console's; the untextured 3D base ring (10500) now has the console's axis-aligned widening. Also
   checked at 2x (1280x960 window), at 4x and in widescreen (`--aspect wide`, 1280x720). Effect modules: a temporary count of line
   and point draws in Aurora over the whole effect gallery (battle demo seed 5, all 233 modules) found line strips only, from b073,
   b084, b092, b098, b105, b120, b146, b171, z047, z175 and the demo battle's own attacks, no `GX_LINES` and no points (handbook 2.4
   names the library bodies). Their gallery shots before and after the patch are the same, apart from the rocket sparks of b120 and
   z175 (wide strips whose texture crosses the line through the offset): before the patch nearly invisible, now solid
   parallelograms, which is what the axis-aligned widening gives short diagonal segments (Dolphin's rule). Compared with the
   console on 2026-10-30 (lane CONSOLEFX, [effects.md](effects.md) "Rocket sparks and b161's blur against the console"): with the
   patch the sparks are the console's short orange-yellow dashes (median width 2.29 against 2.28 pixels for z175, 2.56 against
   2.42 for b120); before it b120's were nearly invisible. The toolkit's model-viewer grid (`GX_LINES`, width 6, untextured) looks the same.
   Crops: `<scratch>/review/files/aurlines/`.
   One small difference stays: the minimap's route line steps down a row halfway on the console and not on the PC, before and after
   the patch. It is not the pixel centre (checked 2026-10-30, lane PIXCENTER, "Pixel centres against the console" below: patch 0002
   leaves it as it was): the line's two ends are whole radar pixels plus half the sprite size (`(f32)(int)(hw + x / inv) + w / 2`,
   `map_radar_update`), so a step halfway means the console's ends are one row apart and the PC's are not: the game's state, not the
   rasterizer. The far end is the order's target, the map pointer's position when A was pressed (`target = pointer.dest =
   pointer.pos`, no snap to the base), and the PC's pointer stops a little to the side of the console's (item 4, the stick clamp); a
   target that differs by a fraction of a radar pixel crosses a whole row after the `(int)`. **Confirmed 2026-10-31 (STICKCLAMP):** with
   the SDK's clamp for the tape (item 4) the PC's route line steps from row 71 to row 70 at the console's column (x 78 at frame 10300,
   x 80 at 10500, minimap crop 45,58-105,82, the same rows as Dolphin's dumps column for column); with Aurora's clamp it stays on row 71.
4. **Aurora difference, fixed for injected input 2026-10-31 (lane STICKCLAMP, owner's choice): the stick clamp** (the march's 3D view
   10 px off; crop `09`). Aurora's `PADClamp` (`lib/dolphin/pad/pad.cpp` `ClampStick`) rescales the stick by `max / (127 - min)` before
   the SDK's octagon clamp; the SDK's (and the decomp's `PadClamp.c`) does not. For the same raw input the clamped value differed by one
   on some diagonals (`LX=127 LY=83`, 106,69 after HSD's radial clamp: PC 49,28, console 48,28) and by much more on a part push
   (`LX=64`: PC 31, console 49). The map pointer moves `0.3 * stick` a frame and the camera scrolls by the pointer's overshoot at the
   screen edge, so the camera came to rest 7.7 world units (835.48 against 843.18) to the side. Now scripts, autoplay and the glitch
   bot's tapes go through the SDK's own clamp and real devices keep Aurora's ([input.md](input.md) "The stick clamp"). Checked against
   Dolphin with the `slowfight` tape (`build/cw/worker_tools/stickclamp/`, CONSOLE34's `gb_dolphin_stk.py`, `_cam.py`, `_ptr.py` and the
   autoplay's `PORT_AUTOPLAY_PRECISE=1` fields): the clamped stick is the console's on all 79 stick frames (12 differed with Aurora's
   clamp), the camera comes to rest at 843.17 (console 843.18; Aurora's clamp 835.48), and over the 2,099 map frames the camera focus
   and the pointer stay within 0.004 units of the console's (a few float ulps from single roundings: the PC does not fuse multiply-adds as
   the console's `fmadds` does). A tape re-recorded with the new clamp (14,140 frames, the driver steers on the state) is the same: 80
   stick frames equal (15 differ with Aurora's), camera at rest 840.89 on both (Aurora's clamp 835.08).
5. **PC bug, fixed (2026-10-30, lane SHADOW: cause 6 above, the shadow map taller than the PC's EFB): long shadow streaks in the battle** (crop `08`). At the same moment (PC 11165-11193, console +28) the PC
   draws three thin parallel shadow lines and a wedge from the marshal to the right edge of the screen; the console draws only the body
   shadows. This is the "long wedge" of "Not verified" below (2026-10-14), now confirmed with the same pose on both. The shadow pass
   (`PORT_TRACE_GX3D`, frame 11180) fills the 512x512 map white with a quad under the full scissor, draws the casters under the scissor
   `2 2 508 508` and copies with clear; the streaks run to the screen edge as an edge-clamped texture does, so the suspect is the map's
   border holding caster pixels (the inner scissor not applied on the PC, or the receivers' texture coordinates). Next: dump the shadow
   copy on both (Dolphin `DumpEFBTarget`; the PC's resolved texture) at that frame. (Done by lane SHADOW: the inner scissor is applied;
   the bottom 32 rows of the map were missing and the copy stretched the rest.)
6. **The console's own behaviour: disc time at the map entry** (crop `10`). The loading mascot stays until frame 8480 on the console
   (8420 on the PC) and the map fades in 62 frames later (8520 against 8460), while the script, the RNG and the presses stay on the same
   frames. The battle's start is 28 frames later on the console (GLITCH2), and its command menu opens later still (PC 11201 matches dump
   11249), so the battle's rolls and animation phases differ from there.
7. **Noise:** texture filtering of the portraits (single pixels), the terrain's grain, the monsters' animation phase.

The same tape and fixes were not run at other window sizes or with `display.aspect = wide` against the console (the console has only
4:3).

## Pixel centres against the console (2026-10-30, lane PIXCENTER; Aurora patch 0002, release checklist D8)

**What the console does.** With anti-aliasing off (this game: `GXNtsc480IntDf`, `aa` 0, every sample-pattern entry 6) the GameCube's
rasterizer samples each pixel at about 7/12 of its width and height, not at 1/2: Dolphin's hardware test (hwtests `gxtest`, the
pixel-centre loop: a primitive edge covers pixel 0 up to x = 0.583328, a viewport 2e-5 wide catches the sample between 0.583298 and
0.583328) and Dolphin PR #306 (2014), whose authors read it as the 7th of a 12 x 12 sub-sample grid. Only x was measured on hardware;
y is the same by Dolphin's model (the render mode gives one sample position for both axes). Dolphin compensates in its vertex shader:
`pixel_center_correction = 7/12 - 1/2` of a render pixel (`VideoCommon/VertexShaderManager.cpp`; `VertexShaderGen.cpp` subtracts it
from the clip position times w), so a 0.5-centred GPU covers and interpolates (texture coordinates, colours) as the console does.
How sure: high for the x offset at native resolution (a hardware test, and the 1x numbers below agree to the hundredth of a pixel);
y and the exact value (7/12 against 0.58331) rest on Dolphin's reading. The viewport: `GXSetViewport` puts the origin at `342 + left
+ wd / 2` (Aurora's own SDK uses 340 on both sides, the same picture); HSD's camera calls `GXSetViewportJitter(..., VIGetNextField())`
only when the render mode has field rendering, which this game's has not, so no half-line jitter on either side (the port's
`VIGetNextField` returns 0 and is never reached; the toolkit's model viewer returns 1 for its own camera). Not modelled by Dolphin's
default settings and not by the port: the console's display copy filters vertically (`vi_status.vf = GX_TRUE`, the render mode's
deflicker taps 8, 8, 10, 12, 10, 8, 8); Dolphin's dumps here show unfiltered edges (its "disable copy filter" default), and so the
comparison below is against Dolphin, not the TV picture.

**What Aurora did.** It maps the GX viewport to the render target's pixels (`xf_load_viewport`, `map_logical_viewport`) and lets
WebGPU sample at pixel centres (0.5): every primitive and every texture lookup sat 1/12 pixel right of and below the console's.
Measured before the patch: the PC picture is +0.05 to +0.11 px right and down of Dolphin's by phase correlation (map HUD, battle).

**Patch 0002** (`cmake/aurora-patches/0002-gx-pixel-center.patch`, after 0001's line and point expansion in `lib/gx/shader.cpp`):
`out.pos.xy += (-1, +1) * (2/12) / render_viewport_size * w`, 1/12 of a render pixel up and left, Dolphin's scaling (its default,
vertex rounding off). A variant at 1/12 of a game pixel (1/6 render pixel at 2x) was measured too: the same at 1x, no better at 2x
and 4x, and at 6x and above it would move pixel-aligned edges by half a render pixel, so not kept.

**Numbers** (the `slowfight` tape re-recorded to 13,921 frames; PC shots at 640x480 4:3, MSAA off, warm pipeline cache; Dolphin 1x
dumps of the same frames: 8400-10800 from AURLINES' run, 10780-12600 new. Each PC shot is paired with its closest dump in a window
(map -3..+3, battle -5..+60, the console's battle runs 28-48 frames later), each variant on its own; "static" keeps a region only where
the console's dumps n-2..n+2 are the same within 0.5, so the PC's shot timing cannot count. Mean absolute difference 0-255, share of
pixels within 6 in every channel, residual shift x/y in pixels):

| Scene, region | Pairs | Without 0002 | With 0002 |
|---|---|---|---|
| Map, whole picture (117 shots, pairing chosen on the unpatched run) | 117 | 5.16, 69.5 %, +0.05/+0.05 | 4.21, 76.1 %, 0.00/-0.01 |
| Map, minimap (static) | 72 | 3.95, 84.6 % | 2.12, 91.6 % |
| Map, TIME LIMIT gauge (static) | 88 | 3.43, 77.9 % | 2.00, 88.3 % |
| Map, CURSOR / CAMERA plates (static) | 100 | 3.05, 85.2 % | 1.56, 91.8 % |
| Map, prompt window and its text (static) | 38-40 | 4.27, 71.4 % | 1.14, 98.5 % |
| Map, 3D view centre (static) | 32 | 7.62, 44.2 % | 7.43, 45.6 % |
| Battle, whole picture | 144 | 7.33, 68.8 %, +0.10/+0.07 | 5.80, 77.4 %, 0.00/+0.01 |
| Battle, arena (ground, monsters, shadows) | 144 | 8.53, 64.0 % | 6.50, 76.4 % |
| Battle, status plates (static) | 101 | 3.50, 87.6 % | 2.09, 94.3 % |
| Battle, the enemy's plate (static) | 56 | 12.84, 53.3 % | 10.64, 63.4 % |

Most of the gain is texture sampling: a sprite drawn texel for texel is sampled 1/12 texel into the next texel on the console, which
the patch reproduces. The minimap's route-line step is not a pixel-centre effect (item 3 above). Higher resolutions: 2x (1280x960
window), 4x (`graphics.resolution=4x`, area filter, 1280x960) and widescreen (1280x720, `--aspect wide`), same frames with and
without: gradient energy of the HUD regions 0.996-1.007 of the unpatched (no blur), no seam or gap in the panels' nine-patch frames,
plates or minimap (crops), mean difference 0.3-1.6 at 2x and 4x; scaled down to 640x480 both are the same distance from the console
(within 0.1). Screen copies: b161's blur in the battle demo (seed 13, its copy drawn back over the screen every frame) is the same
picture, 1/12 px up and left (0.04-0.07 px measured), with no drift building over the 100 ticks shot; the shadow pass (an offscreen
512x512 target since SHADOW) gets the same shift in its own pixels, as on the console; the table's battle arena row includes the
shadows (residual shift 0.00). The
toolkit's model viewer (grid of `GX_LINES`, monster 0x1C) differs by 0.18 mean, the grid lines 1/12 px over. Self test 1,811 PASS, 0
failures. Crops: `<scratch>/review/files/pixcenter/`; scripts: `build/cw/worker_tools/pixcenter/`.

## Not verified

* (2026-10-30: the story map and the first battle are compared now, "Mission 1 against the console" above; the Team Make Up previews are still not.) The Team Make Up previews, the story map's 3D and the first battle were not compared with Dolphin (no input source for
  Dolphin, see above); they use the same material, channel and light code as the title and the battle demo, which do match.
* (2026-10-29: the effect modules all run their C now, so the item below is of its date. Arena 6 by night, the castle rooftop, was
  compared with Dolphin on 2026-10-29 and matches: `release-checklist.md` D2.)
* Effects of skills and hits: the effect modules are stubs, so a skill that darkens the arena (the arena and the monsters are
  blended to a dark colour by `battle.c`) leaves a dark frame with nothing drawn on it for a short while (seen in the first
  battle, once in a 14,000-frame run, and in demos: a dark frame range per skill). That is the missing effect, not the lighting.
* Specular lighting (`RENDER_SPECULAR`, the second colour channel) is set up and drawn but no side by side showed a
  specular highlight to judge.
* Shadow maps (battle) and the EFB copy textures they use draw; their softness and bias were not compared. (2026-10-30: their
  placement and edges are compared now, cause 6; the console's own map was dumped, cause 6 "Evidence".)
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
  (2026-10-30: it was a PC bug, cause 6, the shadow map taller than the PC's EFB.)
