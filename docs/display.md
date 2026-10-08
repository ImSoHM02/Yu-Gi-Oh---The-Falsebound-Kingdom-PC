# Display: resolution, widescreen and HUD anchoring (WIP, paused 2026-10-08)

Status: research only, no code written yet. This file records what was found so far and where to continue.
Branch `worktree-agent-a833bd8e002d71673`, forked from `a54a6c1`.

## Aurora's mapping of the game's 640x480 space (read from the Aurora checkout, commit as in `build/port-eval/aurora`)

* The game draws in a "logical" 640x480 space. `VIConfigure(rmode)` (HSD calls it in `video.c`) sets Aurora's logical
  framebuffer size (`vi::configured_fb_size()`, default 640x480; `GXNtsc480IntDf` is 640x480).
  HSD's `setupNormalCamera` (`src/sysdolphin/baselib/cobj.c`) scales camera viewports by `rmode->fbWidth / 640` and
  `efbHeight / 480` (identity for 640x480).
* The content framebuffer (EFB texture, `g_frameBuffer` in `lib/webgpu/gpu.cpp`) is sized by `window::get_window_size()`:
  `fb_width/fb_height` = native window pixels, unless `g_frameBufferAspectFit` (fit the logical aspect, 4:3) or
  `g_frameBufferScale` (VISetFrameBufferScale) is set. The present pass blits it to the swapchain with
  `calculate_present_viewport` (aspect-preserving, centred, bars cleared black).
* Viewport policy, `AuroraSetViewportPolicy(policy)` (`include/dolphin/gx/GXAurora.h`, applied on the next `aurora_update`):
  * `AURORA_VIEWPORT_FIT` (enum value 0 and the initial `viewportPolicy`): content framebuffer is the largest 4:3 rectangle
    that fits the window, logical viewports and scissors scaled uniformly. This is the pillarbox mode, native resolution,
    nothing else needed. NOTE: until `update()` sees a pending policy `g_frameBufferAspectFit` stays false, so with no call
    at all the content framebuffer is the whole window and the logical rectangles are stretched non-uniformly (the game is
    probably distorted at 16:9 right now; confirm by running it).
  * `AURORA_VIEWPORT_STRETCH`: content framebuffer = whole window; logical viewport/scissor scaled by (W/640, H/480).
    This is the base for widescreen (Hor+).
  * `AURORA_VIEWPORT_NATIVE`: GX viewport/scissor/copy rectangles are used as native pixels (port would convert everything).
* `GXSetViewport` / `GXSetScissor` are cached and mapped in `lib/gx/gx.cpp` (`map_logical_viewport`, `map_logical_scissor`).
  Overrides in native pixels: `GXSetViewportRender`, `GXSetScissorRender`; `GXSetProjectionFull` loads an arbitrary 4x4.
* EFB to texture copies (`GXCopyTex`, `lib/dolphin/gx/GXFrameBuffer.cpp`): in FIT and STRETCH the source rectangle is mapped
  like a scissor (native pixels) and the destination texture is created at the scaled size (`scale_copy_dst`), so
  copies, snapshots and shadow maps come out at native resolution and stay consistent with the viewport mapping.
  `GXCopyDisp`, `GXSetDispCopy*` are no-ops (present is `aurora_end_frame`).
* Window: `AuroraConfig.windowWidth/windowHeight/startFullscreen` exist (default 1280x960, minimum 640x480, resizable);
  runtime: `VISetWindowFullscreen(bool)`, `VIGetWindowFullscreen`, `VISetWindowSize`, `VICenterWindow`, `VISetFrameBufferScale`.
  `port/src/pc_main.c` currently sets only `windowPosX/Y`.

## What the game does with them (decomp, `src/`)

* Cameras are HSD cobjs (`camera.c`): the 3D camera is `PROJ_FRUSTUM` (`cam_desc_3d`, viewport/scissor 0,0,640,480), the HUD
  camera is `PROJ_ORTHO` (`cam_desc_hud`: top 240, bottom -240, left -320, right 320). `makeProjectionMtx` builds the matrix and
  `GXSetProjection` is called after `GXSetViewport`/`GXSetScissor` in all three setup routines (normal, top half, bottom half),
  so a port shim on `GXSetProjection` sees perspective (type GX_PERSPECTIVE: x scale in `m[0][0]`, offset in `m[0][2]`) and
  orthographic (`m[0][0]`, `m[0][3]`) matrices. `fn_800933BC` reports a camera aspect (4/3 default) to callers.
