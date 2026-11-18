# 3D lighting, colour, shadows and the comparison with the console

The title models, the Team Make Up previews, the battle arenas at every time of day, the story map's ground and the battles draw lit, in
colour, with their arenas, and match Dolphin's output where a side by side was made ("Results", "Mission 1 against the console"). This
page lists the PC-only causes that once made 3D surfaces black, tinted or missing and how each is handled, the tools for tracing the 3D
state, how the console comparisons are made, and what the comparisons found. None of the causes was in Aurora's lighting shader.

## Causes and fixes

### 1. Aurora's `GXSetChanMatColor` and `GXSetChanAmbColor` overwrite the whole register (all lit surfaces black)

The SDK keeps one RGBA register per colour channel pair (XF 0x100A to 0x100D). A call with `GX_COLOR0` or `GX_COLOR1`
updates only the RGB part of it, a call with `GX_ALPHA0` or `GX_ALPHA1` only the alpha part, and only `GX_COLOR0A0` /
`GX_COLOR1A1` set all four components. HSD relies on that (`tev.c`, `HSD_SetupChannel`, called by
`HSD_SetupChannelMode` for every material): the diffuse channel is set with the material colour and then the alpha
channel is set with `{0, 0, 0, alpha}`. Aurora (`lib/dolphin/gx/GXLighting.cpp`) writes the whole packed colour of the call to the
register for either channel, so the second call turns the material black: lighting multiplies the material colour, so every lit surface
comes out black. `GXSetChanCtrl` is fine (the SDK writes separate registers for the colour and alpha halves, as Aurora does).

Fix, port side, no Aurora change: `src/gx_chan.c` keeps a shadow of the four registers and always hands Aurora the
complete merged colour on `GX_COLOR0A0` / `GX_COLOR1A1`, for which both of Aurora's code paths agree. The shim
`include/dolphin/gx.h` redirects `GXSetChanMatColor` and `GXSetChanAmbColor` to `port_GXSetChanMatColor` /
`port_GXSetChanAmbColor` for every decomp source. The same change belongs upstream: in Aurora's two functions (the `id`
is already `GX_COLOR0/1` or `GX_ALPHA0/1` there, `GX_COLOR0A0/1A1` recurse into both) the packed value written to
`__gx->matColor[n]` / `ambColor[n]` should be merged with the register's previous value, for example

    if (id == GX_COLOR0 || id == GX_COLOR1) packed = (packed & 0xFFFFFF00) | (__gx->matColor[n] & 0xFF);
    else                                    packed = (__gx->matColor[n] & 0xFFFFFF00) | (packed & 0xFF);

(`ambColor` likewise). The shadow in `gx_chan.c` does the same from outside and works with any Aurora revision; it can go once Aurora
fixes the two functions. `PORT_TRACE_GX3D` shows the pattern: `GXSetChanMatColor chan 4 ff ff ff ff` followed by
`GXSetChanMatColor chan 2 00 00 00 00` in front of every draw.

### 2. The arena and stage tables must be read in their typed layout (missing arena and map ground, garbage lights)

`ArenaDef[20]` (`0x8015B230`, 0x990 bytes each) and the stage table (`0x80167170`, 0x7A0 bytes per record) are read by the game
through structs of u8, u16, s16, u32 and f32 members at their byte offsets. Kept as big-endian `u32` words on a little-endian host,
every byte inside a word is reversed: the placements' visibility and render flags (`ModelPlacement.flags_e/flags_f`) hide the arena
scenery and the map ground, the lights read garbage (type, colour, positions of 1e9, fog type and range), and the arena's camera paths
and masks are wrong.

The layouts are in `decomp/include/game/scene_def.h` (`ModelPlacement` with `u32 joint_mask[3]`, `SceneLight` 0x38, `SceneEnv` 0x1D0,
`StageDef` 0x7A0, `ArenaDef` 0x990, `BlankStageDef` 0x750 and `StageTable`); `battle.c`, `map.c`, `scene.c` and `model.c` read the
tables through those types (`arena_def_get` and `stage_def_get` return `const ArenaDef*` and `const StageDef*`), and the PC reads the
tables from the disc's `main.dol` into those types at start (`dol-data.md`). The light descriptions keep their six words as
`u32 desc[6]` (the three light description types overlap); the readers cast the address.

