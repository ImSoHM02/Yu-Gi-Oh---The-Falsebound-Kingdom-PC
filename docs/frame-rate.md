# Frame rate above 30: interpolated frames

Experimental, off by default. The game's logic, drawing and timing run exactly as on the console, 30 ticks per second (two virtual retraces per tick). With
`graphics.fps` above 30 the picture is presented more often: each tick is drawn once by the game, and the frames in between are
that tick's draw commands replayed with the camera and model matrices **interpolated** between the previous tick and this one. Rates:
30 (the original, the default, the live path unchanged), 60, 90, 120, 144, 165, 240, `display` (the refresh of the monitor the window is on, paced by VSync)
and `unlimited`; a fixed rate above the refresh of the monitor the window is on is capped to it (120 on a 59.94 Hz monitor presents at 59.94).
The default (30) runs the original live path: `port_framegen_tick_begin` returns 0, nothing is held back, and the loop calls what `main`
calls, in the same order. One decomp file has a PC edit that frame generation made visible (`decomp/src/sysdolphin/baselib/pobj.c`,
`#ifdef TARGET_PC`: the byte order of shape-animated meshes; `model-archives.md`, "Shape animations").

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
game's code runs in the same order and the same number of times, so the logic is untouched by construction.

1. **Capture** (`port_GXDrawDone`, `port_fifo_tap.cpp`). `include/dolphin/gx.h` redirects the game's `GXDrawDone` (HSD's
   `HSD_VIGXSetDrawDone`, the last GX call of every game frame). In a held tick it flushes GX (`GXSetDrawDone`: the DRAWDONE command) and
   copies the FIFO buffer into the tick's capture, then empties the FIFO without processing it (`aurora::gx::fifo::get_buffer_*`,
   `clear_buffer`: three non-inline functions of Aurora's library, declared by hand), and calls the registered draw-done callback itself
   (HSD's `HSD_VIGXSetDrawDone` loops until it ran; Aurora would fire it from its worker when a present processes the DRAWDONE command, which
   would hang the game when a present is refused). The DRAWDONE commands are then taken out of the stream
   (`strip_drawdone` in `tick_end`). Aurora publishes nothing while its frame is not
   active, and the port starts the frame (`aurora_begin_frame`) only for a present. At 30 Hz the call goes to Aurora's `GXDrawDone`
   unchanged and the whole path is off.
2. **Walk** (`walk_stream`). The capture is read command by command as Aurora's command processor reads it. Sizes of draws need the
   vertex descriptor and attribute registers, so the walker tracks CP 0x50, 0x60, 0x70-0x97 (the arithmetic of Aurora's
   `calc_vtx_size`). It records the matrix writes (position matrices XF 0x000-0x077, normal matrices 0x400-0x459, the projection 0x1020),
   the DRAWDONE commands and the pointers of the EFB copy textures. A stream it cannot walk to its exact end (an unknown opcode, a draw that
   overruns) is presented as it is, uninterpolated, and counted (`walk failures`).
