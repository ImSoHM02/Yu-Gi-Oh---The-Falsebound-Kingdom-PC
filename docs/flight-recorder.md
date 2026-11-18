# Flight recorder: save exactly what was on the screen

A developer tool, **off by default**. It keeps the last few seconds of every frame the game presented, together with how frame
generation paired the matrices of each game tick, and writes them to a folder when you press a key. It exists for bugs that are gone
before a screenshot can be taken (a flicker with frame generation at 144 Hz): you see it, press **F10**, and get the frames you were
shown plus the data that explains them.

## How to use it, step by step

1. **Start the game as usual** (your own settings file, your own monitor).
2. **Switch the recorder on**: press **F1** (the menu), **Settings > Developer**, scroll to **Flight recorder** and tick the box. (Or put
   `dev.flight_enabled = true` in `yugioh_fk.ini`, or start with `--set dev.flight_enabled=true`.) Leave **Seconds to keep** at 3 and **Size of a
   recorded frame** at `half` unless you know you need more: the frames are kept in memory (about 215 MB per second of `half` frames at 144 fps; see "Cost").
   The Developer tab shows `State: recording` and how many frames it holds. Close the menu (F1) if it covers what you want to record; it keeps recording.
3. **Reproduce the problem** (for the flicker: frame rate 144 under Enhancements, Team Make Up in CHALLENGE with three Blue-Eyes White Dragons, or the title menu).
4. **As soon as you see it, press F10.** The recorder holds the *last* N seconds, so press it within a few seconds of seeing the problem. A message at the
   bottom of the screen says `Saving 432 frames to <folder> ...` and then `Saved 432 frames to <folder> in 2.3 s`. The game keeps running while the
   files are written (a second or two at 144 fps); no new frames are recorded until they are. (If the key does nothing, use the **Save now**
   button in the same Developer section, and tell us: see "Not verified".)
5. **Find the folder**: `flight/<date-time>/` next to `yugioh_fk.exe` (or below `dev.screenshot_dir` if you set one). The exact path is in the message, in the
   Developer tab (the line under the buttons) and in the log.
6. **Look at it** (needs Python with numpy and Pillow: `pip install numpy pillow`), from the repository folder:

   ```
   python tools/flight_view.py "flight/20261011_153012"
   ```

   This writes `view/` inside the recording folder and prints a report: how many presents there are and how even they came, the flicker measure, the worst frames
   with how their matrices were paired, and whether identical models were paired with the wrong partner. Open `view/preview.apng` in a browser (it plays the
   recording at half speed; `--speed 0.25` is slower), `view/contact_sheet.png` and `view/worst_frames.png`. To measure only the part of the picture you care about:
   `--roi 0.3,0.2,0.8,0.9` (fractions of the frame, or pixels). To see the pairing table of one tick: `--tick 4312` (add `--csv table.csv`).
7. **Send it**: zip the whole `flight/<date-time>` folder. The important files are `pairs.bin`, `presents.csv`, `ticks.csv` and `summary.txt` (small) and the frames. The frames
   are game content: do not publish them or put them in the repository.
8. **Switch the recorder off again** (same checkbox) to give the memory back.

## What you get

```
flight/<date-time>/
  summary.txt     what was recorded (frames, size, seconds, frames per second), the settings of the run, counters, the cost of the recorder
  presents.csv    one row per presented frame
  ticks.csv       one row per game tick
  pairs.bin       every matrix write of every tick with its pairing (binary, read by flight_view.py)
  frames/f00001.png ...   the frames, oldest first (RGB PNG), numbered like the n column of presents.csv
  view/           written by flight_view.py: report.txt, flicker.csv, contact_sheet.png, worst_frames.png, preview.apng, preview.mp4 (when ffmpeg is on PATH)
```

**The frames** are the game's picture as it is drawn, at the end of the frame, **before** Aurora scales and letterboxes it into the window and before the menu is
drawn on top (so no menu, toast or overlay is in them; the picture is the part of the window the game uses, without black bars). Their size is the size of
that picture in the window times the scale: `full` = as in the window, `half` = half on each side (960x540 for a 1080p window), `quarter`. Frame generation's
in-between frames are in them exactly as they were presented, at the real present rate (144 frames per second in 144 fps mode), one file each.

