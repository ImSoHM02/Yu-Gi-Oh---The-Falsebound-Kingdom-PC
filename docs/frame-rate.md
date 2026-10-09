# Frame rate above 30: interpolated frames (2026-10-09)

State: the game's logic, drawing and timing run exactly as before, 30 ticks per second (two virtual retraces per tick). With
`graphics.fps` above 30 the picture is presented more often: each tick is drawn once by the game, and the frames in between are
that tick's draw commands replayed with the camera and model matrices **interpolated** between the previous tick and this one. Rates:
30 (the original, the default, the live path unchanged), 60, 90, 120, 144, 165, 240, `display` (paced by VSync) and `unlimited`.
Nothing in `src/`, `include/`, `config/` or `tools/` changed, and no Aurora patch is needed.

## Use

| What | How |
|---|---|
| Menu | F1, Enhancements: Frame rate, Interpolate frames (`settings-menu.md`) |
| Settings file | `graphics.fps = 120`, `graphics.interpolation = true` in `yugioh_fk.ini` |
| Command line / environment | `--set graphics.fps=120`, `--set graphics.interpolation=false`, or `PORT_GRAPHICS_FPS=120` |
| `display` | VSync is turned on for it (`display.md`); the present rate is the monitor's |
| `unlimited` | presents as fast as the machine allows inside the time of the tick (it burns a core; with VSync off it tears) |

The setting is read at the start of every tick, so it changes live (the first tick after a change is shown as it is).
**Interpolation off** presents the latest tick again and again unchanged: no motion between ticks, but also no added delay; it is the
baseline for comparisons. **Latency**: interpolated frames show the game one tick (33 ms) in the past (the first present of a tick shows the
tick before it, the last one the tick itself); on average the picture is about 17 ms later than the original shows it (the original
shows each tick for 33 ms from its start, this shows it 33 ms later but moving). That is the price of interpolating rather than
extrapolating, and it is the same as in the Harbour Masters ports.

## Why the design is what it is

The game draws through Aurora's GX calls, which do not draw but append **real GX hardware commands** (BP/CP/XF register writes,
draws, display lists inline, a few Aurora extension commands carrying 64-bit pointers) to one FIFO buffer; a worker thread interprets
them once the frame is active (`aurora/lib/gx/fifo.cpp`, `command_processor.cpp`). That makes the whole draw pass of a tick a byte
string, and "draw it again" a `GXCallDisplayList` of that string. Everything the game's draw code mutates (the map clock advances inside the
HUD draw pass, HSD advances animation in places) happens once, when the game runs the tick; the replays run no game code at all.

Alternatives considered: re-running the game's draw functions several times (changes game speed: they mutate state), recording every
GX call in the shims (more than 100 functions to wrap, and the draw data of the immediate-mode HUD has to be recorded anyway), and
recording a display list with `GXBeginDisplayList` (the game's GX shadow state is restored at the end, which desynchronises it from
Aurora's state). Capturing the byte stream is one tap (`GXDrawDone`) and a walker.

## How a tick goes

```
loop iteration (30 per second)                    in the game's retrace waits (VIWaitForRetrace, 2 per tick)
------------------------------------------        -----------------------------------------------------------
pump events, settings, pad (as before)
framegen_tick_begin: Aurora's frame is NOT
  started, so nothing the game draws is published
game: update + 3D passes + HUD pass (unchanged)
  GXDrawDone (end of the game's frame)            instead of the sleep: present the same stream again, matrices at
    -> port_GXDrawDone: take the FIFO bytes          alpha = (now - start of the tick) / 33.3 ms, on a fixed grid of the
framegen_tick_end: walk, pair, prepare               frame period (1 / fps) that runs on across ticks; each present
framegen_present_first: present now                  pumps the events and draws the menu
```

The retrace still happens at the instant the sleep would have ended, the audio is still produced at the start of each wait, and the
game's code runs in the same order and the same number of times, so the logic is untouched by construction (checked below).

1. **Capture** (`port_GXDrawDone`, `port_fifo_tap.cpp`). `port/include/dolphin/gx.h` redirects the game's `GXDrawDone` (HSD's
   `HSD_VIGXSetDrawDone`, the last GX call of every game frame). In a held tick it flushes GX (`GXSetDrawDone`: the DRAWDONE command) and
   copies the FIFO buffer into the tick's capture, then empties the FIFO without processing it (`aurora::gx::fifo::get_buffer_*`,
   `clear_buffer`: three non-inline functions of Aurora's library, declared by hand), and calls the registered draw-done callback itself
   (HSD's `HSD_VIGXSetDrawDone` loops until it ran; Aurora would fire it from its worker when a present processes the DRAWDONE command, which
   hangs the game if a present is refused: found by `PORT_FRAMEGEN_DROP`). The DRAWDONE commands are then taken out of the stream
   (`strip_drawdone` in `tick_end`). Aurora publishes nothing while its frame is not
   active, and the port starts the frame (`aurora_begin_frame`) only for a present. At 30 Hz the call goes to Aurora's `GXDrawDone`
   unchanged and the whole path is off.
