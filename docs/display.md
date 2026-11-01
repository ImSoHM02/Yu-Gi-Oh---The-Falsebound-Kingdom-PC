# Display: resolution, widescreen and HUD anchoring (2026-10-09)

State: the game renders at the native resolution of the window at any size, keeps its 4:3 picture centred with black
bars (default), or fills a wider window with a Hor+ 3D view and an anchored HUD (`--aspect wide`). Window size, fullscreen,
aspect mode and HUD placement are settings in one store (`port_settings.c`) that a menu can change while the game runs.
No Aurora patch, no decomp edit: everything is in `port/`.

## What the game and Aurora do with 640x480

* The game draws in a logical 640x480 space. HSD's camera set-up (`cobj.c`) scales the viewport by the render mode's width
  and EFB height over 640x480 (identity here: `GXNtsc480IntDf`), calls `GXSetViewport`, `GXSetScissor` and finally
  `GXSetProjection`. The 3D camera is `PROJ_FRUSTUM` (`camera.c`, `cam_desc_3d`), the HUD camera `PROJ_ORTHO` (-320..320 by
  240..-240). 2D prims (`gxstate.c`) are positioned in those HUD units.
* Aurora (`lib/gx`, `lib/window.cpp`, `lib/webgpu/gpu.cpp`) renders into a content framebuffer whose size follows the window and
  presents it with an aspect-preserving blit. `AuroraSetViewportPolicy` chooses how the logical rectangles map onto it:
  `FIT` (the largest 4:3 rectangle of the window, uniform scale), `STRETCH` (the whole window, x and y scaled separately),
  `NATIVE` (rectangles are native pixels). Before this task nobody called it, so the content framebuffer was the whole window
  and the 4:3 picture was stretched (the policy variable says FIT but the framebuffer is only fitted once the call is made).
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

## The projection hook (3D, goal 3)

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
  **It is snapped to whole framebuffer pixels** (2026-10-11, `port_display_snap_viewport`): Aurora maps a viewport by a float scale but rounds scissors and copy rectangles outwards, so at
  framebuffer sizes where `512 * width / 640` or `512 * height / 480` is not a whole number (853x480, 1366x768, 1706x960, 3413x1920 = 4x internal resolution at 16:9, ...) the
  shadow map's last pixel column and row were never drawn and the battle scenery beyond the map came out black (`lighting.md`, cause 5). The viewport goes to Aurora widened to pixel
  borders (left and top down, right and bottom up); one already on pixel borders is unchanged (the default 4:3 window, 1280x720, 1920x1080: pixel-identical to before).
  `PORT_VIEWPORT_SNAP=0` turns it off. Self test: 3 checks.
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

**The map cursor's box (changed 2026-10-11, `mouse.md`).** The map scene confines its pointer to a screen box of +-230 by (-150..50)
(`map.c` `map_pointer_update`, `screen_x`) and scrolls the camera when the pointer reaches the box, so on a widescreen display the pointer never
went into the extra width. The four limits of `map_pointer_update` are now variables of the port on PC (`MAP_PTR_X_MAX` and friends, a small `TARGET_PC` edit, the
GameCube object unchanged byte for byte): the pad's box is the game's own on a 4:3 picture and `230 / a` (306.7 at 16:9) on a wider one, so the stick reaches
the same share of the wider screen and the camera still scrolls at the box's edge; the mouse moves the pointer anywhere on the visible screen (view-space x
from -320/a to 320/a), and scrolls the map from an edge band instead of the box (`mouse.md`). `a` is the factor above (`port_display_wide_factor`; the mouse mapping
computes the same number from the window size). Also not changed: world-to-screen
projections that place HUD markers and damage numbers (`hud.c` `map_world_to_screen`, `battle.c` `battle_draw_portrait_cell` callers): they compute HUD
coordinates with focal length 633, which is exactly the centre mapping below, so a marker stays on its 3D object.

## The HUD (goal 4)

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
   Exceptions (2026-10-11, "Anchor changes" below): a prim drawn over a 3D object (the battle's target markers) is `track` and in no group, and an anchor
   change is drawn only when the rule gives it two frames in a row. A piece of the selection cursor (2026-10-14) goes with the window it is on, adds nothing to
   that window's box and never joins two windows.
4. **Per-screen overrides.** The card menu (scenes 1 and 2: the team editor puts 3D previews of monsters into its frames, placed
   for 4:3 by a camera the HUD cannot move) and the story and event scenes (5: portrait frame, text and picture belong together)
   are always `center`. `display.hud_anchor = center` makes every scene `center`.

Why groups and not single prims: the title logo is five overlapping prims whose centres fall in three different thirds; the
battle HUD's panels are nine-slice frames, text and icons; a naive per-prim rule tears them apart (the first version did, and
the clusters of the previous frame had the same problem while a window slides in).