What the stage table holds: 27 stage records (ids 0 to 26, model ids 5000 + 100 * id + n) and, up to the monster table, 5,616 bytes
(0x15F0) that are three identical records of 0x750 bytes: 20 placements of 0x18 bytes (`MODEL_ID_NONE`, flags 7, -1, -1) and three
empty environments. Nothing reads them, and `stage_def_get`'s bound of 30 is loose (ids 27 to 29 land inside this block at offsets
that are not record starts). The block is part of the table's single object, so the table is one `StageTable` of 0xE3D0 bytes.

`src/port_selftest_tables.c` (`--selftest`) checks the 20 arenas and 27 stages for plausibility (model ids, light types, finite
positions, fog ranges, camera paths), the console's flag bytes (arena 0, placement 0: `2B C0` at offsets 0xE and 0xF), and the
table's size. `PORT_TRACE_TABLES=1 yugioh_fk.exe --disc <iso> --selftest` prints every placement and light.

### 3. `tev.c` compares and copies `GXColor` through `u32` masks (stale red in the channel cache)

`CompareRGB` and `CopyRGB` in `decomp/src/sysdolphin/baselib/tev.c` view a `GXColor` as a `u32` (0xRRGGBBAA on the console) and
mask `0xFFFFFF00`. On a little-endian host the same mask selects g, b and a: a change of the red component alone would not be seen by
the channel cache (`HSD_SetupChannel`) and `CopyRGB` would keep the old red (wrong tints for materials that differ only in red). The
decomp source compares and copies by component under `#ifdef TARGET_PC`.

No other colour word in the 3D path is kept in a `u32`: the 2D layer's `u32 color` parameters (HUD, `gfx_cmd_color_update_record`...)
are packed 0xRRGGBBAA words that the 2D prims copy as words, and every 3D colour (`HSD_LightDesc.color`, the material, `HSD_TExpCnst`
of `model_mobj1_make_texp`, the constants of `HSD_TExpSetReg`, fog) is a `GXColor`.

### 4. The camera stack's light save must hold a 64-bit `GameLight` (map lights lost under event dialogs, by link layout)

The event script player draws its models between a camera push and pop (`evt_draw_3d` in `event.c`, every frame while an event runs):
`cam_push` (camera.c) saves the eight light slots, the event replaces the light set (slot 3 and up), and `cam_pop` restores each slot
with `light_restore(i, &save->lights[i])`, which reads the record as a `GameLight*`. The console's record type `CamLightSave`
(`decomp/include/game/camera.h`) is `u8 data[0x5C]; u8 type; u8 pad[3]`, 0x60 bytes. On 64-bit `GameLight` holds pointers
(`HSD_LightDesc`, two `HSD_WObjDesc`) and is 0xA0 bytes with `type` at 0x88, so a 0x60-byte save would copy too little and the restore
would read `type` from the next record: the low byte of a pointer into the static light table, a constant of the link layout. The map
scene under an event dialog would then lose its ambient light, and, depending on that byte, its sun too (a black ground), so the picture
changed with unrelated code changes.

Fix (decomp side, guarded, GameCube text unchanged): under `#ifdef TARGET_PC` `CamLightSave` has `GameLight`'s members up to `type`
(`HSD_LightDesc desc; HSD_WObjDesc position, interest;` the parameter union, `u8 type`), so the save copies the same fields as on the
console (everything before `shadow`) and the restore reads them at the right offsets. `src/port_selftest_lights.c` (`--selftest`)
checks the offsets against `GameLight` at compile time and runs the event's push, light swap and pop on the map's light set (ambient,
sun, point). No other game struct copies a pointer-bearing struct into a byte blob (a grep of `*(Type*) ptr` copies and `u8 x[0x..]`
members in `decomp/include/game`).

### 5. A sub-viewport with fractional edges leaves the shadow map's edge unrendered (battle scenery solid black at some sizes)

