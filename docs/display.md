# Display: resolution, widescreen and HUD anchoring

The game renders at the native resolution of the window at any size, keeps its 4:3 picture centred with black
bars (default), or fills a wider window with a Hor+ 3D view and an anchored HUD (`--aspect wide`). Window size, fullscreen,
aspect mode and HUD placement are settings in one store (`port_settings.c`) that a menu can change while the game runs.
Apart from the map cursor's limits (a small `TARGET_PC` edit, below), everything is in the port.

## What the game and Aurora do with 640x480

* The game draws in a logical 640x480 space. HSD's camera set-up (`cobj.c`) scales the viewport by the render mode's width
  and EFB height over 640x480 (identity here: `GXNtsc480IntDf`), calls `GXSetViewport`, `GXSetScissor` and finally
  `GXSetProjection`. The 3D camera is `PROJ_FRUSTUM` (`camera.c`, `cam_desc_3d`), the HUD camera `PROJ_ORTHO` (-320..320 by
  240..-240). 2D prims (`gxstate.c`) are positioned in those HUD units.
* Aurora (`lib/gx`, `lib/window.cpp`, `lib/webgpu/gpu.cpp`) renders into a content framebuffer whose size follows the window and
  presents it with an aspect-preserving blit. `AuroraSetViewportPolicy` chooses how the logical rectangles map onto it:
  `FIT` (the largest 4:3 rectangle of the window, uniform scale), `STRETCH` (the whole window, x and y scaled separately),
  `NATIVE` (rectangles are native pixels). The game itself never calls it; without the call the content framebuffer is the whole
  window and the 4:3 picture is stretched (the policy variable says FIT but the framebuffer is only fitted once the call is made).
* EFB copies (`GXCopyTex`: the pause snapshot, shadow maps, screen captures) map their source rectangle like a scissor and create
  the destination texture at the scaled size, so they come out at native resolution and stay consistent with the viewport
  mapping in FIT and STRETCH. `GXCopyDisp` and the XFB calls are no-ops; `aurora_end_frame` presents.
* Aurora drops a `GXSetScissor` whose register value did not change, so a render scissor (`GXSetScissorRender`) set on top of it
  would stay in force. Scissors in widescreen mode therefore all go out as render scissors (`send_scissor`).

## Modes (`display.aspect`)

| Value | Viewport policy | What the game shows |
|---|---|---|
| `4:3` (default) | `FIT` | The game's 640x480 picture at the largest size that fits, centred, black bars. Native resolution, nothing else changed. |
| `wide` | `STRETCH` while the window is wider than 4:3, otherwise `FIT` | Hor+ 3D, anchored HUD (below). A window taller than 4:3 has nothing to widen and shows the 4:3 picture. |
| `stretch` | `STRETCH` | The 4:3 picture stretched over the window: what the game does by itself, kept as a baseline and for people who want it. |

The policy follows the window every frame (`port_display_begin_frame`), so resizing, switching modes and going fullscreen work
live. `a` below is the 4:3 picture's share of the screen width, computed from the content framebuffer Aurora reports
(`AuroraGetRenderSize`), so it is always consistent with what is on screen: `a = (4/3) / (W/H)` (0.75 at 16:9, 0.571 at 21:9).

## The projection hook (3D)

`include/dolphin/gx.h` redirects `GXSetProjection`, `GXSetViewport`, `GXSetScissor`, `GXGetProjectionv` and `GXBegin` for every
decomp source to `port_GX*` (`port_display_gx.c`), the same way `GXSetChanMatColor` is. The shim keeps the projection as the game
set it and sends Aurora a corrected one:

    x_ndc' = s * x_ndc + t
    perspective:  m00 *= s,  m02 = s * m02 - t        orthographic:  m00 *= s,  m03 = s * m03 + t

* A perspective camera with a full-width viewport (width >= 600 and left <= 20, which is every screen camera the game has) gets
  `s = a`: the vertical field of view is unchanged and the horizontal one widens (Hor+). The title, the arenas, the map, the
  cutscene models and the 3D previews were checked.