**The mouse asks where a window went (2026-10-11).** `port_display_hud_anchor_at(x0, y0, x1, y1)` (`port_display_gx.c`) returns the anchor the last drawn HUD pass gave to the cluster that overlaps a box (prim units: x -320..320 and y -240..240 down, the screen's centre is the origin; CENTER when nothing is anchored: 4:3, composed scenes, `hud_anchor = center`). The mouse's menu layouts (`mouse.md`, `port_mouse_ui.c`) use it to place the pointer in the screen units of the window it is over: a left or right anchored window is moved by `320 / a - 320` view units to the screen's edge. The clusters of the previous pass are kept for this.

### Anchor changes (2026-10-11): why parts of the HUD jumped sideways, and what keeps them still

The user saw parts of the 2D interface jitter sideways in battles and menus (16:9, `hud_anchor = edges`, `graphics.fps = 144`). Three causes were found and
fixed; the first is the one that made it constant. A fourth, found later in the garrison screens, is below.

1. **Frame generation interpolated between two anchors** (only above 30 frames per second). The HUD layer sends one orthographic projection per anchor
   change in the HUD pass (left, centre and right differ only in the x translation, `+-(1 - a)`). Frame generation pairs a tick's projection writes with the
   previous tick's by their order (`frame-rate.md`, "Pair"), and the number of anchor changes differs from tick to tick whenever a HUD item appears, goes or
   crosses a third. Then the k-th projection of one tick (say the right anchor) was paired with the k-th of the tick before (the centre one) and the
   in-between presents drew whole panels at blends between the two places: the battle panels slid 135 to 266 pixels (at 800 wide) towards the middle
   and back, several times a second. Measured in a challenge battle at 144 fps with the flight recorder: 16 and 41 of about 560 in-between presents had the
   panels somewhere else than at the end of their tick; the user's own recording of the title menus (`fbk64/flight/20261011_124750`, ticks 2258-2343) shows
   the same pairs (`proj_pairs.py` below). **Fix:** the display layer records the projections it sends for the HUD pass (`port_display_hud_projection`, the
   six XF parameters, a table of the 16 latest) and `make_interp` in `port_framegen.c` does not interpolate a pair when either side is one of them (the HUD
   steps at 30 Hz by design, `frame-rate.md`). Other orthographic cameras (the battle's shadow cameras, which move each tick) are still interpolated, and since 2026-10-11 so are the texture matrices of the shadow receivers that read what those cameras render (`frame-rate.md`, "Shadows"). After:
   0 and 0 presents with the panels displaced (the 5 left in the second recording are the worm's pink skin in the measured band, shift 0).
2. **Target markers took an anchor** (at every rate). The battle's target markers (`battle_draw_portrait_cell`, placed with focal length 633 over a monster: the centre
   mapping of the widened 3D view) were grouped and anchored like windows, so a marker that crossed a third as the camera turned jumped 107 units away from its
   monster (11 times in one challenge battle). **Fix:** the existing PC hook after the draw (`port_battle_marker_note`, `battle.c` `battle_draw_hud`) calls
   `port_hud_track_last_prim` with the marker's box; the deferred prim with exactly that box gets `PortHudPrim.track`, is drawn `track` (the centre mapping, not
   clipped to the 4:3 area) and is kept out of the groups. No decomp file changed. The mouse maps markers with `track` too.
3. **One-frame merges** (at every rate). In the map's menus a text window that opens or closes grows into its neighbours for one frame; the windows then form
   one group wider than 540 units, the rule says centre, and every window on that side was drawn in the middle for that frame (3 such flip-backs in the mouse
   flows, e.g. `menus2` frame 8067). **Fix ("one frame of patience", `port_display_hud_assign`):** each prim remembers where it was drawn; the prim of the next
   frame is matched to the previous frame's prim whose box overlaps it most (intersection over union at least 30 percent, boxes grown by one unit so lines
   count). A group whose matched prims mostly get an anchor that is new for them (neither where they were drawn nor what the rule proposed for them the frame
   before) waits a frame: every prim is drawn where it was (a prim new on the screen goes with the nearest prim of its group that was there), so a merged group
   falls apart into its old windows for that frame. If the rule says the same next frame, the group moves. A real change (a window slid across a third, a
   new screen) is drawn one frame (33 ms) later; a prim with no match takes the rule at once; the memory is cleared when the scene changes. The hysteresis of
   the rule (-110 / -80) now compares with the groups of the previous HUD pass instead of the previous deferred batch (the same while a pass is one batch).
   A first version held prims one by one and tore sliding menu entries (some letters held, some not); the decision is per group for that reason.