Aurora maps a logical viewport to the framebuffer by a float scale (`map_logical_viewport`, no rounding) but rounds scissors and EFB
copy rectangles outwards (`map_logical_scissor`). Where `512 * framebuffer width / 640` (or the height) is not a whole number (853x480,
1366x768, 1706x960, 3413x1920 = 4x at 16:9) the viewport of a 512x512 pass ends inside a pixel while the scissor and the copy rectangle
include it, so the last pixel column and row of the map are never drawn and keep what was in the EFB. Every shadow receiver outside the
map's frustum samples that edge (clamp to edge), so the scenery beyond the battle (the castle rooftop's walls, trees and towers at night)
comes out solid black.

Fix (port, `port_display_gx.c`): `port_GXSetViewport` widens every viewport that is not the full 640x480 frame to whole pixels of the
current framebuffer before handing it to Aurora (`port_display_snap_viewport`: left and top down, right and bottom up). A viewport
already on pixel borders is unchanged, so the exact sizes (the default 4:3 window, 1280x720, 1920x1080) are not affected. It applies to
the model previews (Team Make Up) too. `PORT_VIEWPORT_SNAP=0` turns it off for a comparison. The upstream fix is the same rounding in
`map_logical_viewport`. Since cause 6 the shadow pass itself draws into its own framebuffer, where the snap is off.

**Night fog** is not involved: `PORT_GX3D_NOFOG=1` (a restart switch: every `GXSetFog` becomes `GX_FOG_NONE`) shows the same frames.
The fog of the castle rooftop at night is `GXSetFog type 2 (linear) start 0 end 5000 near 0.1 far 16384, colour 07 05 17`, and
Aurora's fog follows the GX formula (`lib/dolphin/gx/GXPixel.cpp` `GXSetFog` and `lib/gx/shader.cpp`): for a perspective linear fog it
computes `a = far*near / ((far-near)*(end-start))`, `b = far/(far-near)`, `c = start/(end-start)` as the SDK does, and the shader's
`fogBase = a / (b - z)`, `fogF = clamp(fogBase - c, 0, 1)` is, with `z = b*(1 - near/d)` for an eye distance `d`, exactly
`(d - start) / (end - start)`: a wall 1500 units away is blended 30 % towards the near-black fog colour, a tower at 3000 units 60 %.

### 6. The shadow map is taller than the PC's EFB (long shadow streaks, shadows displaced; release checklist D5)