* 2D prims (`gxstate.c`): every HUD prim goes through `fn_800A0C3C` (draw now). In the HUD pass `flush_pass(0)` does NOT walk
  the ordering table, so HUD prims are drawn immediately in call order; the 3D pass (`flush_pass(1)`) walks queued prims
  (billboards, trails, effect quads; commands of type 8/9 switch 3D/2D). `port/src/gxstate_host.c` already wraps
  `fn_800A0C3C` (and `fn_800A0A5C`, `fn_800A0BE4`), the natural place for per-prim classification and for re-issuing
  the HUD projection with a different anchor. Positions are in HUD units (x -320..320, y -240..240); the rectangle prim (type 7)
  carries two corners, others carry vertex positions in the data area.
* EFB copies in the game: `fn_8009F260` (`gxstate.c`, `GXSetTexCopySrc(0,0,w,h)`; slot 0 is the pause/disc-error snapshot,
  drawn by `draw_snapshot_quad` in `port_loop.c` as a full-screen quad of -320..320, slots 1 to 3 are 640x480 scratch targets,
  prim flag bit 14 copies the EFB before a prim), `shadow.c` (shadow map camera with its own viewport/scissor of the texture
  size, then `GXCopyTex`), `tobj.c:1601` (`HSD_TObj` EFB capture), `light.c:879`. Render-to-texture passes must not get the
  widescreen projection compensation (the copy undoes the stretch by itself); the snapshot quad must cover the whole screen.
* No frustum culling code was found in `src/sysdolphin` or `src/game` (grep for frustum/cull gives only GX cull-mode state and
  the shadow camera; `model.c:1058` "culls what is not visible" in the queued model draw still has to be read).
  Game-side world to screen projection for HUD markers (damage numbers, cursors) has not been looked at yet.

## Plan (not started)

1. New port module `port/src/port_display.c/.h`: display settings (window size, fullscreen, aspect mode pillar|wide, settings file),
   applied through `AuroraConfig` at start and `AuroraSetViewportPolicy` (FIT for pillarbox, STRETCH for wide).
   Flags `--window WxH`, `--fullscreen`, `--aspect 4:3|wide`, Alt+Enter toggle (SDL event watch or the port's input layer),
   optional settings file. Check what the unmodified game looks like at 1920x1080 first (suspected stretch, see above).
2. Shims in `port/include/dolphin/gx.h` (same pattern as `port_GXSetChanMatColor`; `port_gx3d.h`'s `pgx_` wrappers will call
   them because the shim defines the redirect before including `port_gx3d.h`): `port_GXSetProjection`, `port_GXSetViewport`,
   `port_GXSetScissor`. In wide mode: map the logical rectangle in x as `x' = a*x + c` (a = (4/3)/(W/H), c by anchor),
   and scale the projection x row by k = a * w_game / w_remapped (k = a for full-width viewports, k = 1 for anchored sub-viewports).
   Re-send the base projection when the viewport changes so the call order does not matter.
3. HUD anchoring in the `fn_800A0C3C` wrapper: classify the prim (full-screen quads stretch, left third left, right third right,
   else centre), keep groups together (a window's frame, fill and text must share one anchor; probably by spatial
   overlap with the previous prim's group), override table per scene; re-issue the HUD ortho projection with `x' = a*x + c`.
   First collect data: add a `PORT_TRACE_HUD` trace of all HUD prims (bbox, texture, flags) per scene.
4. Screenshots per scene at 4:3 (1440x1080) and 16:9 (1920x1080 on the second monitor, `PORT_WINDOW_POS=2080,100`, `--mute`),
   contact sheets, before/after for the HUD rule; regression runs (`--selftest`, census, 30,000 frame story soak).

## State of the work when paused

* Worktree `<project>\.claude\worktrees\agent-a833bd8e002d71673`, no source changed.
* Build dir `<home>/AppData/Local/Temp/ps/fbkm` configured and `yugioh_fk.exe` built from `a54a6c1` (log
  `<home>/AppData/Local/Temp/ps/fbkm_logs/build1.log`, `BUILD_EXIT=0`). Rebuild with
  `python port/tools/pcbuild.py --build-dir <home>/AppData/Local/Temp/ps/fbkm --aurora <aurora> --dol <main.dol> build yugioh_fk`.
* Nothing has been run or screenshotted yet. Not verified: everything above about Aurora was read from source, not observed.