3. **Pair** (`pair_ticks`). A matrix write has no name in the stream, so its identity is built from the stream: **(kind, slot, ctx,
   occurrence)**, where *ctx* is a hash of the draw command that follows the write (HSD loads a primitive object's matrices right before its
   display list: the command byte, vertex count and first 96 bytes of vertex data) and *occurrence* counts writes with the same (kind, slot,
   ctx) earlier in the tick (two copies of one monster are told apart by their order). A projection takes the hash of the latest viewport
   instead of a draw. The same identity in the previous tick's stream is the same object's matrix one tick earlier. Drawing order does
   not matter, an object that is gone loses only its own pair, an object that appears simply has none.
   **Models drawn from the same data (identical streams) are the exception: their identity does not tell them apart, and the occurrence
   count is only their draw order. They are matched by how they moved ("Identical models" below), not by the order they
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
   own replay wrote (shadow maps); a tick that is not interpolated (pause) reads the last version written.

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
  | no VSync (windowed, the default) | **a plan per tick**: the number of frames is the rate's (a fraction is carried from tick to tick: 144 Hz is 4, 5, 5, 5, 5), the first goes out as soon as the tick is prepared, the others at an even spacing `T / n`; frame `j` shows `alpha = j / n` | the preparation of a tick (stream walk, pairing, interpolation set-up: up to about 4 ms in a battle) is dead time at the start of every tick; a grid that runs on across ticks lands slots in it and delays them (gaps of up to 12.5 ms at 144 Hz) |
  | VSync and a rate below the refresh (60 on a 144 Hz monitor) | a grid at the rate's period that runs on across ticks | the supply is far below the consumption: nothing queues |
  | VSync and a rate that is the display's (`display`, or any rate at or above the refresh, or `unlimited`) | **the display is the clock** (`g.blocking`): no grid, each present is issued as soon as the previous one was taken (`aurora_begin_frame` blocks until Aurora has a free frame, which is when the display has taken one), the frame's `alpha` is the time after that wait, and a present is only started if its whole expected time (the average of what the presents really took, the wait included) fits before the tick's end | any open-loop supply at the display's own rate drifts against the vblanks (the monitor never runs at the refresh it reports, and the tick's clock is exactly 60 Hz against 59.94) and crosses the part of the period where every present waits; the frame period then backs off and hunts |

* **A fullscreen swapchain is always presented with VSync** (`port_display.c`, `read_settings`): without it Aurora picks the Mailbox mode, and
  in fullscreen on Windows every present of that mode can wait about 25 ms for a free frame, so the game thread is blocked a quarter of
  every tick and the logic slows to about 26 ticks per second (a stall of more than four periods is forgiven by the retrace clock: it
  loses that time). With VSync a present costs about 0.5 ms and the ticks stay at 30.0. The VSync setting is therefore ignored in
  fullscreen (the menu says so).
* **Never delay a tick** (`expected_cost`): every present, the first of the tick included, is only started if it is expected to end no more
  than a millisecond after the tick's end; otherwise it is left out (the previous picture stays up one frame longer). A present that
  waited longer than two frame periods for a free frame leaves out the next opportunity as well, so that the queue drains. The
  cost is the average of the work of a present (`cost_ns`), or of the whole present with the wait (`cost_total_ns`) in the display-clocked
  regime. `aurora_begin_frame` itself is the only thing that can block the game thread; with the frame period capped by the refresh its
  wait is a few hundredths of a millisecond on average.
  **The two limits.** The average learns only from presents, so one present longer than a tick (Aurora waiting up to 500 ms for a
  frame's pipelines, `pipeline-seed.md` "Waiting for a frame's pipelines", at a battle's start on a cold cache) would put the estimate
  above a tick and leave every later present out for good: no picture while the game runs on. So a sample counts as one tick at most
  (such a present is an outlier, not the cost of the next), and the first present after a tick that showed nothing is never left out
  (`blank_ticks`). `tools/checks/framegen_stall_test.py` (144 fps paced, one present 700 ms longer at tick 200, `PORT_FRAMEGEN_STALL`)
  checks that the presents per tick recover afterwards.
* A frame period that the display does not keep up with (a wait of more than a quarter of a period, averaged) is stretched by 1/32 per present
  up to 1.5 times and creeps back; one wait (a missed vblank, a hiccup of the driver or compositor) changes nothing: reacting to single waits
  makes the period hunt.
* In grid and display-clocked runs the interpolation's alpha is the time of the frame (the slot, or the time after the wait), in plan runs it is
  `j / n`; `PORT_TURBO` runs (unpaced, deterministic) present exactly `round(fps / 30)` frames per tick at alpha `j / K`.
* Each present pumps the host events, so the window, the F1 menu and the gamepad shortcut respond at the presented rate; the game's pad is read
  once per tick. A refused `aurora_begin_frame` (minimised window) keeps the stream and prepends it to the next tick's.
* Statistics (`--log-every`, and at exit): the display's refresh, the period aimed at and in force, frames per second shown, the average wait
  in `aurora_begin_frame`, how many presents waited for a free frame, how many were left out, the spacing of the presents (average, deviation,
  longest, gaps longer than 1.5 periods), and what preparing a tick takes (walk and pairing).

## Identical models

Models drawn from the same data (three Blue-Eyes White Dragons in a team) give every mesh the same (kind, slot, ctx) identity, and the
occurrence count is only the order the game drew them in. The game swaps the draw order of such models now and then (about once a second
in Team Make Up), so pairing by order would join one dragon's matrices to another's and the in-between frames would blend the two: wing
sets jumping from one dragon to another for single frames.

**The matching** (`port_framegen_inst.c`, pure code with its own self test and an offline tool; `pair_ticks` calls it):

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
     a refused pair, instead of the few writes that exceed the limit (`bst` in `pair_ticks`). The jump flags are per block (per draw hash would refuse the normal matrices of every model that shared the hash).
   - *Large groups* (more than 64 blocks after the settled ones are taken out) are never re-paired: the draw order's partner stays if it is clearly the best of the blocks within 8 places of it,
     and otherwise the block is not paired. A partner outside that window cannot be found this way; the jump limit is all that guards those. (No such group has been seen: scenery that does not move is settled.)
6. **The recording** (pairs.bin version 2, `flight-recorder.md`) says for every write how its block was matched (`how`: unique, same, draw order, MOTION, AMBIGUOUS, new, large group),
   the block's number, its place among the identical blocks and the place of its partner in the previous tick, and the cost of the chosen match and of the best alternative.
   `flight_view.py` judges the pairing that was used, not the draw order's.

**Cost.** The matching adds under 0.1 ms to the pairing of a tick (three dragons of 41 meshes); a scene where nothing moves is settled
block by block at the cost of one comparison each.

**Checks.** `yugioh_fk --framegen-offline` runs the production `pair_ticks` on a flight recording's writes, so a recording of a swap
can be re-paired and judged with `flight_view.py` (no swaps, no refused jumps expected); `PORT_FRAMEGEN_INST=0` gives the draw-order
pairing for comparison. The self test checks the assignment against trying every way, two to five models in every order, a mesh with no
information, close and meeting models, a teleport, a model that appears or goes away, two sets of models, 80 models, random scenes,
and models standing still while the camera dollies.

## Shadows

Without the handling below, frame generation would draw the monsters' shadows wrong between ticks (some stretched, some jittering
against their monsters), at any aspect, resolution or MSAA setting, and only with interpolation on.

**Why.** The shadow is a render-to-texture: `light_shadow_prepass` (`light.c`) fits a shadow camera (orthographic for the sun, `HSD_ShadowSetViewingRect`: its rectangle covers the monsters' bounding spheres plus 16 units) to the monsters of the
tick, renders them into a 512x512 pass (`HSD_ShadowStartRender`) and copies the picture into the shadow texture; `HSD_ShadowEndRender` then computes `tobj->mtx` = projection x view of the shadow camera, and for every receiver material
`tobj.c` (`TObjSetupMtx`, `TEX_COORD_SHADOW`) loads `T = tobj->mtx x inverse(view of the current camera)` as a post-transform texture matrix (`GXLoadTexMtxImm`, XF 0x500..), so that the receiver's view-space position gives the shadow map's texture coordinates.
Frame generation interpolates every position, normal and projection matrix of the stream, the shadow pass included (the casters' model-view matrices and the shadow camera's projection), but `T` is in the texture matrix range
that is deliberately not interpolated (UV scrolls, environment maps), so an in-between frame would **render the shadow map as it was between the two ticks and read it with the matrix of the tick's end**. The error is `(1 - alpha)` times what `T` changes in one tick: a shadow offset from its monster at the first present of each tick, sliding back to the right place at the last, and
snapping again at the next tick (**jitter**), and since `T` carries the size of the shadow camera's rectangle too, a shadow whose rectangle grows or shrinks as the monsters move apart or together is drawn at one scale and read at another
(**stretch**). In a quiet tick `T` changes by about 0.3 percent (1 to 2 texels of 512); in a lunge the shadow scale can change by 6 percent and the translation by a seventh of the map in one tick.

**The handling** (`port_framegen.c`, `port_shadow_gx.c`; no decomp source changed). The shadow matrices are interpolated with the pass that renders their map:
1. **Marked where the game makes them.** The stream cannot tell a shadow matrix from a UV matrix, so `CMakeLists.txt` compiles `tobj.c` with `HSD_CObjGetInvViewingMtxPtrDirect` redirected to `port_shadow_inv_view` (the one place that function is used in `tobj.c` is the shadow case); it only sets a flag, and the
   `GXLoadTexMtxImm` wrapper (`port_gx3d.h`) calls `port_texmtx_loaded` after every load, which gives the flagged matrix's values to `port_framegen_note_shadow_mtx`. A held tick keeps the values it was told (at most 64 distinct ones); the stream walker takes the XF writes of 12 words in 0x500..0x5FF
   that carry exactly such a value as `ShadowRec`s (kept apart from the position, normal and projection records, so the pairing of identical models, the camera estimate and the flight recorder are untouched).
2. **Paired** like the other matrices (slot, the draw that follows, occurrence), then one partner per distinct value: every write that carries the same value takes the partner of the first one that found one, so that all receivers of one shadow move together (a mesh drawn in one tick only has no partner of its own).
3. **Interpolated linearly** (`shadow_eval`: all 12 words, end points exact). `T` is a product of the shadow camera's projection (linear in time over a tick, the same six parameters the pass's own projection write is lerped by), a view with a fixed rotation (the light's direction) and a translation that follows the monsters, and the inverse of the camera's view; each is linear over one tick up to
   second-order terms, whose size is the product of two per-tick changes (a fraction of a texel), so a plain blend is what the pass's own interpolation implies. A pair is **refused** when it is identical, not finite, or when the scale of the s or t row changes by more than a quarter in one tick (the same rule that refuses the shadow camera's projection; a map drawn with the tick's projection must be read with the tick's matrix), and in ticks that are not interpolated at all (cut, scene change, pause).
4. **Patched and restored** with the other matrices (`shadow_patch`), and the last write of each slot is repeated unpatched after the stream (`build_suffix`) so that Aurora's texture matrix memory is the live frame's. `PORT_FRAMEGEN_SHADOW=0` switches it off (for comparison); `PORT_FRAMEGEN_TRACE=1` prints "shadow texture matrices: n noted by the game, n writes, n paired, n moving" per tick.

**How to check it.** The measure is how many pixels of the replay of tick N at alpha 0 differ from the live frame it must reproduce
(at alpha 0 a replay shows the previous tick's pose, which is exactly the live 30 Hz frame N, so anything not interpolated consistently
shows): `PORT_FRAMEGEN_K`, `PORT_FRAMEGEN_ALPHA=0` and `PORT_FRAMEGEN_SHOT_DIR` against `--shot` of a 30 Hz run, in the battle demo
(`PORT_SEED=17`). What is left there is effects and the HUD, which are not matrices. The self test checks that a noted matrix is found
and an unnoted UV matrix is not, the pairing, alpha 0 / 0.5 / 1 and the restored stream, receivers that share a matrix, a mesh without a
partner, a scale jump, an out-of-range value, two shadows and no previous shadow.

**What is left.** Everything that is not a matrix write is drawn at the tick's value: the game's soft-shadow blur quads (built from immediate vertices in shadow-view space, so they would sit at the tick's end; the demo and the battles run with 0 blur passes, `light_set_shadow_blur_passes(0)` in `scene.c`),
effects' own geometry, and the HUD. Long thin shadows in some arenas (arena 1 by day: a low sun, the shadow camera looks along the light, a pole's shadow runs 10 times its height) are what the game draws at 30 Hz too; they have not been compared with Dolphin (`lighting.md`). Two runs at 4x resolution with MSAA 8x together are not frame-identical (a
monster's pose differs in places; 4x alone and MSAA 8x alone are deterministic; not investigated), so the alpha-0 comparison cannot be
made in that configuration.

## The camera's own motion

Judged on its own, a position matrix that moves by more than 35 percent of the object's own distance in one tick is a jump and steps at
30 Hz. In a fast camera dolly the near objects move the most relative to their distance, so they would be refused while the far ones
glide, which looks like tearing between objects. So the camera's motion is taken out first.

`estimate_camera` finds the camera's motion. A model-view matrix is the view times the model, so everything that stands still in the
world moves in view space by the same rigid motion when the camera moves: `A' = R A`, `t' = R t + c`, the same `R` and `c` for all of it.
For a sample of the paired position matrices (up to 384) it takes the rotation `R = Q_b Q_a^T` (the rotation parts of the Gram-Schmidt
decomposition the interpolation already makes) and the translation `c = t_b - R t_a`, and looks for the `(R, c)` the most pairs agree on
(within 0.01 degrees and 2e-5 of the distance: the things that stand still agree to the rounding of the floats; 48 candidates against the
whole sample). It needs a sixth of the sample and at least six pairs to agree; a camera that did not move (under 0.02 degrees and a negligible
translation) is no motion and nothing is done, so a still camera costs nothing and changes nothing.

With a camera motion each pair goes through a decision tree:

1. It stands still in the world (`b' = R^T (b - c)` equals `a` within the rounding): `camera only`. At alpha it is `a` moved by the camera at alpha
   (slerp of `R` from the identity, `c` scaled), so every static thing moves on the same path and no seam opens between neighbours.
2. It moves in the world: `b'` is judged by the jump limits (of a translation, a turn, a scale; a refused one steps), interpolated in the
   previous tick's view space, and the camera's motion at alpha is applied on top. A monster walking while the camera dollies is half way in
   the world (its own motion plus the camera's), its feet stay on the ground.
3. It moves with the camera (a sky dome, something attached to the view: no translation): step 2's judgement fails (it "moves" by the
   camera's inverse), and the plain judgement in view space accepts it (nothing moved), so it stays put.

The normal matrices follow the position matrix of their draw (same decision, rotation only). A camera that turned more than 30 degrees, or
moved more than 0.6 of the scene's distance (the median over the sample, not that of what stands still with the camera: a battle's monsters are
30 units from the lens and the arena 400) in one tick has cut: the tick is not interpolated.

What stays refused in a battle are objects that really jump (a skill effect's models appearing). The tolerances are tight on purpose:
with looser ones (0.15 degrees, 3e-4 of the distance) static things carry an error of up to a tenth of a unit and the steps between
presents get visibly less even.

Self-tests (`--selftest`, `test_camera`): a camera that dollies 14 units and turns 3.4 degrees in a scene of 14 pieces of scenery in a ring (25 to 65 units away), a
walking monster and a sky dome: the motion is found, nothing but the sky is refused by the estimate,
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
them by texture and order would put text glyphs and windows at risk of swapping. A possible next step: pair by texture, vertex format and
order, and interpolate vertex positions that moved by less than a limit.

## Hold-to-fast-forward

While the fast-forward key is held (`fast-forward.md`) this layer is bypassed: the silent ticks of a group are held back whatever the rate is and their commands are dropped (`port_framegen_tick_discard`), and the shown tick is a live tick, presented once and not interpolated (`port_framegen_set_ff`). After the release the first held-back tick has no previous tick to pair with, so it is shown as it is and interpolation resumes with the next one.

## Verification

What shows that the logic is untouched, and how to check it after a change (`--mute`, a scratch `--card-dir`):

* `--selftest` covers the walk, the pairing, the math, the copy references, the camera, identical models and shadows.
* Ticks per second stay 30.0 in paced runs, windowed and fullscreen, at every rate (`--log-every`).
* Game state: the battle demo (`PORT_SEED=1`, `PORT_TRACE_BATTLE=1`, paced) must give identical battle state lines (phase, order, hit
  points, energy) at 30 Hz and at 120 or 144 Hz.
* Audio: the WAV dump of a scripted, unpaced title run must have the same SHA-1 at 30 and 120 Hz.
* A replay at alpha 1 must be pixel-identical to the live frame (`PORT_FRAMEGEN_K`, `PORT_FRAMEGEN_SHOT_DIR`; `PORT_SHOT_DELAY_MS` in
  unpaced runs), and the 30 Hz path must be pixel-identical to a build without frame generation.
* `playability_flows.py win` and `saveload` pass at 120 or 144 Hz; a long random-input soak at 120 Hz has no walk failures.
* Live changes (`--settings-script`: aspect, window size, fullscreen, VSync, rate) and minimising and restoring must not crash or slow
  the ticks.

## Performance

In the heaviest scene seen (the battle demo: about 4,900 matrices, 1.0 to 1.3 MB of stream, about 500 draw calls), a windowed present
through the replay path costs about 2.5 ms of the game thread (most of it `aurora_end_frame`: Aurora's worker draining the FIFO and the
submit), independent of the resolution, and the game's own tick about 1 ms. So 120 Hz needs about 11 ms of each 33 ms tick and 240 Hz
about 21 ms. Preparing a tick (the stream walk and the pairing) takes about 1 ms on average and up to 4 ms in the heaviest battle ticks.
The GPU's own time is not measured separately (Aurora's profiler reports to Tracy only).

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
| `PORT_SHOT_DELAY_MS=<ms>` | wait before a screenshot is taken. **Needed in unpaced runs**: they present faster than the compositor shows, and a `PrintWindow` right after a present returns an older frame (such shots can look like a 35 percent difference). 100 ms makes `--shot` and the line above exact |
| `PORT_FRAMEGEN_STATS_FROM=<tick>` | the timing and present counts of the summary start at this tick |
| `PORT_FRAMEGEN_DROP=<tick>` | Aurora "refuses" the first present of that tick (tests the keep-the-stream path) |
| `PORT_FRAMEGEN_STALL=<tick>:<ms>` | the first present at or after that tick takes `ms` longer, once (a pipeline wait; `tools/checks/framegen_stall_test.py`) |
| `PORT_FLIGHT_SAVE_AT=<frame>` or `s<scene>+<ticks>` | the flight recorder (when on) saves its ring at the start of that game frame, or that many ticks after the first tick of that scene (`s3+150`: five seconds into the first battle); works on the live 30 Hz path too |
| `PORT_FRAMEGEN_DUMP_DIR=<dir>` with the shot list (`PORT_FRAMEGEN_SHOT_DIR` and `_SHOT_FRAMES` / `_FROM` / `_TO`) | the raw GX command stream of those ticks as `tNNNNN.bin` (game content: outside the repository). A parser of it (commands, matrix writes masked) shows exactly what Aurora received; two ticks with the same state differ only in matrices, lights and texture-matrix writes |
| `PORT_FRAMEGEN_KILL_VS=<n>` | turns every draw whose vertex is `n` bytes into NOPs (a bisect: it found the shape-animation draws of `model-archives.md`, 26 bytes per vertex) |
| `PORT_FRAMEGEN_JUMP_TRANS`, `_JUMP_ROT`, `_JUMP_SCALE` | the jump thresholds (0.35, 100 degrees, 4) |
| `PORT_FRAMEGEN_INST=0` | pairs identical models by draw order only (for comparing recordings) |
| `PORT_FRAMEGEN_SHADOW=0` | the shadow receivers' texture matrices keep the tick's value in every present (for comparing: shadows slide and change size between ticks). `PORT_FRAMEGEN_TRACE=1` also prints the shadow matrices of each tick |
| `PORT_FRAMEGEN_INST_AMB=<rel>[,<abs>]` | when another match counts as nearly as good: the relative margin (default 0.5) and the tolerance per sampled write (0.002) |
| `yugioh_fk.exe --framegen-offline <in pairs.bin> <out pairs.bin> [--no-inst] [--ticks]` | no window, no disc: re-pairs a flight recording's ticks with the code the game runs and writes the result as pairs.bin version 2 (put it next to the recording's presents.csv to look at it with `flight_view.py`); per-tick lines with `--ticks`, the time per tick at the end |
| `PORT_FRAMEGEN_CAM=0\|1`, `_CAM_ROT`, `_CAM_TRANS` | the camera's motion on and off (off: every matrix judged on its own), and the cut limits (30 degrees, 0.6 of the scene's distance) |
| `PORT_FRAMEGEN_TRACE=3` | also the clusters of `(R, c)` the camera estimate finds in the sample (what stands still, what moves with the camera, what is far) |
| the flight recorder (`flight-recorder.md`) | **a recorder for exactly what was presented**: the last N seconds of every presented frame (interpolated ones included) with the pairing of every tick (which write was paired with which, interpolated, stepped or refused, the draw order, the matrices of both ticks) and the timing of each present; F10 saves it, `tools/flight_view.py` measures flicker and reports pairing swaps of identical models. Developer tab, off by default |
| `PORT_DISPLAY_HZ=<hz>` | overrides the display's refresh for the cap and for `display` (tests: lifts the cap on a slower monitor) |
| `PORT_TRACE_DISPLAY=1` | prints the refresh of the display the window is on when it changes |
| `PORT_TRACE_GX3D=<first>-<last>`, `PORT_DL_RANGE=<first>-<last>` (with `PORT_DL_FRAME`) | the GX state trace of those game frames, with texture, array and display-list hashes; and a bisect that draws only those display lists of each frame (`lighting.md`, `model-archives.md`) |
| status line (`--log-every`) and the final summary | presents and ticks, the last tick's stream, matrices, pairs, moving, refused; totals, the timing of a present and its parts, Aurora's last frame (draw calls, uploads) |