The battle's shadow map is 512x512 (`light_shadow_create_default`): HSD's pass sets the viewport and scissor `0 0 512 512`, then the
inner scissor `2 2 508 508`, and copies `0 0 512 512` (`GX_CTF_R4`, clear) (`decomp/docs/game-engine.md` 2.5). The console's EFB has
up to 528 rows, so the pass fits. Aurora's EFB is the window's 640x480 frame (in the game's logical units): the scissors and the copy
rectangle are clamped to the frame (`map_logical_scissor`), so the bottom 32 rows of the map are never drawn, and the copy scales the
512x480 rectangle it has over the 512x512 texture (`resolve_pass_into`). The texture would hold the map stretched by 512/480 downwards
(up to 34 rows off at the bottom), and where a caster crossed its bottom row the map's edge would be dark; the shadow texture clamps to
its edge (`makeShadowTObj`: `GX_CLAMP`), so each dark edge pixel becomes a line from the caster to the end of the floor.

Fix (port, `port_gx_copy.c`, `port_display_gx.c`): the shim sends `GXSetTexCopySrc` to `port_GXSetTexCopySrc`. A copy source that
reaches below row 480 or right of column 640 cannot come from the PC's EFB. HSD's shadow pass sets its source before it draws
(`HSD_ShadowInit`), so such a source opens an offscreen framebuffer of the source's extent (Aurora's `GXCreateFrameBuffer`, 512x512),
and the copy that clears it (`HSD_ShadowEndRender`'s `GXCopyTex(..., GX_TRUE)`) closes it again (`GXRestoreFrameBuffer`). Aurora maps
logical units 1:1 in an offscreen framebuffer, so the pass is drawn and copied exactly as on the console, at any window size,
resolution or aspect.
- While the pass is open, the display layer maps its render scissors 1:1 and does not snap its viewports (cause 5).
- The blur's copy without clear (`light_shadow_prepass`, off in normal play) stays inside the pass.
- A pass still open when the frame ends (a game that set such a source and never cleared it) is closed at `GXDrawDone` and logged
  once (Aurora aborts on an open pass at the end of a frame).
- `PORT_COPY_OFFSCREEN=0` turns it off for a comparison.
- The self test checks which sources need the offscreen pass (`port_selftest_gxcopy.c`).

Consequences: the shadow map is always the console's 512x512, whatever the internal resolution (a sharper map would need an Aurora
change: in an offscreen framebuffer, logical units are its pixels and the copy rectangle is not scaled). The pass has no multisampling
(Aurora's offscreen passes are single-sampled), like the console's. Against Dolphin's EFB copy dumps of the same battle frame the map has
the same scale and layout and a clean border, and the floor shadows line up with the console's.

## What was not wrong

Checked by tracing and by experiment, so that nobody looks there again: Aurora's light, spot and distance attenuation, its
normal matrix and vertex normals (`GX_F32` in the model archives, big-endian, `frac` ignored), `GXInitLight*` and
`GXLoadLightObjImm` (the light objects reach XF as the SDK would send them), the HSD light setup
(`HSD_LObjSetupInit`: positions and directions in view space, spot cutoff, `GX_DA_STEEP` attenuation, ambient
from the ambient light object), the converted archive structs (`HSD_LightDesc` is not used by the game; it builds its own
lights in light.c), fog (`GXSetFog` types 2 to 7 with the table's colours and ranges), z mode, alpha compare and culling
(the cull modes and z modes the game sets are the ones the trace shows and the geometry is complete).

The pale yellow-green dragon in Team Make Up is the game's own selection pulse: `cmenu_draw_3d` blends an additive colour (0x80, 0x80,
0) scaled by a pulse into the selected monster's model (`model_set_color_b(slot, 1, &col)`).

## The trace: `PORT_TRACE_GX3D`

`PORT_TRACE_GX3D=<frame>` or `<first>-<last>` (game frames as counted by the port's main loop) prints, with the prefix `[gx3d]`,
every GX state call the decomp makes in those frames: channels (`GXSetChanCtrl`, ambient and material colours,
`GXSetNumChans`), lights (`GXInitLight*` and the contents of each `GXLoadLightObjImm`), TEV (stages, order, colour and
alpha inputs and ops, constants, K selects), texture generation, fog, cull, z, alpha compare, blend, matrices,
projection, viewport, vertex descriptors and formats, `GXSetArray` (with the first bytes of the array and the extent
the loader recorded), each `GXCallDisplayList`, texture matrices (`GXLoadTexMtxImm`), texture objects with the data pointer, a hash of
their first 64 bytes, size, format and wrap, TLUT objects and loads (with a hash of the entries), EFB copies (`GXSetTexCopySrc`,
`GXSetTexCopyDst`, `GXCopyTex`), scissors, immediate draws (`GXBegin`), and a hash of every vertex array and display list.

How it hooks in (nothing in the decomp is edited): the shim `<dolphin/gx.h>` includes `include/port_gx3d.h` after Aurora's header;
every traced function becomes a macro for a static inline wrapper that logs and then calls the real function (`GXSetChanMatColor` and
`GXSetChanAmbColor` go through the port's merge first). `PORT_GX3D_TRACE` is defined for the decomp targets only and for C (not the
sound driver's C++). The cost when the variable is not set is a load and a branch per call. `src/gx3d_trace.c` prints; `port_loop.c`
calls `port_gx3d_begin_frame` once per game frame. To compare two traced frames, mask the pointers and diff the lines; for the stream
Aurora actually received, `PORT_FRAMEGEN_DUMP_DIR` (`frame-rate.md`).

Other switches for 3D bisects:

| Switch | Effect |
|---|---|
| `PORT_DL_RANGE=<first>-<last>` (with `PORT_DL_FRAME=<frame>`, default 0) | draws only the display lists numbered first..last of each game frame (counted from 0 in call order) and skips the rest |
| `PORT_GX3D_NOLIGHT=1` / `=2` / `=3` | lighting off in every channel (the surface shows texture times material) / `GX_AF_NONE` (no spot or distance attenuation) / `GX_DF_NONE` (no N.L): tells "the lighting" from "the rest" in one run |
| `PORT_GX3D_NOFOG=1` | every `GXSetFog` becomes `GX_FOG_NONE` (a restart switch) |
| `PORT_SEED=<n>` (and `PORT_SEED_FRAME=<frame>`, default 1300) | sets HSD's random state at that frame and prints the demo's mission, time of day and arena at frame + 450: the idle title picks its battle demo at random, so a seed makes a run repeatable; seeds 1 to 200 cover all 30 combinations (10 arenas by 3 times of day, printed as `demo: mission m, time of day t, arena a`; time 0 is day, 1 dusk, 2 night) |

## Comparison with Dolphin: how it is done

Dolphin runs with its own user directory (`-u <dir>`, never the user's configuration, saves or save states) and `-b -e <iso>`. Its
`Dolphin.ini` has `[Movie] DumpFrames = True`, `DumpFramesSilent = True` and its `GFX.ini` `DumpFramesAsImages = True`,
`InternalResolution = 1`, `FrameDumpsResolutionType = 2` (raw internal resolution, 640x480, the same framing as a 640x480 4:3 PC window;
type 0, the window size, squeezes the image to 584x480), no vsync, audio off. Dolphin then writes every presented frame as
`Dump/Frames/framedump_N.png` (about 300 KB each: keep a few and delete the rest as they come). `DumpEFBTarget` in `GFX.ini` dumps EFB
copies too (the shadow map). The PC side is the same scene from `yugioh_fk.exe --shot-dir <dir> --shot <frames>` or autoplay `SHOT`s,
MSAA off, `graphics.fps=30`. All images are game content and stay outside the repository.

Scenes that need no input (the idle title and its battle demo) compare without a controller, but the demo picks its arena and time of day
with `HSD_Rand`, so the frames do not correspond: steer the PC with `PORT_SEED` and Dolphin with `[OnFrame]` patches of the demo's random
choices, or match by eye. Scenes that need input are compared with a recorded input tape played on both sides frame by frame from
power-on (autoplay on the PC; on Dolphin a movie or patch-driven input), which keeps both on the same `HSD_Rand` state; pair moments by
state changes (a fade, a camera move, a menu opening), never by a still picture. Driving Dolphin with `SendInput` does not work while the
Windows session is locked.

## Results

| Scene | Result |
|---|---|
| Title (models, logo, lighting) | the same picture: gold god monster, grey Obelisk behind the castle, red monster, black fade; only the logo animation phase differs |
| Battle demo, arena 5, day (rock wall, hill above the clouds) | the same arena, terrain texture and tint, sky, haze towards the horizon, shadows, monster shading |
| Battle demo, arena 2, day (beach) | the same: turquoise translucent water, dark sea at the horizon, dunes, sky |
| Battle demo, arena 6, night (castle rooftop) | matches (release checklist D2) |
| Arena 1 by day: long thin low-sun shadows | the console draws the thin long shadow lines of staffs and spears as the PC does (`effects.md` "Console comparison") |
| Mission 1's map and first battle | "Mission 1 against the console" below |
| Other demo arenas and times of day (castle, hall, town, forest, desert, dusk, night) | lit and complete, plausible colours (dusk orange, night blue); not compared side by side |

## Mission 1 against the console (release checklist D3, D4)

A recorded input tape (`slowfight`) stays in step with the console through NEW GAME, the hub, START, the map entry, an order and
mission 1's first battle (the same `HSD_Rand` state on every frame up to the frame before the battle). PC shots at 640x480 4:3, MSAA off,
every few frames of the map and the battle, against Dolphin's raw 640x480 frame dumps of the same frames. With the fixes below, every
moment compared (the loading mascot, the briefing dialogue, the map with its HUD, the base panel, the march, the contact dialogue, the
battle's arena, command menu, attack and hit effect) shows the same picture; what is left is texture filtering, grain and animation
phase. The differences found, and their causes:

1. **The window palette byte order** (PC bug, fixed): every window, dialogue box, button plate and the minimap frame was opaque pink
   instead of translucent lavender. `ui_frame_set_palette` and `ui_font_set_palette` store RGB5A3 entries into the TPL's palette data
   with halfword stores, and on the PC that data stays in the disc's big-endian order, so `0x386C` (purple, alpha 3/7) landed as
   `0x6C38` (pink, alpha 6/7). `decomp/src/game/ui.c` under `TARGET_PC` stores and reads the entries as big-endian halfwords
   (`PAL_ENTRY`); the four `get` functions too, so `scene.c`'s save-and-restore of the entries round-trips.
2. **The full-width HUD labels** (PC bug, fixed): TEAM and COMMENT on the base panel were missing. The decomp's sources are UTF-8 and the
   console build passes them to the compiler as Shift-JIS (`sjiswrap`); the PC compiler would keep the UTF-8 bytes, which the game's
   Shift-JIS text code cannot draw. `tools/gen_pc_sources.py` writes every non-ASCII character inside a string literal of a generated
   unit as its Shift-JIS bytes (`\x82\x73...`); `map.c` has all 20 such literals of the PC-built game code.
3. **Textured GX lines** (Aurora bug, fixed by Aurora patch 0001, `link-bringup.md` "Aurora pin"): the panels' ruled double lines were
   faint and dotted, the selection frame thin and hatched. The game draws them as 2-pixel GX lines whose texture crosses the line's
   width through the line texture offset (`decomp/docs/game-engine.md` 2.4). Aurora's line expansion (`lib/gx/shader.cpp`) added the
   offset to t instead of s and expanded perpendicular to the line, where GX (and Dolphin) expand along x or y only. The patch expands
   lines as Dolphin's `GenerateLineOffset` does: the slope is compared in render pixels (`|dy| > |dx|`: left and right, otherwise, 45
   degrees included, up and down), the odd vertex of each pair is the right or lower side and takes the line texture offset on s; points
   take their t offset on the lower row. Widths stay in EFB pixels times the smaller render/logical scale (a 2-pixel line is 8 pixels at
   4x, as Dolphin draws it at a higher internal resolution; the line's texture spans its width), also in widescreen. The ruled lines,
   the selection frame, the TEAM COMMAND highlight and the route line's round dots are then the console's, and the effect modules' wide
   line strips (the rocket sparks of b120 and z175) are the console's short dashes (`effects.md` "Rocket sparks and b161's blur against
   the console"). The minimap's route line steps down a row halfway on the console: its ends are whole radar pixels
   (`(f32)(int)(hw + x / inv) + w / 2`, `map_radar_update`) and its far end is where the map pointer stood when A was pressed, so the
   step depends on the pointer's exact position; with the SDK's stick clamp (item 4) the PC steps at the console's column.
4. **The stick clamp** (Aurora difference, handled for injected input): Aurora's `PADClamp` (`lib/dolphin/pad/pad.cpp` `ClampStick`)
   rescales the stick by `max / (127 - min)` before the SDK's octagon clamp; the SDK's (and the decomp's `PadClamp.c`) does not. For
   the same raw input the clamped value differs by one on some diagonals and by much more on a part push, and the map pointer moves
   `0.3 * stick` a frame and the camera scrolls by the pointer's overshoot, so the march's 3D view came to rest 10 pixels to the side.
   Scripts, autoplay and input tapes go through the SDK's own clamp and real devices keep Aurora's ([input.md](input.md) "The stick
   clamp"); with it the camera focus and the pointer stay within 0.004 units of the console's over the whole map (single-rounding
   differences: the PC does not fuse multiply-adds as the console's `fmadds` does).
5. **Long shadow streaks in the battle** (PC bug, fixed): cause 6 above.
6. **Disc time at the map entry** (the console's own behaviour): the loading mascot stays 60 frames longer on the console and the map
   fades in later, while the script, the random state and the presses stay on the same frames. The battle starts 28 frames later on the
   console and its command menu later still, so the battle's rolls and animation phases differ from there.
7. **Noise:** texture filtering of the portraits (single pixels), the terrain's grain, the monsters' animation phase.

Not compared at other window sizes or widescreen (the console has only 4:3).

## Pixel centres against the console (Aurora patch 0002, release checklist D8)

**What the console does.** With anti-aliasing off (this game: `GXNtsc480IntDf`, `aa` 0, every sample-pattern entry 6) the GameCube's
rasterizer samples each pixel at about 7/12 of its width and height, not at 1/2: Dolphin's hardware test (hwtests `gxtest`, the
pixel-centre loop: a primitive edge covers pixel 0 up to x = 0.583328) and Dolphin PR #306, whose authors read it as the 7th of a 12 x 12
sub-sample grid. Only x was measured on hardware; y is the same by Dolphin's model (the render mode gives one sample position for both
axes). Dolphin compensates in its vertex shader: `pixel_center_correction = 7/12 - 1/2` of a render pixel
(`VideoCommon/VertexShaderManager.cpp`), so a 0.5-centred GPU covers and interpolates (texture coordinates, colours) as the console does.
The viewport: `GXSetViewport` puts the origin at `342 + left + wd / 2` (Aurora's own SDK uses 340 on both sides, the same picture);
HSD's camera calls `GXSetViewportJitter(..., VIGetNextField())` only when the render mode has field rendering, which this game's has
not, so there is no half-line jitter. Not modelled by Dolphin's default settings and not by the port: the console's display copy
filters vertically (`vi_status.vf = GX_TRUE`, the render mode's deflicker taps 8, 8, 10, 12, 10, 8, 8); Dolphin's dumps show
unfiltered edges (its "disable copy filter" default), so the comparison is against Dolphin, not the TV picture.

**Aurora** maps the GX viewport to the render target's pixels (`xf_load_viewport`, `map_logical_viewport`) and lets WebGPU sample at
pixel centres (0.5): every primitive and every texture lookup would sit 1/12 pixel right of and below the console's.

**Patch 0002** (`cmake/aurora-patches/0002-gx-pixel-center.patch`, after 0001's line and point expansion in `lib/gx/shader.cpp`):
`out.pos.xy += (-1, +1) * (2/12) / render_viewport_size * w`, 1/12 of a render pixel up and left, Dolphin's scaling (its default, vertex
rounding off). (1/12 of a game pixel instead is no better at 2x and 4x and would move pixel-aligned edges by half a render pixel at 6x
and above.) With it the PC picture's residual shift against Dolphin is zero to the hundredth of a pixel, and most HUD regions (minimap,
gauge, plates, prompt windows) are much closer to the console's; most of the gain is texture sampling: a sprite drawn texel for texel is
sampled 1/12 texel into the next texel on the console, which the patch reproduces. At 2x, 4x and in widescreen the HUD keeps its
sharpness, with no seam or gap in the nine-patch frames; screen copies (b161's blur) are shifted the same 1/12 px with no drift; the
shadow pass (an offscreen 512x512 target, cause 6) gets the same shift in its own pixels, as on the console.

## Not verified

* The Team Make Up previews against Dolphin (they use the same material, channel and light code as the title and the battle demo,
  which match).
* Specular lighting (`RENDER_SPECULAR`, the second colour channel) is set up and drawn but no side by side showed a specular highlight
  to judge.
* The shadows' softness and bias against the console (their placement and edges match, cause 6).
* Dusk and night arenas other than the castle rooftop at night, side by side.
* `GXSetChanCtrl` with more than four lights (`lightState >> 4`), the per-pixel lighting of Aurora (disabled in the build) and spot
  function `GX_SP_RING*` were not exercised by any scene seen.
* `--debug-models` shows none of its models in the title's camera.
* The map scene under an event dialog against Dolphin (cause 4: the fix follows the console's semantics, all three map lights survive
  the pop).
