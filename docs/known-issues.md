# Known issues (PC port)

Problems found by playing, with what is known and what a fix needs. Newest first. Move an entry to the doc of the
area that fixes it once it is fixed.

## 2026-10-11: flight recorder: crash in the collector thread at teardown - FIXED (2026-10-11), to check on the user's screen

**What happened.** One crash in the flight recorder's collector thread (`port_flight.cpp:250`, a `memcpy` into an entry's pixels) while the recorder was being torn down.

**Cause and fix** (`flight-recorder.md`, "Teardown"). An entry whose capture was queued but whose render-thread task had not run yet looked free to the ring; switching the recorder off, a change of
the frame size and the shutdown freed entries that the render thread, a map callback or the collector still wrote to. `Entry::inflight` now keeps an entry alive until the last step of its capture
is done; shutdown synchronises the render thread and drains the read-backs before anything is freed. The new toggle self test crashed the old code three runs out of three (access violation in
`collector_main`) and passes on the new one; 12 shutdowns with captures in flight, switching off during a save, and exit while recording are covered too.

**Check on your screen.** Record, toggle the recorder off and on in the Developer tab many times (also while frame generation runs at 144 Hz), then quit while it records: no crash and no
`crash/` report.

## 2026-10-11: battle UI jitters back and forth in widescreen (user report) - FIXED (merged 2026-10-11), to check on the user's screen

**What happened.** In battles and menus, parts of the 2D interface constantly jumped back and forth sideways. The user's settings:
`display.aspect = wide`, `display.hud_anchor = edges`, `graphics.fps = 144`.

**Causes found** (details, numbers and the fixes in `display.md`, "Anchor changes"):
1. **Frame generation (above 30 fps), the constant one.** The HUD pass sends one projection per anchor (left, centre, right); frame generation
   paired projections by their order in the tick, and their number changes whenever a HUD item appears or moves, so the in-between frames
   drew panels at blends between two anchors (battle panels 135-266 px away from their place, several times a second; seen in the user's
   own title-menu recording too). Fixed: the HUD's projections are not interpolated (`port_display_hud_projection`, `make_interp`).
2. **Target markers anchored like windows** (every rate): a marker crossing a third as the camera turned jumped away from its monster. Fixed:
   markers follow the 3D view (`track`), through the existing `port_battle_marker_note` hook; no decomp edit.
3. **One-frame merges** (every rate): map menu windows that touch for one frame while one of them opens were drawn in the middle for that
   frame. Fixed: an anchor change is drawn only when the rule gives it two frames in a row (per group).

**Check on your screen.** A battle and the map's menus at 144 fps, 16:9: panels, skill names and prompts should stay put between ticks;
target markers should sit on their monsters while the camera turns. `PORT_TRACE_HUD_ANCHOR=1` (Developer tab: "HUD anchor changes") prints any
anchor change that is left.

## 2026-10-11: models flicker with frame generation (above 30 Hz): FIXED for identical models (title menu not explained)

**What happened (user report).** The models flickered with `graphics.fps = 144` on the user's 144 Hz monitor, but not at 30 Hz:
- in Team Make Up, with three monsters in a team, only with some models (three Blue-Eyes White Dragons): wing sets jumped between dragons for single frames;
- on the title menu, when the user waits there.

