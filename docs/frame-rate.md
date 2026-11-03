# Frame rate above 30: interpolated frames (2026-10-09)

State (experimental, off by default): the game's logic, drawing and timing run exactly as before, 30 ticks per second (two virtual retraces per tick). With
`graphics.fps` above 30 the picture is presented more often: each tick is drawn once by the game, and the frames in between are
that tick's draw commands replayed with the camera and model matrices **interpolated** between the previous tick and this one. Rates:
30 (the original, the default, the live path unchanged), 60, 90, 120, 144, 165, 240, `display` (the refresh of the monitor the window is on, paced by VSync)
and `unlimited`; a fixed rate above the refresh of the monitor the window is on is capped to it (120 on a 59.94 Hz monitor presents at 59.94).
One decomp file changed, for a bug that frame generation made visible (`decomp/src/sysdolphin/baselib/pobj.c`, `#ifdef TARGET_PC`: shape-animated meshes were read in the wrong byte order,
which looked like a flickering floor in the battle demo; `model-archives.md`, "Shape animations"); no Aurora patch.

## Use

| What | How |
|---|---|
| Menu | F1, Enhancements: Frame rate, Interpolate frames (`settings-menu.md`) |
| Settings file | `graphics.fps = 120`, `graphics.interpolation = true` in `yugioh_fk.ini` |
| Command line / environment | `--set graphics.fps=120`, `--set graphics.interpolation=false`, or `PORT_GRAPHICS_FPS=120` |
| `display` | VSync is turned on for it (`display.md`); the present rate is the refresh of the monitor the window is on, and follows the window to another monitor. Fullscreen is always presented with VSync, whatever the setting says |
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

1. **Capture** (`port_GXDrawDone`, `port_fifo_tap.cpp`). `include/dolphin/gx.h` redirects the game's `GXDrawDone` (HSD's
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
   **Models drawn from the same data (identical streams) are the exception: their identity does not tell them apart, and the occurrence
   count is only their draw order. Since 2026-10-11 they are matched by how they moved ("Identical models" below), not by the order they
   were drawn in.**
4. **Interpolate** (`make_interp`, `eval_interp`). Position and normal matrices are split as `M3 = Q * S` (Gram-Schmidt on the columns, mirrored if
   the determinant is negative: `Q` a rotation, `S` whatever is left: scale, shear), `Q` is interpolated by quaternion slerp (shortest way), `S`
   and the translation linearly: the end points are reproduced exactly (a plain lerp of a rotation shrinks the model on the way: the midpoint of a 45
   degree turn is 8 percent smaller, of a quarter turn 29 percent), scale and mirroring survive, and degenerate matrices (a hidden object scaled to nothing) fall back
   to a linear blend. Identical matrices (most of the world) are not touched, bit for bit. The projection's six parameters are interpolated
   linearly. The texture matrices that shadow receivers read their shadow map with are interpolated linearly too, with the pass that renders the map ("Shadows" below). **Refused as jumps** (after the camera's own motion has been taken out, "The camera's own motion" below): a translation of more than 35 percent of the object's distance in one tick, a turn of more than 100 degrees, a
   change of scale by more than 4x, a projection whose scale moves by more than 25 percent or whose type changes. When more than 35 percent of at least six
   position pairs jump, or the camera itself turned more than 30 degrees or moved more than 0.6 of the scene's distance, the tick is a scene cut and none of it is interpolated. A scene change (`g_sys.cur_scene`), the pause and the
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
  present it is the same sleep. The audio's `port_audio_retrace()` still runs first in every wait. The clock is absolute (a retrace
  every 1/60 s from the start), so a present that runs a little long makes the next tick start a little late and the waits after it
  shorter: the ticks per second do not change.
* **The rate that is aimed at** (`update_rate`, read at every tick): the setting, capped by the refresh of the display the window is on
  (`port_display_refresh_hz`: SDL's desktop mode of `SDL_GetDisplayForWindow`, so it follows the window from one monitor to another, and
  `display` is that refresh itself). 120 on a 59.94 Hz monitor is 59.94. A rate within half a hertz of the refresh is the refresh
  (60 on 59.94). `unlimited` has no cap. `PORT_DISPLAY_HZ=<hz>` overrides the query (a test).