4. **The selection cursor bridged two windows** (at every rate; the map's REPLENISH and HEALING garrison screens; found by the mouse flows, fixed 2026-10-14). The
   garrison screen has a window at the left edge (the base and its tiles, box (-307,-224)-(70,224)) and one at the right (the supply unit's message, (-16,-152)-(304,4)),
   8 units apart. The tile cursor (`hud_draw_tile_cursor`) draws two square pieces just outside the selected rectangle, 16 units, or 18 on the frames where the frame counter
   modulo 20 is above 12 (7 of every 20; `decomp/docs/game-engine.md`, 2.4). The right piece reaches x = -19 at 16 and -17 at 18, and the right window's frame starts at -16: at
   18 it came within the 2 units of touch margin. The two windows became one group of 541 prims, 613 units wide (more than 540: `center`), so for those 7 frames (and one more
   for the frame of patience, which holds a group for one frame only) everything on the screen, windows, text, tiles and the unit's picture, was drawn in the middle and
   then at the edges again, every 20 frames. `PORT_TRACE_HUD=<frame>-<last>` showed it: the prim lists of two frames differ only in the pieces' boxes (`hud_draw_tile_cursor`
   callers, 16 -> 18 units); `PORT_TRACE_HUD_ANCHOR` showed the merged group. The mouse's hit tests follow the last drawn frame, so a click right after a flip landed on
   the other state's window (the `facility2` flow had to wait for a settled anchor, `settled_at`, which is gone now).
   **Fix:** the display layer knows which prims are the cursor's. `CMakeLists.txt` compiles `hud.c` with the definition renamed to
   `port_hud_cursor_orig`, and the one function every caller reaches, `hud_draw_tile_cursor` in `port_widescreen_game.c`, brackets the original with
   `port_display_hud_cursor_begin/_end`; the prims submitted in between carry `PortHudPrim.cursor` (set in `gxstate_host.c`, `prim_hud_info`). `port_display_hud_assign`
   keeps those boxes out of the touch sweep, then attaches each to the window it overlaps most (the nearest one within the margin when it overlaps none, a group of its own
   when it touches nothing: `attach_cursor`), so a piece never joins two windows, and leaves it out of its window's box (the pulse moved the box's edge by 2 units and the
   box's centre feeds the thirds rule). No decomp source changed. A first version gave every window an identity and joined two established windows only after 12 frames of
   contact: it fixed this screen but changed 484 passes elsewhere (the title menu's letters and sliding words, the map's sliding windows, battle panels: they re-touch while
   they animate and tore for 12 frames), so it was dropped; the cursor is the one decoration known to pulse into a neighbour.
   Measured with 60 consecutive captures per screen (16:9, 1600x900; contact sheets in `%LOCALAPPDATA%/Temp/ps/reference/hudflip_review/`, not in the repository): before,
   the garrison windows stood at the edges in 36 frames, in the middle in 21 and in the one-frame hold in 3 (the `manch` state of the autoplay line), and 6 of the 59 changes
   between captures moved more than 5 percent of the pixels (up to 41 percent); after, all 60 frames at the edges and no change above 0.1 percent, for REPLENISH and for HEALING.
   Nothing else moved: a hash of every prim's anchor in every HUD pass of 13 mouse flows (title, hub, map and its base menu, unit list, pause, info, build window, trader,
   Team Make Up, challenge mode with its battle, battle camera and INFO; 27,686 passes at 16:9 outside `facility2`) is identical with and without the fix; in
   `facility2` the passes differ only from the first frame of the REPLENISH list on. 4:3 and `stretch` do not run the grouping at all (the deferral is off), so they cannot change; the flows' 4:3 screenshots
   differ from run to run by capture timing even with one build.