* A viewport that is not full width is left alone (stretched like the rest, consistent with its EFB copy). The only one found
  in a run through the story, the battle demo and the menus is the shadow map's 512x512 render (`[display] sub-viewport` in
  `PORT_TRACE_DISPLAY=1` logs every other one). A render to a texture must not be corrected: the copy undoes Aurora's stretch.
  **It is snapped to whole framebuffer pixels** (`port_display_snap_viewport`): Aurora maps a viewport by a float scale but rounds scissors and copy rectangles outwards, so at
  framebuffer sizes where `512 * width / 640` or `512 * height / 480` is not a whole number (853x480, 1366x768, 1706x960, 3413x1920 = 4x internal resolution at 16:9, ...) the
  shadow map's last pixel column and row would never be drawn and the battle scenery beyond the map would come out black (`lighting.md`, cause 5). The viewport goes to Aurora widened to pixel
  borders (left and top down, right and bottom up); one already on pixel borders is unchanged (the default 4:3 window, 1280x720, 1920x1080).
  `PORT_VIEWPORT_SNAP=0` turns it off.
* The game reads its projection back in one place (`camera.c` `cam_get_projection_mtx44`, for the effect modules); `port_GXGetProjectionv`
  returns the matrix as the game set it, not the corrected one.
* Quads of the 3D passes that cover the 4:3 view (+-8283 wide at the far plane: screen captures and dimming of the battle intro,
  `battle.c`, `model.c`) are drawn with the uncorrected camera, so they cover the wider view too.

### Culling (what would pop at the 4:3 edges)

No frustum culling exists in HSD (`cobj.c`, `jobj.c`, `pobj.c`: none). The game has two visibility tests against the 4:3 rectangle
(projected with focal length 633, x in -320..320, y in -240..240):

* `model_is_in_view` (`model.c`): bounding sphere of a model slot, used by the queued draw (`model_draw_request`), the shadow code and
  the map. `model_host.c` compiles `model.c` with its only call of `math_world_to_view` redirected to `port_cull_project`
  (`port_widescreen_game.c`), which scales the view-space x by `a`, so the accepted x range grows by 1/a.
* `map_sphere_visible` (`hud.c`): "is this sphere in view", asked by the map scene before it draws a unit's marker
  (`map.c`, two calls). The CMake file compiles `map.c` with `map_sphere_visible=port_on_screen_wide`, a copy of the
  function with the x limit divided by `a` (keep it in step with the original).

**The map cursor's box (`mouse.md`).** The map scene confines its pointer to a screen box of +-230 by (-150..50)
(`map.c` `map_pointer_update`, `screen_x`) and scrolls the camera when the pointer reaches the box, so on a widescreen display the pointer would
never go into the extra width. The four limits of `map_pointer_update` are variables of the port on PC (`MAP_PTR_X_MAX` and friends, a small `TARGET_PC` edit, the
GameCube object unchanged byte for byte): the pad's box is the game's own on a 4:3 picture and `230 / a` (306.7 at 16:9) on a wider one, so the stick reaches
the same share of the wider screen and the camera still scrolls at the box's edge; the mouse moves the pointer anywhere on the visible screen (view-space x
from -320/a to 320/a), and scrolls the map from an edge band instead of the box (`mouse.md`). `a` is the factor above (`port_display_wide_factor`; the mouse mapping
computes the same number from the window size). Also not changed: world-to-screen
projections that place HUD markers and damage numbers (`hud.c` `map_world_to_screen`, `battle.c` `battle_draw_portrait_cell` callers): they compute HUD
coordinates with focal length 633, which is exactly the centre mapping below, so a marker stays on its 3D object.

## The HUD

2D prims are drawn through `gfx_draw_prim` in HUD units. In widescreen mode each prim of the HUD pass gets an anchor, which is a
choice of `(s, t)` for the orthographic projection while that prim is drawn:

| Anchor | `s` | `t` | Clip |
|---|---|---|---|
| `center` | `a` | 0 | to the 4:3 area (so nothing parked just outside the 4:3 screen shows in the extra width) |
| `left` | `a` | `-(1-a)` | none |
| `right` | `a` | `+(1-a)` | none |
| `stretch` | 1 | 0 | none |
| `track` (everything that is not a prim) | `a` | 0 | none |