* **Three ways of spacing the frames**, chosen by what the display does with them:

  | Display | Spacing | Why |
  |---|---|---|
  | no VSync (windowed, the default) | **a plan per tick**: the number of frames is the rate's (a fraction is carried from tick to tick: 144 Hz is 4, 5, 5, 5, 5), the first goes out as soon as the tick is prepared, the others at an even spacing `T / n`; frame `j` shows `alpha = j / n` | the preparation of a tick (stream walk, pairing, interpolation set-up: 1.2 + 2.9 ms in a battle) is dead time at the start of every tick; a grid that runs on across ticks lands slots in it and delays them (at 144 Hz in the battle demo: 100 of 250 ticks had a gap of up to 12.5 ms, deviation 2.05 ms; with the plan 0 long gaps, 0.65 ms) |
  | VSync and a rate below the refresh (60 on a 144 Hz monitor) | a grid at the rate's period that runs on across ticks | the supply is far below the consumption: nothing queues |
  | VSync and a rate that is the display's (`display`, or any rate at or above the refresh, or `unlimited`) | **the display is the clock** (`g.blocking`): no grid, each present is issued as soon as the previous one was taken (`aurora_begin_frame` blocks until Aurora has a free frame, which is when the display has taken one), the frame's `alpha` is the time after that wait, and a present is only started if its whole expected time (the average of what the presents really took, the wait included) fits before the tick's end | any open-loop supply at the display's own rate drifts against the vblanks (the monitor never runs at the refresh it reports, and the tick's clock is exactly 60 Hz against 59.94) and crosses the part of the period where every present waits; the frame period then backed off and hunted (measured in the first version: 1.67 frames per tick, deviation 6.7 ms) |

* **A fullscreen swapchain is always presented with VSync** (`port_display.c`, `read_settings`): without it Aurora picks the Mailbox mode, and
  in fullscreen on Windows every present of that mode waited about 25 ms for a free frame (measured on a 59.94 Hz monitor with one present
  per tick: `aurora_begin_frame` took 24.7 of 25.2 ms), so the game thread was blocked a quarter of every tick and the logic ran at 25.8 ticks per
  second (a stall of more than four periods is forgiven by the retrace clock: it loses that time). That was the fullscreen problem reported after the first version.
  With VSync a present costs 0.5 ms and the ticks stay at 30.0. The VSync setting is therefore ignored in fullscreen (the menu says so).
* **Never delay a tick** (`expected_cost`): every present, the first of the tick included, is only started if it is expected to end no more
  than a millisecond after the tick's end; otherwise it is left out (the previous picture stays up one frame longer). A present that
  waited longer than two frame periods for a free frame leaves out the next opportunity as well, so that the queue drains. The
  cost is the average of the work of a present (`cost_ns`), or of the whole present with the wait (`cost_total_ns`) in the display-clocked
  regime. `aurora_begin_frame` itself is the only thing that can block the game thread; with the frame period capped by the refresh it
  waited 0.03 ms on average in every windowed and VSync run below.
  **Two limits since 2026-11-03 (lane FLASH144):** the average learns only from presents, so before them one present longer than a
  tick (Aurora waiting up to 500 ms for a frame's pipelines, `pipeline-seed.md` "Waiting for a frame's pipelines", at a battle's start
  on a cold cache) put the estimate above a tick and every later present was left out, for good: 0 frames per second shown while the
  game ran on (two programs of an online versus on one PC, cold shared cache, 144 fps: both pictures stuck on the battle's black
  fade from its second tick to the end of the run, 2,000 ticks). Now a sample counts as one tick at most (such a present is an
  outlier, not the cost of the next), and the first present after a tick that showed nothing is not left out (`blank_ticks`), so a
  tick without a picture never repeats because of the estimate. `tools/framegen_stall_test.py` (144 fps paced, one present 700 ms
  longer at tick 200, `PORT_FRAMEGEN_STALL`): 0.00 presents per tick afterwards before, 4.78 after.
* A frame period that the display does not keep up with (a wait of more than a quarter of a period, averaged) is stretched by 1/32 per present
  up to 1.5 times and creeps back; one wait (a missed vblank, a hiccup of the driver or compositor) changes nothing: reacting to single waits
  made the first version hunt.
* In grid and display-clocked runs the interpolation's alpha is the time of the frame (the slot, or the time after the wait), in plan runs it is
  `j / n`; `PORT_TURBO` runs (unpaced, deterministic) present exactly `round(fps / 30)` frames per tick at alpha `j / K` as before.
* Each present pumps the host events, so the window, the F1 menu and the gamepad shortcut respond at the presented rate; the game's pad is read
  once per tick as before. A refused `aurora_begin_frame` (minimised window) keeps the stream and prepends it to the next tick's.
* Statistics (`--log-every`, and at exit): the display's refresh, the period aimed at and in force, frames per second shown, the average wait
  in `aurora_begin_frame`, how many presents waited for a free frame, how many were left out, the spacing of the presents (average, deviation,
  longest, gaps longer than 1.5 periods), and what preparing a tick takes (walk and pairing).

**Measured** (this branch's final build, the title scene, 900 paced ticks each, `--log-every 30`, `PORT_WINDOW_POS=2080,100`: the 59.94 Hz second monitor; `--mute`; ticks per second from the 30-tick means):

| Mode | ticks/s | presents per tick | notes |
|---|---|---|---|
| windowed, 60 | 30.03 | 2.00 | begin wait 0.03 ms, spacing deviation 1.3 ms |
| windowed, 120 (capped to 59.94) | 30.03 | 2.00 | spacing deviation 0.8 ms |
| windowed, `display` (VSync) | 30.01 | 2.9 | see open point 3: the compositor paces this |
| fullscreen, 60 | 30.01 | 1.7 | VSync, display-clocked; another game was using 50 to 70 percent of the GPU |
| fullscreen, 120 (capped) | 30.01 | 1.7 | the same |
| fullscreen, `display` | 30.01 | 1.7 | the same |
| windowed, 120 with `PORT_DISPLAY_HZ=144` (battle demo, 3,100 ticks) | 30.03 | 3.99 | 119.3 presents per second, spacing deviation 0.75 ms, tick preparation 0.7 ms |
| windowed, 120, live changes (size, aspect, fullscreen on and off, VSync on and off; 1,100 ticks) | 29.96 | 2.1 | no crash; the one slow interval is the fullscreen toggle |
| windowed and fullscreen, 120, minimised and restored three times | 30.0 | | no crash, 33.3 ms per tick afterwards |

Before the fix, fullscreen on this monitor ran the logic at 25.8 ticks per second. A few short runs (windowed 120, 144, 240, `display`; fullscreen 144 and `display`; the battle demo at 144) were made on the 144 Hz main
monitor with an earlier build of the same pacing code: 120 to 144 presents per second, begin wait 0.03 ms, 0 to 8 frames left out, a steady 33.3 ms per tick (the whole-run means in
those logs include the start-up second). The machine was shared with another game then too, so the display-clocked numbers above are the loaded-machine numbers.

## Identical models (2026-10-11)

**The bug.** Three Blue-Eyes White Dragons in a team (Team Make Up in CHALLENGE, `graphics.fps = 144`) flickered: wing sets jumped from one dragon
to another for single frames. All three dragons are drawn from the same data, so every mesh of them gives the same (kind, slot, ctx) identity, and
the third part of the identity, the occurrence count, is only the order the game drew them in. When the game drew the dragons in another order than in the previous tick
(two of them swapped places in the draw order about once a second in the scripted run), the pairing joined each dragon's matrices to another
dragon's, and the in-between frames blended the two (about 40 units apart at a distance of 125: every frame in between showed a blend).
The flight recorder (`flight-recorder.md`) of the user's own run at 144 Hz showed it: 5 of 92 ticks had a swap (ticks 2819, 2842, 2843, 2846, 2879), for
example "3x 322ac9dd: the pairing by draw order moves the objects 125.447 in total, but 15.178 if they were matched 1->0->2", and 156 matrix writes were refused as jumps.

**The fix** (`port_framegen_inst.c`, pure code with its own self test and an offline tool; `pair_ticks` calls it):

1. **Blocks and groups.** The matrix writes before one draw form a *block* (`MatRec.blk`, the walker's draw number). Blocks with the same draw hash and the same layout of
   writes (kinds, slots, words) form a *group*: one per mesh, with as many blocks as there are models. A group with one block in both ticks is paired as it always was.
2. **Families.** A new *round* starts when a group that has several blocks shows up again: round 0 is every mesh of the first dragon, round 1 of the second, and so on
   (whatever else is drawn in between does not matter). Groups whose blocks were drawn in the same rounds (in both ticks) have the same signature and form a
   *family*: they are the same set of models. A family is decided as a whole, so a dragon's wings and body move together, and a mesh that carries no information of its own
   (no translation, the same in every model) follows the model the others decided.
3. **Settled blocks.** A block whose values are bit for bit those of the block drawn at its place in the previous tick costs nothing and is taken out of the problem
   (a still scene costs one comparison per block).
4. **The match.** For the rest, the cost of "model i of this tick is model j of the previous one" is the motion of all their meshes added up (a sample of at most 12 writes
   per block: the translation of a position matrix plus the change of its 3x3 part, the change of a normal matrix), and the assignment of minimum total cost is taken
   (Hungarian algorithm, exact, up to 64 blocks; `fg_assign`, checked against trying every way in the self test). With the camera moving the costs are taken after the camera's
   own motion has been removed (`cam_unapply`; the matching runs once before the camera estimate, so that the estimate sees plausible pairs, and again after it).
   More blocks in one tick than the other (a model appeared or went away) is a rectangular assignment: the surplus block has no partner.
5. **Safety, "never blend two different models".**
   - *Ambiguous.* A block is not paired when another assignment is nearly as good for it. For two blocks that could swap partners both must find the other's partner within
     1.5 times (plus 0.002 per sampled write) of their own: two models that meet at one place (either match costs the same) are ambiguous, two models that move 0.1 and are 6 apart are not.
     A model that teleports does not make its neighbours ambiguous (they could never be taken for it). An ambiguous block is drawn with this tick's matrices (no interpolation, `why = 4`,
     status AMBIGUOUS in the recording; its candidate is kept in `cand`).
   - *Too far.* A block whose best partner it jumped from (a quarter or more of its position matrices exceed the jump limit of 35 percent of the distance) steps as a whole, like
     a refused pair, instead of the few writes that exceed the limit (`bst` in `pair_ticks`). The jump flags are per block now (before: per draw hash, which refused the normal matrices of every model that shared the hash).
   - *Large groups* (more than 64 blocks after the settled ones are taken out) are never re-paired: the draw order's partner stays if it is clearly the best of the blocks within 8 places of it,
     and otherwise the block is not paired. A partner outside that window cannot be found this way; the jump limit is all that guards those. (No such group has been seen: scenery that does not move is settled.)
6. **The recording** (pairs.bin version 2, `flight-recorder.md`) says for every write how its block was matched (`how`: unique, same, draw order, MOTION, AMBIGUOUS, new, large group),
   the block's number, its place among the identical blocks and the place of its partner in the previous tick, and the cost of the chosen match and of the best alternative.
   `flight_view.py` now judges the pairing that was used, not the draw order's.

**Cost.** In the user's recording (2,347 matrix writes, three dragons of 41 meshes) the pairing of a tick (everything `pair_ticks` does, plus building the recorded tick in the offline tool) takes 0.77 ms with the matching off and 0.85 ms
with it (+0.08 ms, four alternating runs; +0.1 ms in the first, noisier ones: blocks and groups of both ticks, 41 cost matrices of 3 x 3, one assignment, the apply; about 4,100 sampled costs). In the game, in the battle demo at 144 presents per second (paced, 3,101 ticks,
`--log-every` summary): the pairing with the interpolation set-up takes **0.90 ms on average with the matching and 0.84 ms without** (preparing the whole tick 1.38 and 1.31 ms, the walk 0.38 ms either way); the title (1,153 writes,
all settled) 0.24 ms.

**Verification** (all on the monitor-2 setup of `frame-rate.md`; recordings and review pictures stay outside the repository):

| Check | Result |
|---|---|
| The user's recording (a copy; `yugioh_fk --framegen-offline`, which runs the production `pair_ticks` on the recorded writes) | with the matching off the pairing is the recorded one to the last write (only tick 2806, which has no previous tick in the file, differs); with it, **exactly the 5 swapped ticks** (2819, 2842, 2843, 2846, 2879) pair differently (1,260 writes each: the three dragons' meshes, 410 blocks matched by MOTION in all), every other tick is identical, `flight_view.py` reports **0 swaps** and 0 refused jumps (was 5 and 156). Each swapped tick gets the viewer's best match |
| The user's two title recordings | no swaps before or after; every block "same", the same pairing |
| Live, three Blue-Eyes (CHALLENGE, `--autoplay` on the formation screen, paced, `PORT_DISPLAY_HZ=144`, 144 presents per second, three recordings of 3 s each) | old pairing (`PORT_FRAMEGEN_INST=0`): swaps in 3 ticks of each recording (every 30th tick), 1,548 / 1,287 / 1,548 writes refused, 12 / 21 / 12 frames flagged by the flicker measure (worst e 0.88 to 1.12); new: **0 swaps**, 0 refused, **0 flagged** (worst e 0.21), MOTION in exactly the ticks that swapped before |
| The 30 Hz path against the build of main (9b421a7e), battle demo (`PORT_SEED=1`, paced, 3,101 ticks, `dev.overlay` off), screenshots at ticks 900, 1800, 2700, 2800, 2900, 3000, 3100 | **0 of 2,073,600 pixels differ in all 7** (with the overlay on, the only differing pixels are the overlay's frame-time numbers) |
| The same seed at 30 Hz (main and this build), 120 Hz (3.99 presents per tick) and 144 Hz (4.73), `PORT_TRACE_BATTLE=1` | the 37 battle state lines (phase, order, hit points, energy) are **identical** in all four runs |
| Ticks per second | 3,101 ticks took 105.14 s on main at 30 Hz, 105.16 s on this build at 30 Hz and 105.18 s at 144 Hz (the same to 0.05 s, start-up and the 7 screenshots' 150 ms delays included; without screenshots 103.64 s at 144 Hz and 103.65 s at 120 Hz): **30 ticks per second** at 144 |
| Audio | the WAV dump of a scripted title run (turbo, 1,500 ticks, 6,399,404 bytes) has the same SHA-1 (`10187d82e73faf7a8128cf2bbe7fd5a91c6e0e59`) on main at 30 Hz, this build at 30 Hz and at 120 Hz |
| Live recordings of the title (tick 900) and two stretches of the battle demo (ticks 2750 and 3050) at 144, new and old pairing | no swaps in either; in the demo's stretches every block of identical models is matched by draw order (40,848 blocks, none by motion, none ambiguous: the draw order did not change); flicker-measure flags 2 / 43 / 12 (new) against 0 / 45 / 9 (old): the game's own effects and fades, not the pairing |
| `--selftest` | all pass (801 checks, 779 on main plus the 22 new ones: the assignment against brute force, two to five models in every order, a mesh with no information, close and meeting models, nothing changed, a teleport, a model that appears or goes away, two sets of models, 80 models, 300 random scenes, and three models standing still while the camera dollies 14 units, matched again once the camera's motion is known: the two checks of that case fail with `PORT_FRAMEGEN_CAM=0`) |
| `playability_flows.py win` at 144 Hz (unpaced, muted, MSAA off, scratch memory card) | passes: mission 1 won (10 battles), mission 2's map with 6 bases, 0 checks failed |
| `python tools/test_flight_view.py` | the swap is reported on a version 1 recording (by draw order) and not on a version 2 recording (by motion); ambiguous blocks are reported and not judged |

## Shadows (2026-10-11)

**The bug (user report).** In the title's battle demo at `graphics.fps = 144` (wide, 4x internal resolution, MSAA 8x, 144 Hz monitor) the monsters' shadows on the ground looked wrong: some
stretched, some jittered against their monsters. Not seen at 30 fps.

**Bisect** (how the settings were ruled in and out; the measure is "how many pixels of the replay of tick N at alpha 0 differ from the live frame it must reproduce": at alpha 0 a replay shows the previous tick's
pose, which is exactly the live 30 Hz frame N, so anything that is not interpolated consistently shows; `a0matrix.py` in the scratch tools; battle demo `PORT_SEED=17`, 1280x720, MSAA off, turbo; ticks 2700, 2705, 2710, 2830, 2850; the build before this change):

| Setting | Pixels differing (ticks 2700 / 2705 / 2710 / 2830 / 2850) | Symptom |
|---|---|---|
| `graphics.fps = 30` (no replay) | the live frame itself | **none**: shadows are exactly what the game draws, in every aspect |
| `graphics.interpolation = false` at 120 Hz (`interp_off.py`) | all replays of a tick are pixel-identical to the live frame | **none**: the replay is not the cause either |
| 120 Hz, interpolation on, `wide` | 1903 / 2380 / 931 / 2065 / 1925 | **both** (edges of every shadow differ) |
| ... `4:3` | 1368 / 1838 / 739 / 1683 / 1242 | the same |
| ... `stretch` | 1835 / 2401 / 1003 / 2370 / 1756 | the same |
| ... `display.hud_anchor = center` | 1903 (tick 2700) | the same |
| ... `PORT_FRAMEGEN_INST=0` / `PORT_FRAMEGEN_CAM=0` | identical to the line above | not involved |
| ... 4x internal resolution, MSAA 8x (the user's) | more pixels (longer edges), same places | the same |
| ... window 1366x768 with `PORT_VIEWPORT_SNAP=1` / `=0` (today's sub-viewport snap) | 2028 / 2694 / 1099 / 2332 / 2243 against 2150 / 2803 / 1170 / 2515 / 2379 | the same (the snap is not involved) |
| depth-copy drop under MSAA | not involved: the shadow map's copy is a colour copy (`GX_CTF_R4`, format 32) | |

So both symptoms need frame generation with interpolation on, at any aspect, resolution or MSAA setting: they are one bug.

**Cause.** The shadow is a render-to-texture: `light_shadow_prepass` (`light.c`) fits a shadow camera (orthographic for the sun, `HSD_ShadowSetViewingRect`: its rectangle covers the monsters' bounding spheres plus 16 units) to the monsters of the
tick, renders them into a 512x512 pass (`HSD_ShadowStartRender`) and copies the picture into the shadow texture; `HSD_ShadowEndRender` then computes `tobj->mtx` = projection x view of the shadow camera, and for every receiver material
`tobj.c` (`TObjSetupMtx`, `TEX_COORD_SHADOW`) loads `T = tobj->mtx x inverse(view of the current camera)` as a post-transform texture matrix (`GXLoadTexMtxImm`, XF 0x500..), so that the receiver's view-space position gives the shadow map's texture coordinates.
Frame generation interpolated every position, normal and projection matrix of the stream, the shadow pass included (the casters' model-view matrices and the shadow camera's projection), but `T` is in the texture matrix range
that is deliberately not interpolated (UV scrolls, environment maps), so an in-between frame **rendered the shadow map as it was between the two ticks and read it with the matrix of the tick's end**. The error is `(1 - alpha)` times what `T` changes in one tick: a shadow offset from its monster at the first present of each tick, sliding back to the right place at the last, and
snapping again at the next tick (**jitter**: 30 Hz steps of the shadow against the smooth monster), and since `T` carries the size of the shadow camera's rectangle too, a shadow whose rectangle grows or shrinks as the monsters move apart or together is drawn at one scale and read at another
(**stretch**). Measured in the demo (`PORT_TRACE_GX3D`): in a quiet tick `T` changes by 0.3 percent (1 to 2 texels of 512), in the lunge of ticks 2889 to 2890 the shadow scale changes by 6.3 percent and the translation by 0.14 of the whole map (70 texels), and the in-between frames of that tick showed the dragon's shadow as spiky fragments
(`fbkshd_review/k4_2890.png`, `flight_tick2890.png` of the development machine).

**Fix** (`port_framegen.c`, `port_shadow_gx.c`; no decomp source changed). The shadow matrices are interpolated with the pass that renders their map:
1. **Marked where the game makes them.** The stream cannot tell a shadow matrix from a UV matrix, so `CMakeLists.txt` compiles `tobj.c` with `HSD_CObjGetInvViewingMtxPtrDirect` redirected to `port_shadow_inv_view` (the one place that function is used in `tobj.c` is the shadow case); it only sets a flag, and the
   `GXLoadTexMtxImm` wrapper (`port_gx3d.h`) calls `port_texmtx_loaded` after every load, which gives the flagged matrix's values to `port_framegen_note_shadow_mtx`. A held tick keeps the values it was told (at most 64 distinct ones); the stream walker takes the XF writes of 12 words in 0x500..0x5FF
   that carry exactly such a value as `ShadowRec`s (kept apart from the position, normal and projection records, so the pairing of identical models, the camera estimate and the flight recorder are untouched).
2. **Paired** like the other matrices (slot, the draw that follows, occurrence), then one partner per distinct value: every write that carries the same value takes the partner of the first one that found one, so that all receivers of one shadow move together (a mesh drawn in one tick only has no partner of its own).
3. **Interpolated linearly** (`shadow_eval`: all 12 words, end points exact). `T` is a product of the shadow camera's projection (linear in time over a tick, the same six parameters the pass's own projection write is lerped by), a view with a fixed rotation (the light's direction) and a translation that follows the monsters, and the inverse of the camera's view; each is linear over one tick up to
   second-order terms, whose size is the product of two per-tick changes (a fraction of a texel in the demo), so a plain blend is what the pass's own interpolation implies. A pair is **refused** when it is identical, not finite, or when the scale of the s or t row changes by more than a quarter in one tick (the same rule that refuses the shadow camera's projection; a map drawn with the tick's projection must be read with the tick's matrix), and in ticks that are not interpolated at all (cut, scene change, pause).
4. **Patched and restored** with the other matrices (`shadow_patch`), and the last write of each slot is repeated unpatched after the stream (`build_suffix`) so that Aurora's texture matrix memory is the live frame's. `PORT_FRAMEGEN_SHADOW=0` switches it off (the old behaviour); `PORT_FRAMEGEN_TRACE=1` prints "shadow texture matrices: n noted by the game, n writes, n paired, n moving" per tick.

**Verification** (monitor 2, windowed, muted, scratch card; "base" is the build of `86335394`):

| Check | Result |
|---|---|
| Replay at alpha 0 against the live frame it must reproduce, ticks 2700 / 2705 / 2710 / 2830 / 2850, wide | base 1903 / 2380 / 931 / 2065 / 1925 pixels, **now 126 / 89 / 36 / 0 / 19** (the rest is the sword's flame, an effect that is not interpolated); `4:3` 123 / 58 / 36 / 0 / 12, `stretch` 171 / 84 / 45 / 0 / 16; tick 2870: 7219 -> 2219 (an effect's glow) |
| The same in the story run's first battle (the intro's camera dolly, `story_input.py --battle`), ticks 9400 / 9410 / 9420 / 9500 / 9600 | base 327 / 3324 / 7833 / 4708 / 2731, **now 13 / 2204 / 6663 / 10 / 0**; what is left at 9410 and 9420 is the HUD's "A" button sprite and bars |
| Evenness: pixels changing between consecutive presents in the dark areas (K = 4, `steps.py`), steps across a tick boundary against steps inside a tick | quiet ticks 2700 to 2706: ratio 1.53 -> **1.00**; 2880 to 2886: 1.51 -> 1.25; the lunge 2889 to 2896: 2.48 -> 2.13 (the glows of the skill's effect step at 30 Hz by design); the story's first battle, intro dolly (ticks 9396 to 9412): 2.02 -> **1.13**, and 9500 to 9508: 1.38 -> **1.00** |
| In-between frames in the lunge (K = 4, `k4sheet.py`) | base: fragmented, stretched shadows at alpha 0.25 and 0.5 of tick 2890; now one shadow that follows the monster. The same in the user's configuration (1920x1080, wide, 4x, MSAA 8x) and in a real-time 144 presents per second recording (`PORT_DISPLAY_HZ=144`, paced, flight recorder, ticks 2812 to 2902, `flight_sheet.py`) |
| Flicker measure of those two recordings (`flight_view.py --roi 0,0.45,0.8,1`, 2.99 s, 405 to 414 frames) | median e 0.640 -> **0.535**, p90 of e/s 1.22 -> **1.04**, flagged frames 68 -> 58; the worst frames of both are the skill's flash at tick 2889 (e 26, not a matrix); no pairing swap, no walk failure |
| The 30 Hz live path against the base build (`PORT_SEED=17`, paced, MSAA off, frames 2300, 2500, 2700, 2710) | `wide` and `4:3`: **pixel-identical** (0 pixels differ at threshold 0) |
| A replay at alpha 1 against the live frame (ticks 2700, 2705, 2830, also at 4x with MSAA 8x), and with interpolation off | pixel-identical |
| `playability_flows.py win` at 144 (`PORT_GRAPHICS_FPS=144`, turbo, scratch card) | passes: mission 1 won (10 battles), mission 2's map with 6 bases, 0 checks failed; a 144 Hz paced run of the battle demo (3,000 ticks, flight recorder on) and the counters runs above: no crash, 0 walk failures |
| `--selftest` | 854 pass, 0 fail with default settings, 856 with a copy of the user's ini (845 plus the 11 new checks: a noted matrix is found and an unnoted UV matrix is not, pairing, alpha 0 / 0.5 / 1 and restoring the stream, receivers that share a matrix, a mesh without a partner, unchanged, a 40 percent scale jump, an out-of-range value, two shadows, no previous shadow) |
| Counters (battle demo, seeds 17, 1 and 28, 3,150 ticks each, 9,360 ticks that were walked, K = 1, `PORT_FRAMEGEN_TRACE`) | identical before and after: 24,827,164 matrix writes, 24,774,342 paired, 20,213,653 moving, **1,842 refused as jumps**, **0 walk failures**, 0 cuts, 6 ticks not interpolated; new: 25,766 shadow matrix writes, 25,740 paired, 25,688 moving |

**What is left.** Everything that is not a matrix write is still drawn at the tick's value: the game's soft-shadow blur quads (built from immediate vertices in shadow-view space, so they would sit at the tick's end; the demo and the battles run with 0 blur passes, `light_set_shadow_blur_passes(0)` in `unit_8009C110.c`),
effects' own geometry, and the HUD. Long thin shadows in some arenas (arena 1 by day: a low sun, the shadow camera looks along the light, a pole's shadow runs 10 times its height) are what the game draws at 30 Hz too; they were **not compared with Dolphin** (the references have the rock and beach arenas by day only: `lighting.md`). Comparisons at 4x resolution with MSAA 8x are visual only:
two runs of that configuration of the same build are not frame-identical (a monster's pose differs in places, so the alpha-0 comparison of the table cannot be made there: 4x alone and MSAA 8x alone are deterministic; not investigated).

## The camera's own motion (2026-10-09)

Before, every position matrix was judged on its own: a translation of more than 35 percent of the object's own distance in one tick was a jump
and the object stepped at 30 Hz while the others glided. In a fast dolly the near objects moved the most relative to their distance, so they
were refused and the far ones were not (in the battle intro, ticks 9386 to 9424 of the story run: 3,588 of 71,409 matrices, 5 percent of
them, 553 of 1,830 in the worst tick), which looked like tearing between objects.

`estimate_camera` now finds the camera's motion first. A model-view matrix is the view times the model, so everything that stands still in the
world moves in view space by the same rigid motion when the camera moves: `A' = R A`, `t' = R t + c`, the same `R` and `c` for all of it.
For a sample of the paired position matrices (up to 384) it takes the rotation `R = Q_b Q_a^T` (the rotation parts of the Gram-Schmidt
decomposition the interpolation already makes) and the translation `c = t_b - R t_a`, and looks for the `(R, c)` the most pairs agree on
(within 0.01 degrees and 2e-5 of the distance: the things that stand still agree to the rounding of the floats; 48 candidates against the
whole sample). It needs a sixth of the sample and at least six pairs to agree; a camera that did not move (under 0.02 degrees and a negligible
translation) is no motion and nothing is done, so a still camera costs nothing and changes nothing.

With a camera motion each pair goes through a decision tree:

1. It stands still in the world (`b' = R^T (b - c)` equals `a` within the rounding): `camera only`. At alpha it is `a` moved by the camera at alpha
   (slerp of `R` from the identity, `c` scaled), so every static thing moves on the same path and no seam opens between neighbours.
2. It moves in the world: `b'` is judged as before (jump limits of a translation, a turn, a scale; a refused one steps), interpolated in the
   previous tick's view space, and the camera's motion at alpha is applied on top. A monster walking while the camera dollies is half way in
   the world (its own motion plus the camera's), its feet stay on the ground.
3. It moves with the camera (a sky dome, something attached to the view: no translation): step 2's judgement fails (it "moves" by the
   camera's inverse), and the old judgement in view space accepts it (nothing moved), so it stays put.

The normal matrices follow the position matrix of their draw (same decision, rotation only). A camera that turned more than 30 degrees, or
moved more than 0.6 of the scene's distance (the median over the sample, not that of what stands still with the camera: a battle's monsters are
30 units from the lens and the arena 400) in one tick has cut: the tick is not interpolated, as before.

| Story scan (12,500 ticks to the first battle's results, unpaced at 120 Hz, `PORT_FRAMEGEN_TRACE=1`) | before (`PORT_FRAMEGEN_CAM=0`) | after |
|---|---|---|
| matrices refused as jumps, all scenes | 40,930 | **6,269** |
| battle (scene 3) | 39,953 in 94 ticks | 5,870 in 34 ticks |
| map (scene 6) | 564 | 287 |
| the intro's dolly, ticks 9386 to 9424 | 3,588 of 71,409 | **2** |
| scene cuts found | 4 | 4 (the same ticks: 807, 7094, 9279, 12340) |
| ticks in which a camera motion was found | | 21 (-2), 324 (battle), 421 (map), 60 (demo) |

What remains refused in the battle are objects that really jump (a skill effect's models appearing: 552 matrices in the same ticks, the camera not found
because under a sixth of the sample agree). Replays at alpha 1 are still pixel-identical to the live frame (battle intro ticks 9400 to 9402: 0 pixels differ); the
steps between presents are as even as without the camera (PSNR between consecutive presents 45 dB inside a tick, the same as with the
old judgement; with looser tolerances (0.15 degrees, 3e-4 of the distance) the static things carried an error of up to a tenth of a unit and it
dropped to 36 to 43 dB, which is why the tolerances are tight).

Self-tests (`--selftest`, `test_camera`): a camera that dollies 14 units and turns 3.4 degrees in a scene of 14 pieces of scenery in a ring (25 to 65 units away), a
walking monster and a sky dome: the motion is found (3.4 degrees), nothing but the sky is refused by the estimate (without it three or more are),
every piece of scenery is within 0.5 units of the half-way view of the camera at alpha 0.5, the monster is half way in the world, the sky does not drift, alpha 1 is the tick, a camera that
stood still is no motion, and two cuts (75 degrees; a jump of more than half the distance) are cuts. `PORT_FRAMEGEN_CAM=0|1`,
`PORT_FRAMEGEN_CAM_ROT` and `PORT_FRAMEGEN_CAM_TRANS` switch it and set the cut limits; `PORT_FRAMEGEN_TRACE=1` prints the camera of every tick,
`=3` also the clusters of `(R, c)` in the sample (what stands still, what moves with the camera, what is far).

## What is interpolated, and what is not

| Interpolated | Not (stepped at 30 Hz, exactly as the original draws it) |
|---|---|
| position (model-view) matrices of every model, including joint animation of envelope (skinned) models | the 2D HUD: prims carry their positions in their vertices, so windows sliding in, the gauge needle, damage numbers and the cursor move at 30 Hz. A marker that is placed over a 3D unit is computed from the tick, so it can run ahead of the interpolated unit by up to a tick |
| normal matrices (lighting follows the interpolated pose) | the other texture matrices (UV scroll, environment maps), lights, fog, colours and fades |
| the camera: perspective projection parameters | geometry the game builds from immediate vertices each tick (trails, strips): its draw hash changes, so it has no pair |
| the shadow-map camera and every other pass of the stream, since matrices are interpolated wherever they appear; the texture matrices of the shadow receivers, which read the map that pass renders ("Shadows" above) | the 2D camera and viewports |

Why not 2D: the HUD's prims have no stable identity across ticks (the position is in the vertex data the identity is hashed from), and pairing
them by texture and order would put text glyphs and windows at risk of swapping. It is the natural next step (pair by texture, vertex format and
order, interpolate vertex positions that moved by less than a limit); it was left out of this change and is listed under open points.

## Hold-to-fast-forward (2026-10-13)

While the fast-forward key is held (`fast-forward.md`) this layer is bypassed: the silent ticks of a group are held back whatever the rate is and their commands are dropped (`port_framegen_tick_discard`), and the shown tick is a live tick, presented once and not interpolated (`port_framegen_set_ff`). After the release the first held-back tick has no previous tick to pair with, so it is shown as it is and interpolation resumes with the next one. Checked at 120 fps in an unpaced run: 801 ordinary ticks, 3,204 presents, none for the fast-forwarded ticks.

## Verification

All runs: `PORT_WINDOW_POS=2080,100` (the 59.94 Hz second monitor), `--mute`, `--card-dir` a scratch folder, the build of this branch, 1280x960 window unless said.

| Check | Result |
|---|---|
| `--selftest` (walk, pair, math, copy references, camera) and `pcbuild.py census` | 420 checks, 0 failures; nothing missing |
| Logic is unchanged: ticks per second | 30.01 to 30.03 in every paced run above (windowed and fullscreen, 60 / 120 / `display`); 29.96 in the run with live window changes |
| Logic is unchanged: game state | the battle demo (`PORT_SEED=1`, `PORT_TRACE_BATTLE=1`, paced, 3,100 ticks): the 71 state lines (phase, order, hit points, energy per frame) are **identical** at 30 Hz, at 120 Hz (capped to 59.94: 2 presents per tick) and at 120 Hz with the cap lifted (`PORT_DISPLAY_HZ=144`: 4 presents per tick) |
| Audio is unchanged | the WAV dump of a scripted title and menu run (unpaced, 1,500 ticks, 6,399,404 bytes) has the same SHA-1 (`afc7786e7a3ea852dcda663223fc74dfae33510c`) at 30 and 120 Hz |
| Playability flows at 120 Hz (`playability_flows.py win`, `saveload`; unpaced; my own exe and card folder) | both pass on the final build (`win`: mission 1 won, mission 2's map with 6 bases; `saveload`: save, restart, LOAD GAME restores the data, ASSEMBLE TEAM and mission 2 play; 0 checks failed in each) |
| Soak: 38,500 ticks at 120 Hz, 30,000 frames of random pad input after mission 1's map (unpaced) | no crash; 154,000 frames presented (4.00 per tick); 29.8 million matrices interpolated; 0 streams that could not be walked; final scene the map |
| Resizing, minimising and fullscreen at 120 Hz | minimised and restored three times, windowed and fullscreen: no crash, 33.3 ms per tick afterwards. A scripted sequence (`--settings-script`: wide, 1000x700, fullscreen on and off, stretch, 1700x900, VSync on and off, 4:3) ran through. Alt+Enter itself was not pressed (the script calls the same setter) |
| The 30 Hz path against the build of main (`story_input.py --battle`, one `--shot` per listed tick, 17 ticks from the title to the battle) | 15 ticks pixel-identical (title, menus, hero select, dialogues, the map, the first battle). Two ticks (7500 and 9100, the map scene after START BATTLE) differ in the 3D picture (ground black and untextured in this build): **not caused by this branch's code**, see open point 1 |
| The camera's motion (story scan, selftest) | "The camera's own motion" above |
| A replay at alpha 1 against the live frame (battle demo, `PORT_SEED=1`, ticks 2600 and 2601; unpaced, K = 4) | **pixel-identical** (0 pixels differ). The same in the battle intro (5 ticks), title, a movie frame, widescreen and the pause screen (earlier runs of the same replay code; the camera changes since touch only the matrices) |
| Decomp side | `strip_check.py` on `pobj.c` against main: OK (the `TARGET_PC` blocks stripped, the text is main's); `ninja`: `build/GYFEA4/main.dol: OK` and `233 files OK`; `equiv_check.py --no-detail`: the 5 accepted main.dol WARNs only; `pobj.o` byte-identical |

Earlier checks of the replay machinery (all at 120 Hz, unpaced unless said): in-between frames move evenly (battle demo tick 2600: 0.45 percent of the pixels differ between consecutive presents, only the moving monsters); the pause screen's replays are not interpolated;
settings changed live (60, 120, 144, interpolation off and on, 30, unlimited, `display`) follow at once; a refused present (`PORT_FRAMEGEN_DROP`) keeps the stream and joins it to the next tick's; the F1 menu draws and responds.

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
the numbers are the game thread's wall time, which includes waiting for Aurora's worker. A paced battle run at 144 Hz (windowed, the cap lifted by `PORT_DISPLAY_HZ`): a present 1.3 ms, the game's own tick 0.7 ms, tick preparation 0.7 ms on average (3.7 to 4 ms in the heaviest battle ticks: the stream walk 1.2 and the pairing 2.9);
37 frames left out in 3,100 ticks.

## Diagnostics and test hooks

| Switch | Meaning |
|---|---|
| `PORT_GRAPHICS_FPS=<n\|display\|unlimited>`, `--set graphics.fps=...` | the frame rate (same as the setting) |
| `PORT_FRAMEGEN_TRACE=1` | one line per held tick: stream size, matrices, pairs, how many move, how many were refused, how far the matrices moved (average and largest translation as a fraction of the object's distance, the largest turn in degrees), cut or walk failure; and, when they changed, Aurora's draws skipped for want of a pipeline and the pipelines created since the last tick (`before tick N: ...`, patch 0003's counters) |
| `PORT_FRAMEGEN_TRACE=2` | also the pairs whose interpolation at one half strays more than 8 percent from a plain lerp (these are rotations of tens of degrees in one tick: the slerp is the right one) |
| `PORT_FRAMEGEN_K=<n>` | deterministic mode: exactly n presents per tick at alpha j / n (unpaced runs do this by themselves with n = round(fps / 30)) |
| `PORT_FRAMEGEN_FORCE=1` | the held-back path even at 30 Hz (one present per tick): the replay of an unmodified stream, for comparing with the live path |
| `PORT_FRAMEGEN_ALPHA=<a>` | every present at this alpha (0 = the previous tick's pose, 1 = this tick's) |
| `PORT_FRAMEGEN_SHOT_DIR=<dir>` with `PORT_FRAMEGEN_SHOT_FRAMES=a,b,c` (or `_FROM` / `_TO`) | a screenshot after every present of those ticks, `tNNNNN_pJ.png` (game content: keep it outside the repository) |
| `PORT_SHOT_DELAY_MS=<ms>` | wait before a screenshot is taken. **Needed in unpaced runs**: they present faster than the compositor shows, and a `PrintWindow` right after a present returns an older frame (this cost hours: such shots looked like a 35 percent difference). 100 ms makes `--shot` and the line above exact |
| `PORT_FRAMEGEN_STATS_FROM=<tick>` | the timing and present counts of the summary start at this tick |
| `PORT_FRAMEGEN_DROP=<tick>` | Aurora "refuses" the first present of that tick (tests the keep-the-stream path) |
| `PORT_FRAMEGEN_STALL=<tick>:<ms>` | the first present at or after that tick takes `ms` longer, once (a pipeline wait; `tools/framegen_stall_test.py`) |
| `PORT_FLIGHT_SAVE_AT=<frame>` or `s<scene>+<ticks>` | the flight recorder (when on) saves its ring at the start of that game frame, or that many ticks after the first tick of that scene (`s3+150`: five seconds into the first battle); works on the live 30 Hz path too |
| `PORT_FRAMEGEN_DUMP_DIR=<dir>` with the shot list (`PORT_FRAMEGEN_SHOT_DIR` and `_SHOT_FRAMES` / `_FROM` / `_TO`) | the raw GX command stream of those ticks as `tNNNNN.bin` (game content: outside the repository). A parser of it (commands, matrix writes masked) shows exactly what Aurora received; two ticks with the same state differ only in matrices, lights and texture-matrix writes |
| `PORT_FRAMEGEN_KILL_VS=<n>` | turns every draw whose vertex is `n` bytes into NOPs (a bisect: it found the shape-animation draws of `model-archives.md`, 26 bytes per vertex) |
| `PORT_FRAMEGEN_JUMP_TRANS`, `_JUMP_ROT`, `_JUMP_SCALE` | the jump thresholds (0.35, 100 degrees, 4) |
| `PORT_FRAMEGEN_INST=0` | pairs identical models by draw order only (the behaviour before 2026-10-11; for comparing recordings) |
| `PORT_FRAMEGEN_SHADOW=0` | the shadow receivers' texture matrices keep the tick's value in every present (the behaviour before 2026-10-11; for comparing: shadows slide and change size between ticks). `PORT_FRAMEGEN_TRACE=1` also prints the shadow matrices of each tick |
| `PORT_FRAMEGEN_INST_AMB=<rel>[,<abs>]` | when another match counts as nearly as good: the relative margin (default 0.5) and the tolerance per sampled write (0.002) |
| `yugioh_fk.exe --framegen-offline <in pairs.bin> <out pairs.bin> [--no-inst] [--ticks]` | no window, no disc: re-pairs a flight recording's ticks with the code the game runs and writes the result as pairs.bin version 2 (put it next to the recording's presents.csv to look at it with `flight_view.py`); per-tick lines with `--ticks`, the time per tick at the end |
| `PORT_FRAMEGEN_CAM=0\|1`, `_CAM_ROT`, `_CAM_TRANS` | the camera's motion on and off (the old per-matrix judgement), and the cut limits (30 degrees, 0.6 of the scene's distance) |
| `PORT_FRAMEGEN_TRACE=3` | also the clusters of `(R, c)` the camera estimate finds in the sample (what stands still, what moves with the camera, what is far) |
| the flight recorder (`flight-recorder.md`) | **a recorder for exactly what was presented**: the last N seconds of every presented frame (interpolated ones included) with the pairing of every tick (which write was paired with which, interpolated, stepped or refused, the draw order, the matrices of both ticks) and the timing of each present; F10 saves it, `tools/flight_view.py` measures flicker and reports pairing swaps of identical models. Developer tab, off by default |
| `PORT_DISPLAY_HZ=<hz>` | overrides the display's refresh for the cap and for `display` (tests: lifts the cap on a slower monitor) |
| `PORT_TRACE_DISPLAY=1` | prints the refresh of the display the window is on when it changes |
| `PORT_TRACE_GX3D=<first>-<last>`, `PORT_DL_RANGE=<first>-<last>` (with `PORT_DL_FRAME`) | the GX state trace of those game frames, with texture, array and display-list hashes; and a bisect that draws only those display lists of each frame (`lighting.md`, `model-archives.md`) |
| status line (`--log-every`) and the final summary | presents and ticks, the last tick's stream, matrices, pairs, moving, refused; totals, the timing of a present and its parts, Aurora's last frame (draw calls, uploads) |

The scratch tools used for the runs (not in the repository, in `%LOCALAPPDATA%/Temp/ps/fbkp_tools/` of the development machine): `run.py` (standard
launcher), `story_shots.py` (story script plus in-between screenshots, `--live` for the reference), `pngcmp.py` (pixel comparison, diff image),
`alpha_sweep.py`, `soak.py`.

## Files

`src/port_framegen.c/.h` (everything above), `port_framegen_inst.c/.h` (blocks, groups, the matching of identical models), `port_framegen_offline.c` (`--framegen-offline`), `port_fifo_tap.cpp` (the three Aurora functions), `port_shadow_gx.c` (marks the shadow texture matrices; `tobj.c` is compiled with `HSD_CObjGetInvViewingMtxPtrDirect=port_shadow_inv_view`), `port_selftest_framegen.c`,
`port_loop.c` (the tick calls, `port_loop_pump_events`, the summary), `sdk_vi.c` (the wait), `include/dolphin/gx.h` (`GXDrawDone` redirect),
`port_display.c` (the display's refresh, VSync for `display` and for fullscreen), `port_menu.cpp` (the Enhancements tab), `port_screenshot.c` (`PORT_SHOT_DELAY_MS`),
`gx3d_trace.c`, `compat.c`, `port_display_gx.c` and `port_gx3d.h` (trace additions), the flight recorder's hooks (`flight_publish_tick` and the call in `do_present`; `MatRec` gained `cand` and `why`, which only record what `pair_ticks` decided), `port_flight*.cpp`, `decomp/src/sysdolphin/baselib/pobj.c` (the shape-animation byte order, `#ifdef TARGET_PC`).

## State and open points (2026-10-09)

**Status: experimental, off by default.** The default (30) runs the original live path: `port_framegen_tick_begin` returns 0, nothing is held back, and the loop
calls what `main` calls, in the same order. Above 30 everything in the verification table works; the logic runs at 30.0 ticks per second in every mode that was measured,
windowed and fullscreen. No Aurora source was changed; one decomp file changed (`pobj.c`, guarded).

What the follow-up of this date changed: the "flickering floor" of the first hand-off was not a frame-generation problem and not lighting: shape-animated scenery was read in the wrong byte order
(fixed, `model-archives.md`); fullscreen on the second monitor slowed the logic to 25.8 ticks per second because Aurora's Mailbox mode blocks every present there (fixed: VSync in fullscreen, a refresh cap,
presents that never delay a tick); fast camera moves are interpolated through an estimate of the camera's own motion (refusals in the story scan 40,930 to 6,269).

**2026-10-11, shadows:** the in-between frames drew the shadow map between the two ticks and read it with the matrix of the tick's end (shadows slid and changed size against their monsters at every tick); the receivers' texture
matrices are interpolated with the shadow pass now ("Shadows" above). To check on screen: a battle at 144 fps with the monsters moving (the demo's lunges, a real fight): the shadows should follow their monsters smoothly and keep their shape between ticks.

### Open points

1. **Closed 2026-10-10: the layout-sensitive difference in the game's lights** (map scene under an event dialog, story ticks about 7094 to 7900 and 9100: black ground in one build, too dark in another).
   Cause: the camera stack saved each light slot into `CamLightSave`, a console-sized byte blob, and read it back as a 64-bit `GameLight`, so the restore took each slot's `type` from the low byte of a pointer
   into the light table (a link-layout constant) and dropped the sun or the ambient light. Fixed in `decomp/include/game/camera.h` under `TARGET_PC`; details, evidence and checks: `lighting.md`, cause 4.
   The 30 Hz path differs from the build before the fix only at those ticks (the fix), and the two former layouts now draw them identically.
   Still open from the same trace: `HSD_TExpSetReg` (`texp.c`) assembles TEV constants in an **uninitialised local array** (`GXColor reg[8]`), so some `GXSetTevColor` / `GXSetTevKColor` calls carry stack garbage in channels the TEV does not use (original code; harmless as far as seen).
2. **The display-clocked regime (VSync with a rate at or above the refresh, fullscreen always) is not validated on an idle machine.** The numbers on the second monitor (1.7 presents per tick instead of 2, spacing deviation 10 to 11 ms) were taken while another game used 50 to 70 percent of the GPU;
   the logic is unaffected (30.0). Next step: rerun `pace.py`-style fullscreen runs (`--log-every 30`, the final summary) on an idle GPU; if the spacing stays uneven, predict the next vblank from the end of the last blocked wait and gate on that instead of on the average cost.
3. **Windowed VSync on a monitor whose refresh differs from the primary monitor's** is paced by the compositor: windowed `display` on the 59.94 Hz second monitor (the primary is 144 Hz) presented 88 frames per second, 2.9 per tick, unevenly (two thirds of them cannot be shown). A per-tick cap with a time-based alpha made it worse
   (two presents back to back, no blocking: nearly equal pictures); a cap needs alpha by index (`j / n`) in that regime. The default (VSync off, windowed) is not affected.
3b. **Identical models, what is not covered** (2026-10-11): a group of more than 64 identical moving models whose draw order changes keeps the draw order's partner only where it is clearly the best of its window and is otherwise not interpolated
   (never re-paired); the title menu's flicker that the user also reported has no pairing problem in the two recordings of it (no swap, nothing refused): it is not explained by this change.
4. **The 2D HUD is stepped at 30 Hz and markers can lead the interpolated 3D unit** (design decision above; the optional 2D markers following 3D units were not started).
5. **Tick preparation** (stream walk and pairing, 3.7 to 4 ms in the heaviest battle ticks) is dead time at the start of every tick; at 240 Hz it takes a fifth of the tick. Aurora evicts texture objects after 600 presented frames (5 seconds at 120 Hz): the re-uploads were not measured.
6. `SCENE.MRG` records 1, 11 and 14 carry shape sets (like the arena 8 forest) but the scenes that load them were not seen; the fix applies to them as well but was not looked at on screen.
7. Not run: the `playability_flows.py lose` and `soak --paced` flows; Linux and macOS; `graphics.resolution` above 1x with `--aspect stretch` at a high rate; a real Alt+Enter key press with frame generation on.

Screenshots and videos (game content, outside the repository, first in `%LOCALAPPDATA%/Temp/ps/fbkq_shots/`, `fbkq_video/`; the light-bug material has moved to `%LOCALAPPDATA%/Temp/ps/reference/light_bug/`): the floor fix before and after (`video_fix`, `video_seed1`), the 30 Hz comparison against main (`cmp30*`). The light fix of 2026-10-10: `%LOCALAPPDATA%/Temp/ps/fbkr_shots/`.