Measured in the seven mouse flows (map, menus, order, capture, hub, menus2, info) plus the challenge flow, 16:9, with `PORT_TRACE_HUD_ANCHOR=1`: anchor changes that
went back within 3 frames on an overlapping box: 3 before, 0 after (`flipbacks.py`); what is left are single changes (a menu entry sliding across a third, a
window opening). Steady layouts are unchanged: the title and the battle demo at 16:9, 4:3 and stretch (paced, `PORT_SEED=1`, frames 400-2700) and the map
menu flow's screenshots are pixel-identical with the build before this work.

Still possible: a group that changes its anchor and back with two or more frames in between (a window that slides across a third and returns) moves twice,
as the rule says; a HUD item tied to a 3D object other than the target markers (none found in the first mission, the challenge battle or the map) would still
be grouped. The title's menu entries jump to the edge they slide towards when they cross a third (`title_draw_image`): that is the rule, unchanged.

### Deferral and barriers (how the groups are known in time)

Prims of the HUD pass are drawn the moment the game submits them, but a group is only complete when the pass is. So with
widescreen and edge anchoring on, `gxstate_host.c` copies each prim (as long as `gfx_draw_prim` reads it: the layout arithmetic of
that function, or the prim's tag, whichever is more; 0x200 at most) into a batch and draws the batch, in order, when something else needs the
screen. The cached state setters that game code calls between prims (line width, colour and alpha update, depth mode, dither)
are queued in the batch as commands and replayed in order. Everything else that draws or changes GX state runs
`port_hud_barrier()` first (`include/port_hud_barrier.h`): the GX shims, the 37 traced GX wrappers in `port_gx3d.h`,
`GXBegin`, display lists, EFB copies, `gfx_begin_frame`, `gfx_end_frame`, `gfx_invalidate_hsd_state`, `gfx_set_2d_state` and the pass boundaries
(`port_loop.c` marks the 3D passes and the HUD pass with `port_display_set_pass`). In the first story mission the whole HUD pass of
the map and of a battle is one batch (about 550 prims); `PORT_TRACE_HUD_FLUSH=1` prints each batch with what flushed it. The
line-width setter splitting the batches (map scene, `hud.c` `hud_draw_trail`) was found that way.

A debug switch, `PORT_DEFER_HUD=1`, defers the HUD pass in every mode. Frames of the first story that are deterministic
(title, menus, story pictures and dialogue: 12 of the screenshot set) are pixel-identical with and without it. Runs of the game
are not frame-identical past the first mission scenes even without the switch (two runs of the same build differ in the
animation phase of the map and the battle), so the map and battle HUD were compared by eye and by difference images
(differences only in animated parts), not by identity.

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
| `graphics.backend` | `auto` (default), `d3d12`, `vulkan`, `d3d11`: the graphics API (2026-10-21, "Graphics API" below) | at start (`PORT_SETTING_RESTART`: `AuroraConfig.desiredBackend`) |

Nothing needs a restart except the initial window position, the MSAA setting and the graphics API.

### Graphics API (`graphics.backend`, 2026-10-21)

Aurora starts Dawn on the first backend that gives it a window surface, an adapter and a device, in the order Direct3D 12, Vulkan,
Direct3D 11 (Null last). `graphics.backend` (`--gpu-backend auto|d3d12|vulkan|d3d11`, `PORT_GRAPHICS_BACKEND`) puts one backend
first; if it does not start, Aurora goes on through its own order, so a wrong choice never leaves the game without a picture. The
Graphics tab lists it (restart needed) and its "Current state" line names the backend in use; the crash report records the setting.
Test hook: `PORT_GPU_BACKEND_RAW=<AuroraBackend value>` asks for any backend, also one this build cannot start (`6` = OpenGL ES),
which makes Aurora run its fallback path (window destroyed, next backend tried) as when a driver refuses Direct3D 12.
`PORT_ALLOW_CPU_ADAPTER=1` (2026-10-31) lets Aurora take a CPU device, which it skips otherwise: Mesa's lavapipe for the headless
Linux runs under Xvfb (`linux.md`), WARP on Windows (not tried).

Why it exists: on 2026-10-21, after an AMD driver update and before a restart, `D3D12CreateDevice` failed with
`DXGI_ERROR_UNSUPPORTED`, Aurora fell back to Vulkan and the process then called a null function pointer inside Aurora's own start-up
(after "Using surface format", before Aurora's pipeline cache line: the copy and resample pipelines and the first swapchain
configuration, Aurora, Dawn and driver code only). With the driver healthy again Vulkan, chosen directly or reached through the
fallback, runs the self test, the title and the map (`crash-reports.md`, "Vulkan start-up crash"). Every port feature that reads the
GPU (the flight recorder's compute read-back, the EFB copies, MSAA) is backend-neutral WebGPU; the surface format differs (BGRA8 on
D3D12, RGBA8 on Vulkan) and the flight recorder takes both. Flags: `--window WxH`, `--fullscreen`, `--windowed`,
`--aspect 4:3|wide|stretch`, `--gpu-backend auto|d3d12|vulkan|d3d11`, `--hud-anchor edges|center`, `--window-pos X,Y` (or `PORT_WINDOW_POS`), `--settings <file>`,
`--set key=value` (any key), `--settings-script "FRAME:key=value,..."` (a test hook: sets settings at game frames through the
setters a menu uses). Alt+Enter and F11 toggle fullscreen; the keyboard's Enter (START) is withheld from the game while Alt is
held (`port_PADRead`, `controller.c` is compiled with `PADRead` redirected). A scripted run (`--input-script`) now keeps a neutral
virtual pad installed between its events, so a real keyboard or controller cannot change what the script does (an
attached controller had moved menu cursors in two runs).

The settings menu (`settings-menu.md`, Graphics tab) is the UI of these keys. It is drawn by Aurora's ImGui integration on the
swapchain after the present blit, so it is outside everything this document describes: no GX state, no projection correction, no
HUD deferral or anchoring. A title screen at 16:9 (HUD anchored) and at 4:3 is pixel-identical with the menu never opened, and
after it was opened and closed; with it open, every pixel outside the bar and the settings window is identical too. The settings
store gained a `flags` field (`PORT_SETTING_RESTART`), `port_settings_overridden` (a flag or variable forces the value: the menu
greys it out) and `port_settings_env_name`; `MAX_SETTINGS` went from 96 to 192 (the controls tab adds about 45 keys).

## Frame rate above 30 (2026-10-09, `frame-rate.md`)

The corrections in this document (the widened projection, the render scissors, the HUD anchors, the deferred HUD batches) are all applied when the game submits
its tick, so they are part of the GX command stream that frame generation holds back and replays: a replayed frame has the layout of the tick it replays (checked
pixel for pixel at 16:9, `--aspect wide`, in the battle demo). They are therefore computed from the window size at the time of the tick: a window resized
during an interval shows the old layout for up to 33 ms. The projections of the HUD pass are not interpolated (see "Anchor changes", cause 1): pairing them by
order joined different anchors. `graphics.fps = display` turns VSync on (`port_display.c`, `read_settings`), and so does fullscreen: a fullscreen swapchain without VSync gets Aurora's
Mailbox present mode, and on Windows every present of that mode waited about 25 ms for a free frame, which held the game thread up and slowed the logic to 25.8 ticks per
second (measured on the development machine's 59 Hz second monitor). With VSync a present costs 0.5 ms. How the presents are spaced for each display: "Pacing" in `frame-rate.md`.

## Tools and diagnostics

| Switch | Effect |
|---|---|
| `PORT_TRACE_DISPLAY=1` | window, framebuffer and fullscreen on every resize with the display it is on; widescreen on/off; sub-viewports |
| `PORT_TRACE_HUD=<frame>[-<last>]` | every prim of the traced frames with its box, texture, anchor, why, and the function that drew it (needs the PDB next to the exe); then each group with its box, members, the anchor it was drawn at and the rule's |
| `PORT_TRACE_HUD_ANCHOR=1` | every group some of whose prims were drawn at another anchor than in the frame before, with its box, members and the function that drew its first prim; the exit summary counts changes and held prims always (`[port] HUD anchoring: ...`) |
| `PORT_TRACE_HUD_FLUSH=1` | each deferred batch, with what flushed it |
| `PORT_TRACE_BIGPRIMS=1` | every distinct screen-sized or very wide prim, once (how the fills and pictures were found) |
| `PORT_DEFER_HUD=1` | defers the HUD pass in every mode (a test of the deferral) |
| `PORT_VIEWPORT_SNAP=0` | no snapping of sub-viewports to whole pixels (the old behaviour, for comparison; `lighting.md` cause 5) |

The `PORT_TRACE_*` and `PORT_DEFER_HUD` switches are read through `port_debug.h` now and can be flipped while the game runs from the
menu's Developer tab; their meaning is unchanged. (`PORT_TRACE_HUD=<frame>` has a button for "the next frame" as well.) `PORT_TRACE_HUD_ANCHOR` is in the same list.

Measurement scripts of the jitter work (outside the repository, `build/cw/worker_tools/hud_jitter/` of the main checkout): `proj_pairs.py <pairs.bin>` lists the
projection pairs of a flight recording and counts HUD projections that frame generation interpolated across a change of the translation (0 since the fix: such
pairs now show as status 1); `hud_shift.py <flight folder>` measures, for every in-between present, whether the battle panels are where the tick's last present has
them (column profile of the panels' pink, best shift); `flipbacks.py <logs>` counts anchor changes that went back within N frames in `PORT_TRACE_HUD_ANCHOR` logs.

`yugioh_fk.exe --selftest` has 45 more checks (settings store, the HUD rule on prim boxes that reproduce the battle HUD, composed
scenes, Alt+Enter and START): 281 pass, 0 fail. The anchor stability work (2026-10-11) added 10 more, plus 2 that need a window wider than 4:3 (a target
marker touching a panel, a marker sweeping across all thirds for 60 frames with no anchor change, an icon blinking at a window's edge, windows that touch for one
frame, a window sliding into the middle, a window moving elsewhere, the HUD projections known to frame generation): 789 pass with an empty settings file, 790
with a copy of the user's (windowed), 0 fail.
The cursor fix (2026-10-14) added 7 (`test_hud_cursor`: the garrison screen's pulse over 100 frames, the same pulse without the cursor mark reproducing the flip, a piece goes
with the window it overlaps and with the nearest one it touches, a piece sticking out of a window does not move the window's anchor, a lone piece): 1,292 pass with an empty settings file
(1,285 before), 0 fail.

## Checks that were run

* `--selftest`: 281 checks, 0 failures. `pcbuild.py census`: nothing missing.
* 4:3 is the old picture: in a 1280x960 window `--aspect 4:3`, `--aspect wide` (nothing to widen, correction off) and
  `--aspect stretch` (what the game did before any policy call) give pixel-identical screenshots of the title, the menus, the
  hero select, a dialogue scene and the story map.
* A 38,500-frame random-input story soak (30,000 frames of random pad input after the first mission's map) in `--aspect wide`
  1600x900: no crash, final scene the map, 10.6 million prims through the deferral.
* Live changes while the battle demo runs (`--settings-script`): window 1600x900 -> 1000x700 -> 2200x900, `4:3` -> `wide` ->
  `stretch`, fullscreen on and off. Fullscreen opened on the second monitor every time (`PORT_TRACE_DISPLAY=1` prints the display
  id and bounds: `display 2 bounds 1920,0 1920x1080`); a fullscreen start with `--window-pos 2080,100` lands there too.
  Dragging a window edge by hand was not done; SDL reports it through the same resize event.
* The deferral (above): 12 deterministic frames pixel-identical with `PORT_DEFER_HUD=1` and without; the rest by eye.
* No decomp or Aurora file changed (`git diff --stat` of `decomp/src/`, `decomp/include/`, `decomp/config/`, `decomp/tools/`, `decomp/docs/` is empty).

## Not verified

* The THP movie (the title's opening movie, since 2026-10-09; scene 10, the debug viewer, was not run) draws its frame with `GXBegin`
  outside the prim layer. In a 16:9 window (1600x900) the movie is the 4:3 picture in the middle with black bars (checked); the quad
  is not stretched.
* No screenshot of a unit label or icon above a 3D unit in the map (icon mode shows the 2D map); markers use the centre mapping
  by construction. Hits and effects are missing anyway (effect modules are stubs).
* Aspect ratios: 16:9 (windowed 1600x900 and fullscreen 1920x1080 on the second monitor), 21:9 (2200x900, battle demo only),
  4:3 and the taller-than-4:3 fallback in a 1000x700 window. 32:9 and portrait windows were not run.
* High-DPI scaling (`SDL_WINDOW_HIGH_PIXEL_DENSITY`): the window size settings are SDL window units, the framebuffer follows the
  pixel size; not run on a scaled display.
* Fullscreen was only used on the second monitor of the development machine (never on the primary one); behaviour with one
  monitor is Aurora's/SDL's borderless fullscreen.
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