**presents.csv** columns: `n` (the number in the file name), `file`, `seq` (present number since the recorder was switched on; a gap means presents that were not
recorded), `tick` (the game frame), `index_in_tick` (0 for the first present of a tick, -1 on the live 30 Hz path), `path` (`framegen` or `live`), `alpha`
(0 = the previous tick's pose, 1 = this tick's), `interpolated` (the tick was paired, so its matrices were interpolated), `t_ms` (start of the present, from the
first frame), `begin_wait_ms` (how long `aurora_begin_frame` waited for a free frame), `total_ms` (the present on the game thread; on the live path it includes the
game's own tick), `gap_ms` (since the previous present), `done_ms` (when Aurora's render thread had submitted and presented the frame), `width`, `height`, `note`
(why a frame has no picture).

**ticks.csv** columns: `tick`, `scene`, `interp`, `cut`, `camera`, `walked` (flags of the pairing), `carried`, `stream_bytes`, `mats` (matrix writes), `pairs`
(paired with the previous tick), `moving`, `jumps` (refused as jumps), the camera's motion (`cam_rot_deg`, `cam_rel_trans`, `cam_inliers`, `cam_samples`), `t_ms`, `presents`
(recorded presents of the tick). The live 30 Hz path has no pairing, so no ticks.

**pairs.bin** (little endian): `FLTP`, `u32` version (2; version 1 had 124-byte matrix records and is still read by the viewer), `u32` tick record size (56), `u32` matrix record size (146), `u32` number of ticks; then per tick the 56-byte
tick record (`u32 tick, i32 scene, u32 nmats, u32 flags, u32 stream_bytes, i32 pairs, i32 moving, i32 jumps, f32 cam_rot_deg, f32 cam_rel_trans, i32 cam_inliers,
i32 cam_samples, u64 t_ns`) and `nmats` matrix records of 146 bytes (`u32 order, u32 ctx, u16 slot, u16 occ, u8 kind, u8 nwords, u8 status, u8 mode, i32 pair,
f32 motion, f32 turn, f32 v[12], f32 a[12]`, and from version 2 `u32 blk, u16 inst, u16 pinst, u16 ninst, u16 pninst, u8 how, u8 pad, f32 cost, f32 cost_alt`), in the order the game drew them. `order` is the draw order, `ctx` the **identity** frame generation gave the write (a hash of
the draw that follows it: models drawn from the same data have the same `ctx`), `occ` how many writes with the same (kind, slot, ctx) came before in the tick (the draw order alone no longer decides which of two identical models is which: see below), `pair` the index of the write of the previous tick it was paired with (its candidate;
-1 if none), `v` this tick's values and `a` the paired write's values one tick before, `kind` 0 position matrix (12 words: 3x4, translation in 3, 7 and 11), 1 normal
matrix (9), 2 projection (7). `status`: 0 unpaired (no write with that identity before), 1 still (paired, unchanged), 2 interpolated linearly (a projection), 3 interpolated
as rotation, scale and translation, 4 moves with the camera only, 5 **refused as a jump** (paired, but the motion looked like a teleport: it steps at the tick), 6 the tick
was a **scene cut**, 7 the tick was not interpolated at all (a scene change, the pause, the first tick after a setting changed),
8 **ambiguous** (models drawn from the same data that could not be told apart: not paired, drawn as the tick has them; `pair` holds the best candidate).