## Files

`src/port_framegen.c/.h` (everything above), `port_framegen_inst.c/.h` (blocks, groups, the matching of identical models), `port_framegen_offline.c` (`--framegen-offline`), `port_fifo_tap.cpp` (the three Aurora functions), `port_shadow_gx.c` (marks the shadow texture matrices; `tobj.c` is compiled with `HSD_CObjGetInvViewingMtxPtrDirect=port_shadow_inv_view`), `port_selftest_framegen.c`,
`port_loop.c` (the tick calls, `port_loop_pump_events`, the summary), `sdk_vi.c` (the wait), `include/dolphin/gx.h` (`GXDrawDone` redirect),
`port_display.c` (the display's refresh, VSync for `display` and for fullscreen), `port_menu.cpp` (the Enhancements tab), `port_screenshot.c` (`PORT_SHOT_DELAY_MS`),
`gx3d_trace.c`, `compat.c`, `port_display_gx.c` and `port_gx3d.h` (trace additions), the flight recorder's hooks (`flight_publish_tick` and the call in `do_present`; `MatRec` gained `cand` and `why`, which only record what `pair_ticks` decided), `port_flight*.cpp`, `decomp/src/sysdolphin/baselib/pobj.c` (the shape-animation byte order, `#ifdef TARGET_PC`).

## Open points

1. **The display-clocked regime** (VSync with a rate at or above the refresh, fullscreen always) has only been measured on a loaded GPU,
   where it gave about 1.7 presents per tick at 60 Hz with uneven spacing (the logic stayed at 30.0). If an idle GPU gives the same, the
   next step is to predict the next vblank from the end of the last blocked wait and gate on that instead of on the average cost.
2. **Windowed VSync on a monitor whose refresh differs from the primary monitor's** is paced by the compositor: windowed `display` on a
   59.94 Hz monitor next to a 144 Hz primary presents about 2.9 frames per tick, unevenly. A per-tick cap with a time-based alpha makes it
   worse (two presents back to back: nearly equal pictures); a cap needs alpha by index (`j / n`) in that regime. The default (VSync off,
   windowed) is not affected.
3. **Identical models:** a group of more than 64 identical moving models whose draw order changes keeps the draw order's partner only
   where it is clearly the best of its window and is otherwise not interpolated (never re-paired). A flicker reported in the title menu
   shows no pairing problem in recordings of it; not explained.
4. **The 2D HUD is stepped at 30 Hz and markers can lead the interpolated 3D unit** (design decision above).
5. **Tick preparation** (stream walk and pairing, up to 4 ms in the heaviest battle ticks) is dead time at the start of every tick; at
   240 Hz it takes a fifth of the tick. Aurora evicts texture objects after 600 presented frames (5 seconds at 120 Hz): the re-uploads
   were not measured.
6. `SCENE.MRG` records 1, 11 and 14 carry shape sets (like the arena 8 forest) but the scenes that load them were not seen at a high rate.
7. `HSD_TExpSetReg` (`texp.c`) assembles TEV constants in an **uninitialised local array** (`GXColor reg[8]`), so some `GXSetTevColor` /
   `GXSetTevKColor` calls carry stack garbage in channels the TEV does not use (original code; harmless as far as seen; it makes two
   streams of the same state differ in those writes).
8. Not run: the `playability_flows.py lose` and `soak --paced` flows at a high rate; Linux and macOS; `graphics.resolution` above 1x with
   `--aspect stretch` at a high rate; a real Alt+Enter key press with frame generation on.
