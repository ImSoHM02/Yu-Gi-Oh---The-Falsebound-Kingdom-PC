# Known issues (PC port)

Problems found by playing, with what is known and what a fix needs. Newest first. Move an entry to the doc of the
area that fixes it once it is fixed.

## 2026-10-11: flight recorder: crash in the collector thread at teardown (seen once)

**What happened.** The HUD jitter worker saw one crash in the flight recorder's collector thread (`port/src/port_flight.cpp:250`): a write
to an entry's pixels while the recorder was being torn down (self test with a copy of the user's settings, fullscreen). It looks like a
race between the collector and the teardown, not tied to the HUD work.

**Fix needed (port, small).** Stop and join the collector thread before the ring and its entries are freed; add a self test that
toggles the recorder off while read-backs are in flight.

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

## 2026-10-11: Aurora aborts on a depth texture copy when MSAA is on

**What happens.**
- With `graphics.msaa` at 2x or more (the user had 8x), the game dies in the title's battle demo when the battle effects
  start.
- The log ends with `[FATAL: aurora::gfx;Depth tex copies from multisampled EFB targets are not supported]`, raised in
  Aurora's `lib/gfx/encoding.cpp:264` (`render`, on the render worker thread), which calls `abort`.
- Reproduced with the user's settings on monitor 2: the game died at game frame 2127. The modules loaded just before were
  b101, b098, b055, b113 and b067 (`PORT_TRACE_EFFECTS=1`), all in C except the stubs.
- The same run with `--set graphics.msaa=off` played 150 s of the demo with 29 effect loads and starts and no crash.
- Frame generation (`graphics.fps`) is not involved.

**Cause.**
- One of the effect modules (now running in C) copies the depth buffer into a texture (an EFB depth copy, used by the
  console for screen effects).
- Aurora cannot copy depth from a multisampled target, and treats it as fatal.
- The effects tests ran with MSAA off, so they never hit it.

**Workaround.** Set MSAA off: F1, then Graphics, then MSAA off, then restart. Or set `graphics.msaa = off` in
`yugioh_fk.ini`, or pass `--set graphics.msaa=off`. Another option is `--effects stub` (no effects).

**Fix needed (port).**
1. Find which module issues the depth copy.
2. Choose a fix:
   - resolve the depth copy from sample 0 of the multisampled depth texture (an Aurora change: a small pass that reads
     `texture_depth_multisampled_2d`);
   - draw the effect's pass without MSAA;
   - at the very least, skip the copy with a one-time warning instead of aborting.

**Also check.** Whether the modules that draw a black lower half under a pale sky (b047, b049, b050, b111, b112, b113,
`port/docs/effects.md`) use the same depth copy; b113 was among the modules loaded here.

## 2026-10-11: crash reports are lost when the game is started from Explorer

**What happens.** `port/src/crash_handler.c` prints its report (exception, address, symbolised stack) to stderr only.
The exe is a GUI-subsystem program, so when it is started from Explorer or a shortcut, stderr goes nowhere and a crash
leaves no trace.

**Workaround.** Start it from a Command Prompt with stderr redirected to a file, for example
`yugioh_fk.exe --disc "<iso>" 2> crash.txt`.

**Fix needed (port, small).** Also write the report to a file: next to the exe, or in the card/user folder, for example
`crash-<date>.txt`. The settings menu could offer "open last crash report".

## 2026-10-11: night castle arena: scenery beyond the parapet draws solid black (unconfirmed)

**What happens.**
- The user's screenshot of the battle demo, on a castle rooftop at night with Harpie Ladies against a warrior team:
  - the near parapet and the stone floor are lit and textured;
  - the castle walls, towers and buildings beyond the parapet are solid black silhouettes against the starry sky;
  - a lit window on the tower shows.
- Settings in that shot: wide aspect, 4x internal resolution, 30 fps, MSAA 8x.

**Unknown.**
- This may be correct: night fog with a black fog colour (`fog.c`), with the sky drawn without fog.
- Or it may be missing lighting or missing textures on that arena's scenery.
- The Dolphin reference shots (`%LOCALAPPDATA%/Temp/ps/reference/dolphin_frames/`) only cover daytime arenas: the mountain
  and the beach.

**Lead from the game's data (2026-10-11).**
- The arena table's fog (`ArenaDef.env[story]`, `scene_def.h`, read from the user's DOL) gives every night preset a fog
  colour of near black or very dark navy.
- Examples: arena 0 `(0,0,23)` from 0 to 5500, arena 2 `(0,0,13)` 0-6000, arena 6 `(7,5,23)` 0-5000, arena 16
  `(0,0,23)` 0-6500.
- So far scenery at night is meant to sink into a near-black fog.
- The open question is only whether the PC fogs it too strongly. That would mean Aurora's fog range or fog type does not
  follow the GX formula, or the night lights are missing.

**Next step.**
1. Find the arena and time of day: `PORT_SEED=<n>` prints mission, time of day and arena (`port/docs/lighting.md`).
2. Draw the same frame with fog off (a port debug switch) to see whether the walls are lit and textured underneath.
   - If they are, compare Aurora's fog value at the walls' depth with the GX formula for that fog type and range. This
     is arithmetic and needs no emulator.
   - If they are not, trace the night lights.
3. To settle it, compare with the console. This needs Dolphin cleared for monitor 2 (`CLAUDE.md`) or another console
   capture.
4. If the console shows the walls, trace the scenery's fog and light state with `PORT_TRACE_GX3D`.

**Not issues in the same shot.**
- The two logos (top left and bottom right) are drawn by the console's battle demo too.
- The logos look blocky at 1080p because the game's 2D art is 640x480-era texture art (see the HD texture packs idea in
  `port/docs/tool-ideas.md`).