**Version 2 fields** (identical models, `frame-rate.md` "Identical models"): `blk` the draw (block of writes) the write belongs to (0xFFFFFFFF for a projection); `inst` the place of its block among the
blocks of the same draw and layout this tick (the draw order), `pinst` the place of the block it was matched with among those of the previous tick (0xFFFF none), `ninst` / `pninst` how many blocks there are
of this identity in this / the previous tick; `how` how the block was matched: 0 unique (the only block of its identity in both ticks: nothing to tell apart), 1 same (identical models, paired by draw order,
the matrices did not change at all), 2 draw order (paired by draw order, which is also the best by motion), 3 **motion** (paired by motion: the draw order of the identical models had changed), 4 **ambiguous**,
5 new (more blocks than before: no partner), 6 large group (the draw order's partner, checked against the blocks around it); `cost` the motion of the chosen match summed over all meshes of the same models and `cost_alt`
the cost of the best different match involving this block (-1 none), in view-space units.

## Reading the report

`flight_view.py` measures flicker as the flicker investigation did: for each distinct frame `e` = how far it is from the average of its two neighbours, `s` = how much the
picture moves; in smooth motion a frame lies between its neighbours (`e` small against `s`), a model that jumps and comes back, or is missing for a frame, makes `e` large.
It flags frames with `e` over 0.5 (of 255) and over four times the median, and `e/s` over 0.7, and lists the worst ones with:

* the timing (spacing before the present, how long `aurora_begin_frame` waited): an uneven spacing is a different problem from a wrong picture;
* the tick's pairing totals and the status of its matrices (how many were refused as jumps, whether it was a cut, whether the camera moved);
* **`PAIRING SWAP`**: models drawn from the same data (the same `ctx`) once were told apart only by their draw order; if the order changed from one tick to the next, the
  pairing joined one model's matrix to another's and the in-between frames blended the two (the kind of flicker `frame-rate.md` "Identical models" describes). The report judges the pairing that was **used**:
  for each group of identical draws it compares the total motion the recorded pairing implies with the best possible matching of the group to the previous tick's writes (all of them, found by trying every way
  or with scipy), and says so when the best one is much smaller. Writes that were not paired (ambiguous) are not judged. A recording made by this version shows "blocks of identical models matched with the previous tick: N draw order, M MOTION, K AMBIGUOUS" per tick
  and over the whole recording, so that "paired by motion" can be told from "paired by draw order";
* over the whole recording: the ticks with such swaps, the ticks whose draw order of the model blocks differs from the previous tick's, matrix writes refused as jumps and scene cuts.

Caution: the measure sees any motion that is not smooth, including the game's own 30 Hz animations. The title's logo shimmer is flagged on every tick (`e` about 7, nothing refused, no swap):
that is the game's animation, not frame generation. Use `--roi` on the part of the picture where you saw the problem, and read the pairing lines, not only the ranking.

## Settings

| Key | Meaning | Default |
|---|---|---|
| `dev.flight_enabled` | the recorder is on (Developer tab, "Flight recorder") | off |
| `dev.flight_seconds` | seconds of presented frames the ring keeps, 1 to 20 | 3 |
| `dev.flight_scale` | size of a recorded frame: `full`, `half`, `quarter` of the picture in the window | `half` |
| `dev.flight_key` | SDL key name that saves (F10; no other binding of the game or the port uses it: `input.md` has F1 for the menu, F11 and Alt+Enter for fullscreen) | `F10` |

They are ordinary settings (`settings-menu.md`): `--set dev.flight_enabled=true`, `PORT_DEV_FLIGHT_ENABLED=1`, the settings file. A value forced by a flag or variable is greyed out in the
menu. The memory cap is fixed at 2 GB (`kMaxRingBytes`); the Developer tab shows what the ring holds. The Help tab lists the key.

## Cost