Margins scale with the picture height (a window 16 units from the left edge stays 16*0.75 units, i.e. the same number of pixels
at the height's scale), and squares stay square.

### The rule (`port_display_gx.c`, `port_display_hud_assign`)

1. **Fills stretch.** An untextured prim at least 600 units wide (fades, letterbox bars), a screen capture (an EFB copy texture)
   that covers the screen (the pause snapshot, the battle transition), and a full-screen texture below 600 pixels wide (the
   title's 256x192 vignette) cover the whole screen. gxstate.c's own screen-covering quads (`gfx_draw_screen_copy`, `gfx_draw_main_tex_fullscreen`: the
   tinted copy of the EFB and the fade of the snapshot) call `gfx_draw_prim` inside the unit, past the wrapper, so
   `gxstate_host.c` forces `stretch` around them (`port_display_hud_force_begin`).
2. **Pictures keep their aspect.** A textured full-screen prim of a 640-pixel-wide texture (the backdrop of a menu or story scene)
   sits in the middle. A screen with one is composed for it: everything else on it stays `center` too, because frames, text and 3D
   previews were laid out against the picture. Fades still stretch.
3. **Everything else is anchored as a group.** Prims that overlap or touch (2 units of margin) form a cluster: a window's frame
   pieces, its text and icons, the pieces of the title logo. The cluster's box decides for all of them: centre in the left third
   (< -110, hysteresis to -80 for a window that already sits left) `left`, in the right third `right`, else `center`; a cluster wider
   than 540 units is `center`.
   Exceptions ("Anchor changes" below): a prim drawn over a 3D object (the battle's target markers) is `track` and in no group, and an anchor
   change is drawn only when the rule gives it two frames in a row. A piece of the selection cursor goes with the window it is on, adds nothing to
   that window's box and never joins two windows.
4. **Per-screen overrides.** The card menu (scenes 1 and 2: the team editor puts 3D previews of monsters into its frames, placed
   for 4:3 by a camera the HUD cannot move) and the story and event scenes (5: portrait frame, text and picture belong together)
   are always `center`. `display.hud_anchor = center` makes every scene `center`.

Why groups and not single prims: the title logo is five overlapping prims whose centres fall in three different thirds; the
battle HUD's panels are nine-slice frames, text and icons; a per-prim rule tears them apart, and so do the clusters of the previous
frame while a window slides in.

**The mouse asks where a window went.** `port_display_hud_anchor_at(x0, y0, x1, y1)` (`port_display_gx.c`) returns the anchor the last drawn HUD pass gave to the cluster that overlaps a box (prim units: x -320..320 and y -240..240 down, the screen's centre is the origin; CENTER when nothing is anchored: 4:3, composed scenes, `hud_anchor = center`). The mouse's menu layouts (`mouse.md`, `port_mouse_ui.c`) use it to place the pointer in the screen units of the window it is over: a left or right anchored window is moved by `320 / a - 320` view units to the screen's edge. The clusters of the previous pass are kept for this.

### Anchor changes: what keeps parts of the HUD from jumping sideways

Four things could make HUD windows jump between an edge and the middle (16:9, `hud_anchor = edges`); each has its fix.

1. **Frame generation would interpolate between two anchors** (above 30 frames per second). The HUD layer sends one orthographic
   projection per anchor change in the HUD pass (left, centre and right differ only in the x translation, `+-(1 - a)`). Frame generation
   pairs a tick's projection writes with the previous tick's by their order (`frame-rate.md`, "Pair"), and the number of anchor changes
   differs from tick to tick whenever a HUD item appears, goes or crosses a third, so a right-anchor projection could be paired with a
   centre one and the in-between presents would draw whole panels at blends between the two places. **Fix:** the display layer records
   the projections it sends for the HUD pass (`port_display_hud_projection`, the six XF parameters, a table of the 16 latest) and
   `make_interp` in `port_framegen.c` does not interpolate a pair when either side is one of them (the HUD steps at 30 Hz by design,
   `frame-rate.md`). Other orthographic cameras (the battle's shadow cameras, which move each tick) are interpolated, and so are the
   texture matrices of the shadow receivers that read what those cameras render (`frame-rate.md`, "Shadows").
2. **Target markers would take an anchor.** The battle's target markers (`battle_draw_portrait_cell`, placed with focal length 633 over
   a monster: the centre mapping of the widened 3D view) would be grouped and anchored like windows, so a marker crossing a third as the
   camera turns would jump 107 units away from its monster. **Fix:** the PC hook after the draw (`port_battle_marker_note`, `battle.c`
   `battle_draw_hud`) calls `port_hud_track_last_prim` with the marker's box; the deferred prim with exactly that box gets
   `PortHudPrim.track`, is drawn `track` (the centre mapping, not clipped to the 4:3 area) and is kept out of the groups. The mouse maps
   markers with `track` too.
3. **One-frame merges.** In the map's menus a text window that opens or closes grows into its neighbours for one frame; the windows
   then form one group wider than 540 units, the rule says centre, and every window on that side would be drawn in the middle for that
   frame. **Fix ("one frame of patience", `port_display_hud_assign`):** each prim remembers where it was drawn; the prim of the next
   frame is matched to the previous frame's prim whose box overlaps it most (intersection over union at least 30 percent, boxes grown by
   one unit so lines count). A group whose matched prims mostly get an anchor that is new for them (neither where they were drawn nor
   what the rule proposed for them the frame before) waits a frame: every prim is drawn where it was (a prim new on the screen goes with
   the nearest prim of its group that was there), so a merged group falls apart into its old windows for that frame. If the rule says
   the same next frame, the group moves. A real change (a window slid across a third, a new screen) is drawn one frame (33 ms) later; a
   prim with no match takes the rule at once; the memory is cleared when the scene changes. The hysteresis of the rule (-110 / -80)
   compares with the groups of the previous HUD pass. The decision is per group: holding prims one by one tears sliding menu entries.
4. **The selection cursor would bridge two windows** (the map's REPLENISH and HEALING garrison screens). The garrison screen has a
   window at the left edge (the base and its tiles, box (-307,-224)-(70,224)) and one at the right (the supply unit's message,
   (-16,-152)-(304,4)), 8 units apart. The tile cursor (`hud_draw_tile_cursor`) draws two square pieces just outside the selected
   rectangle, 16 units, or 18 on the frames where the frame counter modulo 20 is above 12 (7 of every 20; `decomp/docs/game-engine.md`,
   2.4). At 18 the right piece comes within the 2 units of touch margin of the right window, the two windows become one group 613 units
   wide (`center`), and everything on the screen would flip to the middle and back every 20 frames. **Fix:** the display layer knows
   which prims are the cursor's. `CMakeLists.txt` compiles `hud.c` with the definition renamed to `port_hud_cursor_orig`, and the one
   function every caller reaches, `hud_draw_tile_cursor` in `port_widescreen_game.c`, brackets the original with
   `port_display_hud_cursor_begin/_end`; the prims submitted in between carry `PortHudPrim.cursor` (set in `gxstate_host.c`,
   `prim_hud_info`). `port_display_hud_assign` keeps those boxes out of the touch sweep, then attaches each to the window it overlaps
   most (the nearest one within the margin when it overlaps none, a group of its own when it touches nothing: `attach_cursor`), so a
   piece never joins two windows, and leaves it out of its window's box (the box's centre feeds the thirds rule). A general rule
   (joining two established windows only after some frames of contact) is not used: windows elsewhere re-touch while they animate and
   would tear; the cursor is the one decoration known to pulse into a neighbour.

Still possible: a group that changes its anchor and back with two or more frames in between (a window that slides across a third and
returns) moves twice, as the rule says; a HUD item tied to a 3D object other than the target markers would still be grouped. The title's
menu entries jump to the edge they slide towards when they cross a third (`title_draw_image`): that is the rule.

### Deferral and barriers (how the groups are known in time)

Prims of the HUD pass are drawn the moment the game submits them, but a group is only complete when the pass is. So with
widescreen and edge anchoring on, `gxstate_host.c` copies each prim (as long as `gfx_draw_prim` reads it: the layout arithmetic of
that function, or the prim's tag, whichever is more; 0x200 at most) into a batch and draws the batch, in order, when something else needs the
screen. The cached state setters that game code calls between prims (line width, colour and alpha update, depth mode, dither)
are queued in the batch as commands and replayed in order. Everything else that draws or changes GX state runs
`port_hud_barrier()` first (`include/port_hud_barrier.h`): the GX shims, the 37 traced GX wrappers in `port_gx3d.h`,
`GXBegin`, display lists, EFB copies, `gfx_begin_frame`, `gfx_end_frame`, `gfx_invalidate_hsd_state`, `gfx_set_2d_state` and the pass boundaries
(`port_loop.c` marks the 3D passes and the HUD pass with `port_display_set_pass`). The whole HUD pass of the map and of a battle
is normally one batch (about 550 prims); `PORT_TRACE_HUD_FLUSH=1` prints each batch with what flushed it.

A debug switch, `PORT_DEFER_HUD=1`, defers the HUD pass in every mode; deterministic frames (title, menus, story pictures and
dialogue) must be pixel-identical with and without it.

### What each scene does (observed, 16:9)

| Scene | Result |
|---|---|
| Title (8), NEW GAME / LOAD GAME, STORY / CHALLENGE, hero select | 3D widened (the gods fill the width), logo, menu entries and text centred, vignette stretched. |
| Story / event scenes (5), card menu and Team Make Up (1, 2) | The 4:3 composition in the middle with black bars; fades cover the screen. |
| Map scene (6): minimap, TIME LIMIT gauge, CURSOR / CAMERA, ? CASTLE / ICON MODE, base menu, icon mode, dialogue windows, pause | Minimap and the party panel left, gauge and button prompts right, CAMERA and wide dialogue windows centre; the pause snapshot covers the screen. |
| Battle (3): monster panels, skill names, damage numbers, results | The three panels at the left edge, centre and right edge, the enemy's panel and the results panel at the top centre, skill names at their bottom corner, damage numbers with their panel; the intro's darkening covers the whole view. |
| Battle demo (idle title) | The two corner logos stick to their corners. |

## Settings (`port_settings.c`, one store for everything the user can change)

Typed settings with a key, default, range, label, group and help text, registered by the module that owns them
(`port_display_define_settings` for these). Sources, lowest first: default, the settings file, `PORT_*` environment variables
(the key in upper case, dots as underscores: `PORT_DISPLAY_ASPECT`), command-line flags, the user. Environment and flag values
are used for the run and are never written to the file; the user's changes are, and the game writes the file at exit when
something changed (`port_settings_dirty`). The file is `yugioh_fk.ini` next to the executable (`PORT_SETTINGS` or `--settings`
changes it): `key = value` lines with comments, unknown keys kept. A menu enumerates the store
(`port_settings_count`, `port_settings_def_at`), reads and sets by key (`get_int`, `set_int`, `set_text`...), watches
`port_settings_generation` (it changes whenever any value does) and calls `port_settings_save`.

| Key | Values | Applied |
|---|---|---|
| `display.aspect` | `4:3` (default), `wide`, `stretch` | live (next frame) |
| `display.hud_anchor` | `edges` (default), `center` | live |
| `display.fullscreen` | bool; borderless on the display the window is on | live (Alt+Enter and F11 toggle it) |
| `display.width`, `display.height` | window size, 640x480 up | live while windowed; used at start |
| `display.remember_window` | bool (default true) | at exit: store the window's size and position unless a flag set them |
| `window.x`, `window.y` | position, -1 = system | start only (the window is placed when it is created) |

Rendering settings added with the settings menu (`settings-menu.md`; applied in `port_display.c`, `apply_graphics`):

| Key | Values | Applied |
|---|---|---|
| `graphics.resolution` | `window` (default: the game renders at the window's size), `1x`..`4x` (a fixed multiple of the game's 640x480 picture, scaled to the window) | live, `VISetFrameBufferScale` |
| `graphics.filter` | `bilinear` (default), `area`: how a fixed internal resolution is scaled to the window (no effect with `window`) | live, `aurora_set_resampler` |
| `graphics.vsync` | bool, default off (what the port always did); **always on in fullscreen** and when `graphics.fps` is `display` (the value is ignored there and the menu says so) | live, `aurora_enable_vsync` |
| `graphics.msaa` | `off` (default), `2x`, `4x`, `8x` | at start (`PORT_SETTING_RESTART`: `AuroraConfig.msaa`) |
| `graphics.backend` | `auto` (default), `d3d12`, `vulkan`, `d3d11`: the graphics API ("Graphics API" below) | at start (`PORT_SETTING_RESTART`: `AuroraConfig.desiredBackend`) |

Nothing needs a restart except the initial window position, the MSAA setting and the graphics API.

### Graphics API (`graphics.backend`)

Aurora starts Dawn on the first backend that gives it a window surface, an adapter and a device, in the order Direct3D 12, Vulkan,
Direct3D 11 (Null last). `graphics.backend` (`--gpu-backend auto|d3d12|vulkan|d3d11`, `PORT_GRAPHICS_BACKEND`) puts one backend
first; if it does not start, Aurora goes on through its own order, so a wrong choice never leaves the game without a picture. The
Graphics tab lists it (restart needed) and its "Current state" line names the backend in use; the crash report records the setting.
Test hook: `PORT_GPU_BACKEND_RAW=<AuroraBackend value>` asks for any backend, also one this build cannot start (`6` = OpenGL ES),
which makes Aurora run its fallback path (window destroyed, next backend tried) as when a driver refuses Direct3D 12.
`PORT_ALLOW_CPU_ADAPTER=1` lets Aurora take a CPU device, which it skips otherwise: Mesa's lavapipe for the headless
Linux runs under Xvfb (`linux.md`), WARP on Windows (not tried).

Why it exists: a broken Direct3D 12 or Vulkan driver must not leave a player without a way to start the game (`crash-reports.md`,
"Vulkan start-up crash"). Every port feature that reads the
GPU (the flight recorder's compute read-back, the EFB copies, MSAA) is backend-neutral WebGPU; the surface format differs (BGRA8 on
D3D12, RGBA8 on Vulkan) and the flight recorder takes both. Flags: `--window WxH`, `--fullscreen`, `--windowed`,
`--aspect 4:3|wide|stretch`, `--gpu-backend auto|d3d12|vulkan|d3d11`, `--hud-anchor edges|center`, `--window-pos X,Y` (or `PORT_WINDOW_POS`), `--settings <file>`,
`--set key=value` (any key), `--settings-script "FRAME:key=value,..."` (a test hook: sets settings at game frames through the
setters a menu uses). Alt+Enter and F11 toggle fullscreen; the keyboard's Enter (START) is withheld from the game while Alt is
held (`port_PADRead`, `controller.c` is compiled with `PADRead` redirected). A scripted run (`--input-script`) keeps a neutral
virtual pad installed between its events, so a real keyboard or controller cannot change what the script does.

The settings menu (`settings-menu.md`, Graphics tab) is the UI of these keys. It is drawn by Aurora's ImGui integration on the
swapchain after the present blit, so it is outside everything this document describes: no GX state, no projection correction, no
HUD deferral or anchoring: the game's picture is the same with the menu never opened, opened and closed, and outside the menu's
windows while it is open. The store has a `flags` field (`PORT_SETTING_RESTART`), `port_settings_overridden` (a flag or variable forces
the value: the menu greys it out) and `port_settings_env_name`; `MAX_SETTINGS` is 192.

## Frame rate above 30 (`frame-rate.md`)

The corrections in this document (the widened projection, the render scissors, the HUD anchors, the deferred HUD batches) are all applied when the game submits
its tick, so they are part of the GX command stream that frame generation holds back and replays: a replayed frame has the layout of the tick it replays. They are therefore computed from the window size at the time of the tick: a window resized
during an interval shows the old layout for up to 33 ms. The projections of the HUD pass are not interpolated (see "Anchor changes", cause 1): pairing them by
order joined different anchors. `graphics.fps = display` turns VSync on (`port_display.c`, `read_settings`), and so does fullscreen: a fullscreen swapchain without VSync gets Aurora's
Mailbox present mode, and on Windows every present of that mode can wait about 25 ms for a free frame, which holds the game thread up and slows the logic below
30 ticks per second. With VSync a present costs about 0.5 ms. How the presents are spaced for each display: "Pacing" in `frame-rate.md`.

## Tools and diagnostics

| Switch | Effect |
|---|---|
| `PORT_TRACE_DISPLAY=1` | window, framebuffer and fullscreen on every resize with the display it is on; widescreen on/off; sub-viewports |
| `PORT_TRACE_HUD=<frame>[-<last>]` | every prim of the traced frames with its box, texture, anchor, why, and the function that drew it (needs the PDB next to the exe); then each group with its box, members, the anchor it was drawn at and the rule's |
| `PORT_TRACE_HUD_ANCHOR=1` | every group some of whose prims were drawn at another anchor than in the frame before, with its box, members and the function that drew its first prim; the exit summary counts changes and held prims always (`[port] HUD anchoring: ...`) |
| `PORT_TRACE_HUD_FLUSH=1` | each deferred batch, with what flushed it |
| `PORT_TRACE_BIGPRIMS=1` | every distinct screen-sized or very wide prim, once (how the fills and pictures were found) |
| `PORT_DEFER_HUD=1` | defers the HUD pass in every mode (a test of the deferral) |
| `PORT_VIEWPORT_SNAP=0` | no snapping of sub-viewports to whole pixels (for comparison; `lighting.md` cause 5) |

The `PORT_TRACE_*` and `PORT_DEFER_HUD` switches are read through `port_debug.h` and can be flipped while the game runs from the
menu's Developer tab. (`PORT_TRACE_HUD=<frame>` has a button for "the next frame" as well.) `PORT_TRACE_HUD_ANCHOR` is in the same list.

`yugioh_fk.exe --selftest` covers the settings store, the HUD rule on prim boxes that reproduce the battle HUD, composed scenes,
Alt+Enter and START, the anchor stability cases (a target marker touching a panel, a marker sweeping across all thirds with no anchor
change, an icon blinking at a window's edge, windows that touch for one frame, a window sliding into the middle, the HUD projections known
to frame generation; some need a window wider than 4:3) and the cursor (`test_hud_cursor`: the garrison screen's pulse over 100 frames,
the same pulse without the cursor mark reproducing the flip, a piece going with the window it overlaps or the nearest one it touches,
a lone piece).

Worth checking after a change: in a 1280x960 window `--aspect 4:3`, `--aspect wide` (nothing to widen) and `--aspect stretch` must give
pixel-identical screenshots; live changes while the battle demo runs (`--settings-script`: window sizes, the three modes, fullscreen on
and off; `PORT_TRACE_DISPLAY=1` prints the display a fullscreen window opened on).

## Not verified

* The THP movie draws its frame with `GXBegin` outside the prim layer; in a 16:9 window it is the 4:3 picture in the middle with black
  bars. Scene 10, the debug movie viewer, was not run widescreen.
* No screenshot of a unit label or icon above a 3D unit in the map (icon mode shows the 2D map); markers use the centre mapping
  by construction.
* Aspect ratios: 16:9 (windowed 1600x900 and fullscreen 1920x1080 on the second monitor), 21:9 (2200x900, battle demo only),
  4:3 and the taller-than-4:3 fallback in a 1000x700 window. 32:9 and portrait windows were not run.
* High-DPI scaling (`SDL_WINDOW_HIGH_PIXEL_DENSITY`): the window size settings are SDL window units, the framebuffer follows the
  pixel size; not run on a scaled display.
* The anchoring thresholds (+-110, 540, 600) come from the scenes of the first mission and the menus; scenes of later missions
  (shops, other battle layouts) may have a window that straddles a third.
* A first-person check of how it feels: the pillarboxed menus and pictures are a design choice (aspect kept); filling the bars
  (a blurred copy of the picture, an extended background) is possible later.
* Linux and macOS builds: on Linux `port_symbol_name` and the call-chain helper use `dladdr()`/`backtrace()` (`crash_handler_posix.c`;
  only functions the executable exports have names, static ones print `?`); the PrintWindow screenshot (`--shot`, F12) is Windows
  only and writes nothing elsewhere (`linux.md`). macOS: none of them.

## Files

`src/port_settings.c/.h` (store), `port_display.c/.h` (window, modes, events, script), `port_display_gx.c/.h` (projection
hook, HUD rule), `port_widescreen_game.c` (culling, the selection-cursor bracket), `include/port_hud_barrier.h`, `gxstate_host.c` (deferral),
`include/dolphin/gx.h` and `port_gx3d.h` (shims, barriers), `port_selftest_display.c`, `port_input.c` (`port_PADRead`,
scripted pad), `crash_handler.c` (`port_symbol_name`, `port_stack_addresses`).
