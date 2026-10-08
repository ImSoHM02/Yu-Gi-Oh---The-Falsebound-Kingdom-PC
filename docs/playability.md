# Playability: movies, mission 1 to its end (win and loss), saving and loading (2026-10-09)

This document is the task's log: what plays now, what was fixed on the way, the dev tools that were added, and what is not verified.
Test runs of the task all used `PORT_WINDOW_POS=2080,100` (the second monitor), `--mute` unless a test needed sound, and
`--card-dir <home>/AppData/Local/Temp/ps/fbko_card` (never the real memory card). Screenshots and WAV dumps are game content and
stay outside the repository (paths below). The scratch scripts are in `<home>/AppData/Local/Temp/ps/fbko_tools/` (not committed;
the THP checks are in `port/tools/thp_checks/`).

## Movies

The title scene's opening movie (`Movie/fka_opmv.thp`, 640 x 480, 1,024 frames at 29.97 fps, stereo ADPCM at 32 kHz, 34.2 s) plays on PC:
the picture, the sound, the START skip (from movie frame 240) and the hand-over to the title screen ("PUSH START") work, in a 4:3 window and
pillarboxed in 16:9. The picture and the sound are verified against independent decoders and Dolphin's audio dump (below).

### What was missing, and what was done

The player (`src/game/thp.c`) is a state machine on a game thread, woken by DVD callbacks, that reads a THP file in pieces through the
loader's stream category, decodes one frame per logic tick with Aurora's `THPVideoDecode`, decodes the audio into a ring of six buffers,
and mixes the ring into the AI's DMA buffers from the AI's interrupt callback. Five things stood between that code and a running movie;
none needed a change of the original code except one pointer line:

1. **The file's own words are big-endian** (header, component table, component infos, and the size words at the start of every frame):
   converted in place after each read by `thp_convert.c`, called from the loader hook in `dvd_host.c` (`file-conversion.md`, "THP movies").