Memory is the real cost: a `half` frame of a 1920x1080 picture is 1.5 MB (3 bytes per pixel, not compressed in memory), so 3 s at
144 fps hold about 640 MB, and `full` at 144 fps keeps only about 2.4 s inside the 2 GB cap; the summary says what was kept. The ring
keeps entries for the horizon (`dev.flight_seconds`) and recycles them, so the memory settles after the first seconds. Time is cheap:
the capture call moves work that `aurora_end_frame` did anyway (it drains the GX command stream into Aurora's recorder), so a present
costs a few hundredths of a millisecond more, and the compute pass that shrinks the picture takes well under 0.1 ms on the render thread.
The spacing of the presents and the frame generation statistics are the same with the recorder on and off. Saving runs on four to eight
threads and takes a second or two for 3 s of `half` frames at 144 fps.

## How it works

```
game thread, once per present            render thread (Aurora's worker)                     collector thread
-------------------------------          ---------------------------------------------        ----------------
... the game's stream is in the frame
port_flight_present_stream_end():
  claim a ring entry (or recycle the
  oldest), note tick / alpha / times
  aurora::gfx::push_encoder_task()  --->  [the EFB pass is sealed: a pass break, contents kept]
                                          task: compute pass reads the resolved EFB texture,
                                           area-averages it to the recorded size, packs R G B
                                           bytes into a storage buffer; CopyBufferToBuffer into one
                                           of 8 mappable "stage" buffers (none free: not captured)
menu is drawn, aurora_end_frame()
                                          ... Aurora submits and presents the frame
                                          after-submit callback: stage.MapAsync(), note the time
                                          (the map completes a frame or two later, from Aurora's
                                           ProcessEvents)  ---------------------------------->  memcpy into the entry, Unmap,
                                                                                                 the entry is READY
```

* **Capture.** Aurora has no frame readback API. The recorder uses Aurora's *encoder task* extension point (`include/aurora/gfx.hpp`, public: `register_encoder_task_type`, `push_encoder_task`), which runs a
  callback on the render thread with the frame's own command encoder between two render passes, and the texture the frame is resolved into. That texture is
  **`aurora::webgpu::present_source()` from Aurora's internal header `lib/webgpu/gpu.hpp`** (also `g_graphicsConfig` and `calculate_present_viewport()`, to know the size of the picture in the window). That is the one
  tie to this Aurora version: the library is built with `${PORT_AURORA_DIR}/lib` on its include path (`port_flight` in `CMakeLists.txt`); if Aurora moves those, the build fails (and
  a surface format other than 8-bit RGBA/BGRA makes the recorder report itself unavailable). No Aurora source is changed.
* **Nothing waits.** The game thread never waits for the GPU: a present whose capture finds no free stage buffer is skipped and counted (`dropped_no_buffer`). The pass break
  the task needs is a seal and a reload of the EFB (the same thing GXCopyTex does); the frame generation replay is unchanged.
* **The ring** (`port_flight.cpp`) is a deque of entries (metadata, an RGB buffer of the recorded size). A new present evicts entries older than `dev.flight_seconds` and recycles them, so the
  memory is stable. A change of the window or scale starts a new ring. Pairing data (`PortFlightTick` and its matrix records) is kept for the ticks the frames belong to, plus the tick before.
* **Metadata.** `port_framegen.c` publishes each tick's pairing after `pair_ticks` (`flight_publish_tick`; it only reads the results of the pairing, which gained two fields, `cand` and `why`, so that a refused
  jump or a cut keeps the candidate it had) and each present's description (`port_flight_present_stream_end`). The live 30 Hz path (`port_loop.c`) reports its presents the same way, without pairing.
  Cost when the recorder is off: one comparison per present.
* **Saving** (`port_flight_save.cpp`) runs on a background thread. The ring is frozen while it runs (no new frames are recorded; the game is not paused), PNGs are encoded on up to eight threads
  (zlib level 3 with the Sub filter, zlib from Aurora's own dependencies), and the ring starts again when the files are written.
* **Menu**: `port_menu_flight.cpp` (the section of the Developer tab); the key is handled in `port_loop_pump_events` (`port_flight_handle_event`), also between frame generation presents.

## Teardown

An entry whose capture was queued but whose render-thread task had not run yet must not look free to the ring: switching the recorder
off, a change of the frame size (window, scale) or the shutdown would then free memory that Aurora's render thread (`task_cb`,
`after_cb`), a map callback (`fail_entry`) or the collector thread (`memcpy`) still writes to, and the shutdown would destroy entries
before their pending `MapAsync` callbacks ran.

**The rule.** `Entry::inflight` (`port_flight_internal.hpp`) is set to 1 by the game thread, inside the lock that claims the entry, when it queues the capture, and
is cleared by **the last step that touches the entry**: Aurora's after-submit callback when no read-back was started, the map callback when the mapping failed, the
collector once the pixels are copied (after `state` is set and the buffer unmapped), or the game thread when `push_encoder_task` refused. An entry with
`inflight != 0` is never recycled (`claim_locked` skips it in the free list and stops evicting at it), never freed (`reset_ring_locked` moves it to `g_retired`; the
sweep, run at the next present, frees it once `inflight` is 0, also while the recorder is off), and a save that was running when the recorder was switched off releases the ring
itself when it ends. `g_last` (the entry of the present in progress) is cleared whenever the ring lets go of entries.

