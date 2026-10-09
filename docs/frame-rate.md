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
   `clear_buffer`: three non-inline functions of Aurora's library, declared by hand). Aurora publishes nothing while its frame is not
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
   this tick's, so the last present of the interval is exactly the tick), `GXCallDisplayList`, the menu, `aurora_end_frame`. The DRAWDONE
   command stays in the first present of a tick only (it fires HSD's draw-done callback, which the next tick's `HSD_VIGXSetDrawDone` waits
   for) and is turned into NOPs afterwards. After the stream the replay writes the **exact last matrix of every interpolated slot** again, so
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
| Walk and pair, math, copy references (`--selftest`) | see the end of this table: 0 failures |
| A replay at alpha 1 against the live frame (battle demo, `PORT_SEED=1`, ticks 2600 and 2601; unpaced, K = 4, in-between frames captured with `PORT_FRAMEGEN_SHOT_DIR`) | **pixel-identical** (0 pixels differ, max channel difference 0) |
| The same in the battle intro (the radial blur that draws the previous frame; 5 ticks) | **pixel-identical** with the per-replay copy versions; 90 percent of the pixels differed before them |
| Title, a movie frame, the forced one-replay path (`PORT_FRAMEGEN_FORCE=1` at 30 Hz) against the live path | pixel-identical |
| In-between frames move evenly (battle demo, tick 2600: pixels that differ between consecutive presents 8,824 / 5,461 / 5,536 / 5,437 for alpha 0.25 .. 1 only the moving monsters; the intro's camera sweep: PSNR between consecutive presents 20 to 27 dB inside a tick and 20 to 23 dB across the tick boundary) | the in-between frames lie between the two tick frames, no pop at the boundary |
| Logic is unchanged: tick rate | 593 to 594 ticks in 20.0 s at 30, 60, 120, 144 and 240 Hz (paced; the retrace count is 2.00 per tick everywhere) |
| Presents per tick | 2.00, 4.00, 4.80 (144 Hz: 2399 per 500 ticks), 7.93 at 60, 120, 144, 240 Hz |
| Logic is unchanged: game state | the battle demo (`PORT_SEED=1`, `PORT_TRACE_BATTLE=1`, paced, 115 s): the 59 state lines (phase, order, hit points, energy per frame) are **identical** at 30 and 120 Hz |
| Audio is unchanged | the WAV dumps of a scripted title and menu run (unpaced, 1500 ticks, 6,399,404 bytes) have the same SHA-1 at 30 and 120 Hz |
| Playability flows at 120 Hz (`playability_flows.py win`, `saveload`; the autoplay controller answers once per tick) | both pass (mission 1 won, mission 2's map; save, quit, restart, load, compare) |

The numbers of the remaining checks (soak, performance, settings and the edge cases) are in the sections below.