2. **The player's thread never ran.** `sdk_os.c` now runs the thread whose entry was registered with `port_os_register_host_thread_entry`
   (`thp_host.c` registers `fn_800CC614`): resumed threads are run on the main thread, to their next `OSSuspendThread(self)`, which is a
   `longjmp` back to the scheduler. The thread is a loop that restarts at its top after every suspend, so running it from the top at each
   wake is exactly what the console does. Where the scheduler runs: `port_dvd_pump` (once per frame and after each loader request), so the
   whole opening of a movie (header, components, 20 frames prefetched) takes one pump; a callback never runs inside the call that queued
   its request, as on the console. The DVD loader's own thread stays inert (its work is `port_dvd_pump`). A thread entry that spins forever on
   an error state (`fn_800CC614` loops while `fn_800CC0B4()` returns 0, which it does on the player's error and shutdown states) would hang
   the port as it hangs the console; only a corrupt movie gets there.
3. **The audio interface.** The player chains its AI callback to AX's and mixes into the buffer AX programmed. `snd_ai.cpp` models the DMA
   (`AIInitDMA` / `AIStartDMA` / `AIRegisterDMACallback`, a tick per AX frame that plays the programmed buffer and then runs the callback),
   `AXInit` registers `port_ax_step` as the callback, and the output stage takes what the AI plays (`audio.md`, "THP"). The AI buffers are
   right sample first, then left: the movie's channels come out right (verified).
4. **`AIGetDMAStartAddr() + 0x80000000`** (a 32-bit physical address that cannot hold a host pointer): two lines of `thp.c` under
   `#ifdef TARGET_PC` call `port_AIGetDMAStartPtr()`, the register's host pointer. This is the task's only edit of a decomp source so far;
   the GameCube text is unchanged (`strip_check.py`: `src/game/thp.c OK`).
5. **The picture** needed nothing: Aurora's `THPVideoDecode` writes the planes in the GameCube's I8 tile order, `fn_800CB014` draws them with
   its own four-stage YUV to RGB TEV set-up through Aurora's GX, and the result matches ffmpeg's decode (below).

### Verification

* `--selftest`: 382 checks, 0 failures (29 new: `port_selftest_thp.c`): the conversion through the game's loader against the disc's bytes; the
  player run on the real opening movie through its thread, callbacks and the AI (288 game ticks, 1,900 AI ticks) with the decoded audio
  equal, sample for sample and channel for channel, to an independent C decoder's for frames 262 to 281; pause, stop and shutdown; AX frames
  once per AI tick while the player is chained to AX and after it is gone. (The test pumps the window while it runs: a window that is not pumped for
  a few seconds makes the keyboard test after it miss its first key; a plain four second sleep in the same place reproduced it.)
* **Sound against Dolphin and an independent decode**: `audio.md`, "THP: verification". Movie seconds 8 to 22 are the decode bit for bit
  (205 dB or more below the signal) and equal Dolphin's dump (correlation 1.00000, gain 1.0000, 74 to 95 dB below the signal); with the
  title jingle mixed in (seconds 24 to 30) the port's output minus the decode is the AX-only jingle to 1 LSB; the trial movie the same.
* **Picture against ffmpeg** (`port/tools/thp_checks/cmp_frames.py`, screenshots of a 1280x960 window brought to 640x480): movie frames 25
  and 285 (black) identical, 125 and 205 at 52 to 58 dB, 675 and 735 at 46 to 49 dB (luma 45 to 47 dB), 775 at 41 to 43 dB; the trial movie
  frames 75, 275, 675 at 42 to 50 dB. Frames 360 to 660 differ more (28 to 37 dB) because the title applies its own overlay there
  (`fn_8009E1C4`, drawn from the previous frame's snapshot, the pause screen's mechanism), which a plain decode does not show; not compared with
  Dolphin. A screenshot shows the frame before or the frame itself depending on when the window is captured (it matched n - 1 once and
  n elsewhere), which does not change these numbers outside the fades.
* Paced (30 Hz, real time) run of 1,000 frames: 33.3 ms per frame throughout; decoding a frame costs 3 to 9 ms. START at movie frame 285
  stops the movie and the title screen follows (`skip/frame_00800.png`).

Screens (outside the repository): `<home>/AppData/Local/Temp/ps/fbko_shots/m2/` (frames of the opening movie with ffmpeg's `ref_N.png`
beside them), `.../trial/` (the trial movie), `.../skip/` (START skip), `.../wide/` (16:9). WAV dumps in
`<home>/AppData/Local/Temp/ps/fbko_out/` (`idle2.wav`: the idle title with the movie, 120 s; `trial.wav`).

### Which movies the game plays, and the dev switch

The game plays exactly one: the title's opening movie (the debug movie viewer, scene 10, shows the same table of one entry). `Movie/fka_trial.thp`
(a 3,840-frame trial movie, 150 MB) is on the disc but named by nothing in the DOL, and **no event script starts a THP movie** (the
"movie" scripts of the event script player are dialogue, picture and model cut-scenes, `unit_800CFFBC.h`). The task's "any story movies the
event scripts start" is therefore empty.

Dev only: `--movie-file Movie/fka_trial.thp` (or `PORT_MOVIE_FILE`) makes the title open another disc file as its opening movie (`thp_host.c`:
it replaces the table entry; the path must be on the disc). The trial movie plays the same way: 3,840 frames, header and component layout as the
opening movie (max buffer 117,920 bytes), picture 42 to 50 dB against ffmpeg, sound bit for bit. The title stops any movie at frame 880 (its
own code), so only the first 880 frames of the trial movie were run.

Not run: scene 10 (the debug viewer, which loops a movie and draws it through `fn_800CAF74`'s EFB copy), a movie with mode 0 (no sound
driver) through a real run (only `--selftest` can start the player in mode 0, and it uses mode 1), a real sound device for the movie's sound
(SDL's disk driver only), a movie that fails to open (the thread would spin, above).