**Cause (confirmed by the user's own flight recording, `flight/20261011_124808`).** Frame generation (`port/docs/frame-rate.md`) paired this tick's matrix writes with
the previous tick's by stream identity. Models drawn from the same data give identical streams, so they were told apart only by the order they were drawn in. The game
draws the three dragons in an order that changes (two of them swap places in the draw order about once a second), and the in-between frames then blended one dragon's matrices with
another's: 5 of the recording's 92 ticks had a pairing swap (2819, 2842, 2843, 2846, 2879) and 156 matrix writes were refused as jumps.

**Fix (2026-10-11, `frame-rate.md` "Identical models").** The matrix writes of a draw form a block, blocks of one mesh a group, groups drawn in the same rounds a family; a family is
matched with the previous tick's by minimum total motion (Hungarian algorithm), consistently for all the meshes of the same models, and a match that is not clear (another one nearly as good)
or that moves further than the jump limit is not interpolated. `PORT_FRAMEGEN_INST=0` brings the old pairing back.

**Evidence.**
- The user's recording re-paired offline with the production code (`yugioh_fk --framegen-offline`): only the 5 swapped ticks change, each pair gets the best partner (`1->0->2`),
  `flight_view.py` reports 0 swaps and 0 refused jumps (was 5 and 156); nothing else differs.
- Live at 144 presents per second (monitor 2, windowed, `PORT_DISPLAY_HZ=144`), three Blue-Eyes in CHALLENGE's Team Make Up, three 3 s recordings each: old pairing 3 swaps per recording and 12 / 21 / 12 frames flagged by the
  flicker measure (worst difference from the neighbours' average 0.88 to 1.12 of 255); new pairing 0 swaps, 0 flagged (worst 0.21).

**Not fixed / not explained.** The title menu: the two recordings the user made of it (`124730`, `124750`) show no pairing problem at all (no swaps, nothing refused, every block unchanged),
so whatever flickers there is not this; the viewer's measure flags the logo's own 30 Hz shimmer on every tick, which is the game's animation. A recording of the flicker as the user sees it on the title, with
the region (`--roi`) in view, is needed. Open also: more than 64 identical moving models whose draw order changes are not re-paired (they keep the draw order's partner where it is clearly right, otherwise they
are not interpolated).

## 2026-10-11: Aurora aborts on a depth texture copy when MSAA is on - FIXED (2026-10-11), to check on the user's screen

**What happened.** With `graphics.msaa` 2x or more the battle demo died at game frame 2127 (`Depth tex copies from multisampled EFB targets are not supported`).

**Cause and fix** (`effects.md`, "MSAA and depth copies"). The copy is not an effect module's: the game's model draw (`fn_8009927C` -> `fn_80098F84` -> `fn_8009F518(2, ...)`) copies the depth of a model
drawn through the colour/blend capture pass into a `GX_TF_Z16` render texture. The shim `<dolphin/gx.h>` now sends `GXSetTexCopyDst`/`GXCopyTex` through `port_gx_copy.c`, which drops a
depth-format copy while MSAA is on (logged once per caller). The player loses nothing today: Aurora's `GXSetZTexture` is an empty stub, so the saved depth is read by nothing (MSAA off with the copy
forced off is pixel-identical to MSAA off over 28 paced frames of the demo, 90 copies dropped). The 7 "black lower half" modules do not use depth copies; the black half did not reproduce in
arena 5. Upstream suggestion: `fixup/msaa_crash_fog/aurora_msaa_depth_copy.diff`.

**Check on your screen.** MSAA 8x, the title's battle demo for a few minutes (it ran 150 s here with your settings, windowed, without an abort).

## 2026-10-11: crash reports are lost when the game is started from Explorer - FIXED (2026-10-11), to check on the user's screen

Reports are now written to `crash/crash-<date>-<time>.txt` next to the exe (`%LOCALAPPDATA%\yugioh_fk\crash` when that folder cannot be written), as well as to stderr, with the stack
(module+offset and symbols), the game frame and scene, the settings, the command line and the last 256 lines of Aurora's log; the process error mode keeps the Windows Error Reporting dialog off.
`PORT_CRASH_TEST=av|thread|abort|stack|crt|div[@frame]` crashes on purpose (developer-only). Details: `crash-reports.md`. The Help tab names the folder (text only).

**Check on your screen.** Start the game from Explorer, press F1, Help: the folder line. (To see a report: start with `PORT_CRASH_TEST=av` in the environment, which crashes at game frame 120.)

## 2026-10-11: night castle arena: scenery beyond the parapet draws solid black - FIXED (2026-10-11), cause: not fog; to check on the user's screen

**Conclusion: another cause, named: the shadow map's unrendered edge strip** (`lighting.md`, cause 5). The arena is 6 (castle rooftop), time of day 2 (night): `PORT_SEED=15` shows it.
The night fog is correct (Aurora's linear perspective fog is the GX formula; `PORT_GX3D_NOFOG=1` draws the same black with fog off). At your settings (wide, 4x, MSAA 8x) the framebuffer is 3413x1920;
there `512 * 3413 / 640` is 2730.4, so the shadow-map pass's viewport (a float-mapped `0 0 512 512`) ended inside a pixel, the last pixel column and row of the map were never drawn, and every
receiver outside the map's frustum (walls, trees, towers) sampled that edge: black. It happened at any framebuffer size whose scale is not exact (853x480, 1366x768, 1706x960, ...); 1280x720, 1920x1080
and 3x worked. `port_GXSetViewport` now snaps sub-viewports to whole pixels; the exact sizes are pixel-identical to before. Upstream suggestion: `aurora_viewport_snap.diff`.

**Check on your screen.** The battle demo on the castle rooftop at night with your settings (to force it: `PORT_SEED=15`): walls, trees and the tower beyond the parapet are dim but visible.
Other arenas at those sizes were probably affected the same way where scenery lies outside the shadow map (not looked at one by one). Not compared with the console.

**Not issues in the same shot.**
- The two logos (top left and bottom right) are drawn by the console's battle demo too.
- The logos look blocky at 1080p because the game's 2D art is 640x480-era texture art (see the HD texture packs idea in `port/docs/tool-ideas.md`).