2. **Walk** (`walk_stream`). The capture is read command by command as Aurora's command processor reads it. Sizes of draws need the
   vertex descriptor and attribute registers, so the walker tracks CP 0x50, 0x60, 0x70-0x97 (the arithmetic of Aurora's
   `calc_vtx_size`). It records the matrix writes (position matrices XF 0x000-0x077, normal matrices 0x400-0x459, the projection 0x1020),
   the DRAWDONE commands and the pointers of the EFB copy textures. A stream it cannot walk to its exact end (an unknown opcode, a draw that
   overruns) is presented as it is, uninterpolated, and counted (`walk failures`: 0 in every run below).
3. **Pair** (`pair_ticks`). A matrix write has no name in the stream, so its identity is built from the stream: **(kind, slot, ctx,
   occurrence)**, where *ctx* is a hash of the draw command that follows the write (HSD loads a primitive object's matrices right before its
   display list: the command byte, vertex count and first 96 bytes of vertex data) and *occurrence* counts writes with the same (kind, slot,
   ctx) earlier in the tick (two copies of one monster are told apart by their order). A projection takes the hash of the latest viewport
   instead of a draw. The same identity in the previous tick's stream is the same object's matrix one tick earlier. Drawing order does
   not matter, an object that is gone loses only its own pair, an object that appears simply has none.
4. **Interpolate** (`make_interp`, `eval_interp`). Position and normal matrices are split as `M3 = Q * S` (Gram-Schmidt on the columns, mirrored if
   the determinant is negative: `Q` a rotation, `S` whatever is left: scale, shear), `Q` is interpolated by quaternion slerp (shortest way), `S`
   and the translation linearly: the end points are reproduced exactly (a plain lerp of a rotation shrinks the model on the way: the midpoint of a 45
   degree turn is 8 percent smaller, of a quarter turn 29 percent), scale and mirroring survive, and degenerate matrices (a hidden object scaled to nothing) fall back
   to a linear blend. Identical matrices (most of the world) are not touched, bit for bit. The projection's six parameters are interpolated
   linearly. **Refused as jumps**: a translation of more than 35 percent of the object's distance in one tick, a turn of more than 100 degrees, a
   change of scale by more than 4x, a projection whose scale moves by more than 25 percent or whose type changes. When more than 35 percent of at least six
   position pairs jump, the tick is a scene cut and none of it is interpolated. A scene change (`g_sys.cur_scene`), the pause and the
   disc error screens, the first tick after the setting changed, and a tick that follows a refused present are never interpolated.