**Shutdown** (`port_flight_shutdown`): no new captures (`g_inited` off, state off), `aurora::gfx::synchronize()` (every queued task and after-submit callback has run), then
`drain_captures` (up to 3 s: drives `aurora::webgpu::g_instance.ProcessEvents()` until no entry has `inflight`, the collector still running), then the collector is
stopped and joined, and only then are the ring, the read-back buffers and the GPU objects released. If a capture never completes (a lost device) the entries and buffers are
leaked on purpose and a line says so: the process is exiting anyway. Shutdown also forgets the configuration, so `port_flight_init` after it starts recording again if the
setting is on (the self test does this 12 times).

**At process exit without a shutdown.** `port_flight_init` starts the collector thread whether or not the recorder is switched on, so
every exit path has to join it: a `std::thread` still joinable when its static destructor runs calls `std::terminate`. Every return of
`pc_main.c` runs the shutdown (`crash-reports.md`, "Exit paths"), and a static `ExitGuard` defined after the threads, the mutex and the condition variable (so destroyed before them) stops and joins the collector and the saver
(`stop_threads_at_exit`) for any exit that still skips it. It frees nothing else. Self test: `port_flight_test_exit_guard` runs the guard on the live
recorder, checks both threads joined, then shuts down and starts again.

## Tests

* `--selftest` (`port_selftest_flight.c`): the ring evicts by age and recycles, the tick data is trimmed with the frames, the writer's
  files (a PNG of the right size, `presents.csv` and `ticks.csv` rows, the `pairs.bin` header, a frame without pixels listed and not
  written); real frames through the GPU capture (the pixels are exactly the clear colour, which checks the channel order, the read-back
  and the sizes); a GPU part that cannot be created (`PORT_FLIGHT_TEST_FAIL`) makes the recorder report itself unavailable while the
  frames go on presenting, and it recovers when switched off and on; Save now through the real path; the teardown: 80 on/off toggles
  with read-backs in flight (and frame size changes), switching off while a save writes, 12 shutdowns with captures in flight each
  followed by a restart, and the exit guard (`port_flight_test_exit_guard`).
* `python tools/checks/test_flight_view.py`: a synthetic recording (a blob that moves smoothly and jumps back once, three identical models
  whose draw order swaps in one tick): the viewer must flag the pop, report the swap in the right tick, write its pictures and the
  animation, and honour `--roi` and `--tick`.
* By hand: `--menu-script "300:key=F10"` pushes a real SDL key event through Aurora's event queue; the saved folder must hold every
  present (no gap in `seq`). The same game frame screenshotted with the recorder off and on must be pixel-identical, on the live 30 Hz
  path and with frame generation.

## Not verified

* **A real F10 key press.** The key path was exercised with a synthesized SDL key event (nothing injects OS-level input). On Windows F10 is a "system key"; if the real key does not reach the game (or opens
  something), use the **Save now** button or put another key in `dev.flight_key` (`--set dev.flight_key=F9`) and tell us.
* High-DPI displays (the picture size follows the surface in pixels, which is what Aurora reports), GPU backends other than Direct3D 12,
  and a window resized while recording (a new ring starts).
* The newest frame of a save may have no picture yet (its read-back had not completed; the summary says how many).

## Files

`src/port_framegen_offline.c` (`yugioh_fk --framegen-offline`: re-pairs a recording with the production code and writes a version 2 pairs.bin), `src/port_flight.h/.cpp` (ring, GPU capture, hotkey, status), `port_flight_save.cpp` (writer), `port_flight_internal.hpp`, `port_menu_flight.cpp` (Developer tab section, `port_menu_toast`,
`port_menu_capturing`), `port_selftest_flight.c`, `tools/flight_view.py`, `tools/checks/test_flight_view.py`; small edits in `port_framegen.c` (publish, two fields of `MatRec`), `port_loop.c` (live path hook,
the key), `pc_main.c` (settings, init, shutdown), `port_menu.cpp/.h`, `port_menu_dev.cpp`, `port_menu_internal.hpp` (the section, two C entry points, the Help line), `CMakeLists.txt`.