5. **Present** (`do_present`). `aurora_begin_frame`, patch the paired matrices into the stream at `alpha` (0 = the previous tick's, 1 =
   this tick's, so the last present of the interval is exactly the tick), `GXCallDisplayList`, the menu, `aurora_end_frame`. The replays
   carry no DRAWDONE command (see 1). After the stream the replay writes the **exact last matrix of every interpolated slot** again, so
   Aurora's matrix memory after a replay is what the live frame would leave (HSD caches "this matrix is loaded" marks and may skip a load).
6. **EFB copy textures, one version per replay.** The game copies the EFB into textures (shadow maps, the pause snapshot, the battle intro's
   blur). A copy that feeds the *next* frame (the intro draws the previous frame's picture over the new one and copies the new picture
   afterwards) would, replayed four times, feed each replay's picture into the next replay: the intro's blur was four times as strong at
   120 Hz. The stream names those images by host pointer; each replay `j` of a tick has the walker's references to them (the copy destination,
   the texture reads and the destroy command) rewritten to version `j` of the image (a buffer the port allocates for `j > 0`; version 0 is the
   game's own), and a texture read gets a changed data version so that Aurora rebinds. So replay `j` reads what replay `j` of the previous tick copied: the picture
   the original frame would see, one tick older, at the same phase. A texture read after the copy within the stream reads the version its
   own replay wrote (shadow maps); a tick that is not interpolated (pause) reads the last version written. Checked below.

### Pacing

* The retrace clock (`sdk_vi.c`) is untouched: `VIWaitForRetrace` calls `port_framegen_wait(deadline)` where it slept. With nothing to
  present it is the same sleep. The audio's `port_audio_retrace()` still runs first in every wait.
* The presents sit on a **grid of the frame period that runs on across ticks** (an average of exactly fps: 2399 presents per 500 ticks at
  144 Hz). The first present of a tick waits for its slot (a fraction of a frame at most); the others fall into the waits. A present that would run
  over the retrace (the running average of its cost says so) is not started; a slot more than one period late is counted. Aurora's `end_frame`
  drains the stream before it returns, so a present is not free on the game thread: see Performance.
* `alpha = (now - start of the tick) / (2 retraces)`, clamped to 0..1 (a slow tick holds at 1). Unpaced runs (`PORT_TURBO=1`) present exactly
  `round(fps / 30)` frames per tick at alpha `j / K`, so a run is deterministic (`PORT_FRAMEGEN_K=n` sets K).
* Each present pumps the host events, so the window, the F1 menu and the gamepad shortcut respond at the presented rate; the game's pad is read
  once per tick as before. A refused `aurora_begin_frame` (minimised window) keeps the stream and prepends it to the next tick's.

## What is interpolated, and what is not

| Interpolated | Not (stepped at 30 Hz, exactly as the original draws it) |
|---|---|
| position (model-view) matrices of every model, including joint animation of envelope (skinned) models | the 2D HUD: prims carry their positions in their vertices, so windows sliding in, the gauge needle, damage numbers and the cursor move at 30 Hz. A marker that is placed over a 3D unit is computed from the tick, so it can run ahead of the interpolated unit by up to a tick |
| normal matrices (lighting follows the interpolated pose) | texture matrices (UV scroll, environment maps), lights, fog, colours and fades |
| the camera: perspective projection parameters | geometry the game builds from immediate vertices each tick (trails, strips): its draw hash changes, so it has no pair |
| the shadow-map camera and every other pass of the stream, since matrices are interpolated wherever they appear | the 2D camera and viewports |

Why not 2D: the HUD's prims have no stable identity across ticks (the position is in the vertex data the identity is hashed from), and pairing
them by texture and order would put text glyphs and windows at risk of swapping. It is the natural next step (pair by texture, vertex format and
order, interpolate vertex positions that moved by less than a limit); it was left out of this change and is listed under open points.

## Verification

All runs: `PORT_WINDOW_POS=2080,100`, `--mute`, `--card-dir` a scratch folder, the build of this branch, 1280x960 window unless said.

| Check | Result |
|---|---|
| Walk and pair, math, copy references (`--selftest`, 409 checks) | 0 failures; `pcbuild.py census`: nothing missing |
| A replay at alpha 1 against the live frame (battle demo, `PORT_SEED=1`, ticks 2600 and 2601; unpaced, K = 4, in-between frames captured with `PORT_FRAMEGEN_SHOT_DIR`) | **pixel-identical** (0 pixels differ, max channel difference 0) |
| The same in the battle intro (the radial blur that draws the previous frame; 5 ticks) | **pixel-identical** with the per-replay copy versions; 90 percent of the pixels differed before them |
| Title, a movie frame, the forced one-replay path (`PORT_FRAMEGEN_FORCE=1` at 30 Hz) against the live path | pixel-identical |
| In-between frames move evenly (battle demo, tick 2600: 5,461 / 5,536 / 5,437 pixels differ between consecutive presents, 0.45 percent, only the moving monsters; the battle intro's camera sweep: PSNR between consecutive presents 20 to 27 dB inside a tick and 20 to 23 dB across the tick boundary) | the in-between frames lie between the two tick frames; no pop at the boundary in the intro. In the battle demo the tick boundary shows the pre-existing floor flicker (below), not the interpolation |
| Logic is unchanged: tick rate | 593 to 594 ticks in 20.0 s at 30, 60, 120, 144 and 240 Hz (paced; the retrace count is 2.00 per tick everywhere) |
| Presents per tick | 2.00, 4.00, 4.80 (144 Hz: 2399 per 500 ticks), 7.93 at 60, 120, 144, 240 Hz |
| Logic is unchanged: game state | the battle demo (`PORT_SEED=1`, `PORT_TRACE_BATTLE=1`, paced, 115 s): the 59 state lines (phase, order, hit points, energy per frame) are **identical** at 30 and 120 Hz |
| Audio is unchanged | the WAV dumps of a scripted title and menu run (unpaced, 1500 ticks, 6,399,404 bytes) have the same SHA-1 at 30 and 120 Hz |
| Playability flows at 120 Hz (`playability_flows.py win`, `saveload`; the autoplay controller answers once per tick) | both pass (mission 1 won, mission 2's map; save, quit, restart, load, compare) |

More checks (all at 120 Hz, unpaced and deterministic unless said):

| Check | Result |
|---|---|
| Soak: 38,500 ticks, 30,000 frames of random pad input after mission 1's map (`story_input.py --random-soak 30000`) | no crash, 154,000 frames presented (4.00 per tick), 27.7 million matrices interpolated, 0 streams that could not be walked |
| Widescreen (`--aspect wide`, 1600x900): battle demo ticks 2600 and 2601, last replay against the live frame | pixel-identical |
| The opening movie: frames 500 and 700, last replay against live; the WAV dump of a 900-tick run (movie sound included, 3,839,404 bytes) | pixel-identical; same SHA-1 at 30 and 120 Hz |
| Pause screen (START in the map scene): ticks before, at and after, and a tick 40 later | pixel-identical to live; the replays of a pause tick are not interpolated (their stream is 4,473 bytes) and all four look the same |
| Settings changed live while the game runs (60, 120, 144, interpolation off and on, 30, unlimited, display, 30) | presents per tick follow at once (2, 4, 4.8, 4 with no pairs, 4, none, 13 at the title, about 3.8 on a 59 Hz display, none); no crash |
| A refused present (`PORT_FRAMEGEN_DROP`): the stream is kept and joined to the next tick's | works (the first version hung the game: the draw-done callback was tied to the present; now delivered at capture) |
| The F1 menu at 120 Hz | draws, responds; the Enhancements tab shows the options (a flag-forced value is greyed out) |
| Playability flows `win` and `saveload` at 120 Hz (`PORT_GRAPHICS_FPS=120`, my own exe and card folder) | both pass |

## Performance

Measured in the battle demo (`PORT_SEED=1`, ticks 2700 to 3200, the heaviest scene seen: about 4,900 matrices, 1.0 to 1.3 MB of stream,
Aurora reports 497 draw calls and 3,779 merged ones), unpaced, AMD Radeon RX 6700 XT, one present per tick through the replay path:

| Setup | One present | Notes |
|---|---|---|
| windowed 1280x960 | 2.4 ms (worst 14) | begin_frame 0.29, patch 0.28, stream into the FIFO 0.06, menu 0, **end_frame 1.78** (FIFO drain by Aurora's worker, submit) |
| windowed 1920x1080 | 2.5 ms (worst 14) | the same split; resolution is not the cost |
| fullscreen 1920x1080 on the second monitor | 12 to 38 ms | the time is in `aurora_begin_frame` (35.7 ms of 38): the swapchain acquire blocks. **The second monitor is a 59 Hz display** (the primary is 144 Hz and is not used for tests), so a present cannot come faster than every 17 ms there whatever the setting, and this unpaced measure is the display's, not the renderer's |

The game's own tick (logic and drawing, as far as the commands) takes 0.9 ms (worst 1.5). At 2.5 ms a present, 120 Hz needs 4 x 2.5 + 0.9 = 11 ms of
each 33 ms, 240 Hz 21 ms: the renderer has room windowed. The GPU's own time was not measured separately (Aurora's profiler reports to Tracy only);
the numbers are the game thread's wall time, which includes waiting for Aurora's worker. Not measured: a paced battle run at 120 and 144 Hz
(late and skipped frames), and anything on a 120/144 Hz display.

## Diagnostics and test hooks

| Switch | Meaning |
|---|---|
| `PORT_GRAPHICS_FPS=<n\|display\|unlimited>`, `--set graphics.fps=...` | the frame rate (same as the setting) |
| `PORT_FRAMEGEN_TRACE=1` | one line per held tick: stream size, matrices, pairs, how many move, how many were refused, how far the matrices moved (average and largest translation as a fraction of the object's distance, the largest turn in degrees), cut or walk failure |
| `PORT_FRAMEGEN_TRACE=2` | also the pairs whose interpolation at one half strays more than 8 percent from a plain lerp (these are rotations of tens of degrees in one tick: the slerp is the right one) |
| `PORT_FRAMEGEN_K=<n>` | deterministic mode: exactly n presents per tick at alpha j / n (unpaced runs do this by themselves with n = round(fps / 30)) |
| `PORT_FRAMEGEN_FORCE=1` | the held-back path even at 30 Hz (one present per tick): the replay of an unmodified stream, for comparing with the live path |
| `PORT_FRAMEGEN_ALPHA=<a>` | every present at this alpha (0 = the previous tick's pose, 1 = this tick's) |
| `PORT_FRAMEGEN_SHOT_DIR=<dir>` with `PORT_FRAMEGEN_SHOT_FRAMES=a,b,c` (or `_FROM` / `_TO`) | a screenshot after every present of those ticks, `tNNNNN_pJ.png` (game content: keep it outside the repository) |
| `PORT_SHOT_DELAY_MS=<ms>` | wait before a screenshot is taken. **Needed in unpaced runs**: they present faster than the compositor shows, and a `PrintWindow` right after a present returns an older frame (this cost hours: such shots looked like a 35 percent difference). 100 ms makes `--shot` and the line above exact |
| `PORT_FRAMEGEN_STATS_FROM=<tick>` | the timing and present counts of the summary start at this tick |
| `PORT_FRAMEGEN_DROP=<tick>` | Aurora "refuses" the first present of that tick (tests the keep-the-stream path) |
| `PORT_FRAMEGEN_DUMP_DIR=<dir>` with the shot list (`PORT_FRAMEGEN_SHOT_DIR` and `_SHOT_FRAMES` / `_FROM` / `_TO`) | the raw GX command stream of those ticks as `tNNNNN.bin` (game content: outside the repository). A parser of it (commands, matrix writes masked) shows exactly what Aurora received; two ticks with the same state differ only in matrices, lights and texture-matrix writes |
| `PORT_FRAMEGEN_KILL_VS=<n>` | turns every draw whose vertex is `n` bytes into NOPs (a bisect: it found the shape-animation draws of `model-archives.md`, 26 bytes per vertex) |
| `PORT_FRAMEGEN_JUMP_TRANS`, `_JUMP_ROT`, `_JUMP_SCALE` | the jump thresholds (0.35, 100 degrees, 4) |
| status line (`--log-every`) and the final summary | presents and ticks, the last tick's stream, matrices, pairs, moving, refused; totals, the timing of a present and its parts, Aurora's last frame (draw calls, uploads) |

The scratch tools used for the runs (not in the repository, in `%LOCALAPPDATA%/Temp/ps/fbkp_tools/` of the development machine): `run.py` (standard
launcher), `story_shots.py` (story script plus in-between screenshots, `--live` for the reference), `pngcmp.py` (pixel comparison, diff image),
`alpha_sweep.py`, `soak.py`.

## Files

`port/src/port_framegen.c/.h` (everything above), `port_fifo_tap.cpp` (the three Aurora functions), `port_selftest_framegen.c`,
`port_loop.c` (the tick calls, `port_loop_pump_events`, the summary), `sdk_vi.c` (the wait), `port/include/dolphin/gx.h` (`GXDrawDone` redirect),
`port_display.c` (VSync for `display`), `port_menu.cpp` (the Enhancements tab), `port_screenshot.c` (`PORT_SHOT_DELAY_MS`).

## Hand-off (2026-10-09): state, open problems, next steps

**Status: experimental.** The default (30) runs the original live path: `port_framegen_tick_begin` returns 0, nothing is held back, and the loop
calls what `main` calls, in the same order (the only differences in that path are the wrapper `port_GXDrawDone`, which forwards to Aurora's
`GXDrawDone` when nothing is held, and the loop's event pump now living in a function). `PORT_FRAMEGEN_FORCE=1` at 30 Hz gave pixel-identical frames. Above 30
the feature works in everything that was run (list above) but the following is open. No decomp source and no Aurora source was changed.

### What works
Presenting at 60/90/120/144/165/240/display/unlimited with 30 ticks per second exactly; interpolation of model-view, normal and projection
matrices; the live settings and the menu; replays at alpha 1 identical to live (battle, intro, wide, movie, pause); audio and game state identical.

### Graphical problems seen in the current runs, hypotheses, and what to do

1. **Fullscreen on the second monitor looks wrong (the user's report; not reproduced in screenshots, which are windowed).** The second monitor is 59 Hz
   (queried with `EnumDisplaySettings`: DISPLAY1 144 Hz at 0,0, DISPLAY2 59 Hz at 1920,0). In fullscreen `aurora_begin_frame` blocks for a vblank
   (35 ms per present in `perf_f2.log`), so with 4 presents per tick the presenter is always late: `port_framegen_present_first` (forced, once per tick)
   blocks 17 to 35 ms, the tick's compute then starts late, and the cost estimate makes the wait loop skip presents ("would run over the retrace").
   Expected symptoms: judder, uneven alpha steps, possibly the game running slower than 30 ticks per second (not measured in fullscreen; the paced
   runs above were windowed). Hypotheses: (a) the present must never block the game thread: give the first present the same "does it fit" test,
   cap the number of presents per tick by the display's refresh (`SDL_GetCurrentDisplayMode` / `SDL_GetWindowDisplayMode`), and never present faster than the refresh in
   fullscreen; (b) with vsync forced off, Aurora's fullscreen path may still use a blocking present mode: check `aurora_enable_vsync` and the
   present mode (`Mailbox` windowed, apparently FIFO in fullscreen). **Next step:** run `--fullscreen --set graphics.fps=60` and `120` paced on the second monitor
   with `--log-every 30`: look at ms/frame (must be 33.3) and the summary's late and skipped counts; capture frames with `PORT_FRAMEGEN_SHOT_DIR` and
   `PORT_SHOT_DELAY_MS=100`.
2. **The battle demo's floor alternates between textured and black every tick, in the live 30 Hz path too** (`live3/frame_02601.png` against
   `live3/frame_02602.png`, 12.6 percent of the pixels differ; the same alternation shows in every comparison of consecutive ticks). It is **not** caused by this
   work (the live path is unchanged) but frame generation makes it more visible (the other motion becomes smooth, the floor still flickers at 30 Hz).
   Hypothesis: a per-tick toggle in the arena's lighting or in a texture/pipeline state (the notes in `lighting.md` and `model-archives.md` already list dark or black floors).
   **Next step:** trace the floor's draws (`PORT_TRACE_GX3D=<tick>` on two consecutive ticks, diff the TEV and texture state).
3. **Partial interpolation in fast camera moves.** With the jump limit at 35 percent of the object's distance per tick, 553 of 1,830 matrices were refused
   in ticks 9386 to 9424 (the battle intro's dolly: average motion 8 to 15 percent of the distance per tick, largest 0.35), so some objects move smoothly and
   others step, which can look like tearing between objects. Hypothesis: the limit is too tight for a camera that moves toward objects (near objects move more
   relative to their distance). **Next step:** rerun the story scan (`story_shots.py` with `--frames-total 12500`, `PORT_FRAMEGEN_TRACE=1`) with `PORT_FRAMEGEN_JUMP_TRANS=0.8` and compare
   the refusals and cuts per scene (the scan of the default is in this session's notes: scene 3 had 5,196 refusals, 1 cut); keep the cut detector
   (more than 35 percent of at least six position pairs) as the guard for real cuts.
4. **The 2D HUD is stepped at 30 Hz and markers can lead the interpolated 3D unit** (design decision, above). Next step: pair prims by texture, vertex format and order and
   interpolate vertex positions that moved by less than a limit.
5. **Not seen but worth a look:** the first present of a tick waits for its slot on the frame grid, so at low rates the game thread sleeps in `port_framegen_present_first`
   (harmless, but it delays `fn_8009D99C` by up to a frame); Aurora evicts texture objects after 600 presented frames, so at 120 Hz after 5 seconds (re-uploads, not measured).

### Next steps, in order
1. Reproduce and fix the fullscreen problem (1 above) on the second monitor, paced; then measure the real tick rate in fullscreen.
2. Paced battle runs at 120 and 144 Hz windowed on the second monitor: late and skipped frames, ms per frame (33.3), CPU use.
3. Tune the jump limit (3) and re-verify the identity checks.
4. 2D interpolation (4), optional.
5. Docs: when the above is settled, remove the "experimental" marker in the setting's help text (`port_framegen.c`, `k_framegen_settings`).

### Verification done / not done
Done: tick rate unchanged (593 to 594 ticks in 20 s at every rate, windowed); game state identical (59 battle state lines at 30 and 120 Hz, paced); audio identical
(WAV SHA-1 at 30 and 120 Hz, title and menus, and the movie); playability flows `win` and `saveload` at 120 Hz; soak of 38,500 ticks; selftest 409 checks, 0 failures;
census clean; pixel identity of the last replay with the live frame (title, movie, battle, intro, wide, pause); settings changes live; the refused-present path.
Not done: anything in fullscreen except the throughput numbers above; a 144 Hz display (only the 59 Hz second monitor was allowed); paced battle runs at 120/144 Hz;
GPU time; resizing, minimising and fullscreen toggling while frame generation runs (only the frame rate setting was changed live); the `playability_flows.py lose` and `soak --paced` flows;
Linux and macOS (the code is portable except `port_screenshot.c`); `--aspect stretch` and graphics.resolution above 1x at a high rate.

Screenshots (game content, outside the repository, `%LOCALAPPDATA%/Temp/ps/fbkp_shots/`): `b4/` (battle demo ticks 2600 and 2601, four presents each), `live3/` (live
reference), `intro4b/` and `intro_live/` (battle intro, replays against live), `map4/` and `pan4/` (map scene), `wide_live/` and `wide_k4/` (widescreen), `mov_live/`
and `mov_k4/` (movie), `pause_live/` and `pause_k4/` (pause), `menu/frame_00150.png` (the Enhancements tab).
