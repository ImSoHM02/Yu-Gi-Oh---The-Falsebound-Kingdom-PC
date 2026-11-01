# Boot bring-up (x64): first run of `yugioh_fk.exe`

State (2026-10-08): the executable starts, opens the user's disc image, runs `game_init` to the end, enters the
frame loop at the game's own 30 Hz (two virtual retraces per frame) and plays through the boot fade into the title
scene (scene 8) **without any diagnostic flag**: the prim buffer works on 64-bit (`prim-handles.md`), TPL textures and
the font are converted at load (`tpl-textures.md`), the sound driver runs silently on the main thread (`sound-host.md`:
its common bank loads, the title's jingle wait ends by itself) and the keyboard (or a scripted input) reaches the pad
(`input.md`): the title logo animates to "PUSH START" and START opens the NEW GAME / LOAD GAME menu. HSD model archives
are converted at load (`model-archives.md`, 2026-10-08): the three god-monster models render behind the title, the
menus lead on to the hero select, the challenge path to the team editor (3D monster previews) and, after 45 s of idling,
the title starts a battle demo with an arena and six monsters. The story path plays the first mission's story scene
and reaches the map scene (mission scripts, terrain and world map files are converted at load: `file-conversion.md`, 2026-10-08); the
movie player is the other open item (below). Build and link steps are in `link-bringup.md`.

## Run

```
python tools/pcbuild.py --build-dir <short dir> configure      (Aurora at the pinned commit: link-bringup.md "Aurora pin")
python tools/pcbuild.py --build-dir <short dir> build yugioh_fk
<short dir>/yugioh_fk.exe --disc <GYFEA4 image> [options]      (or set YUGIOH_DISC)
```

| Option | Meaning |
|---|---|
| `--frames N`, `--seconds S` | stop after N game frames / S seconds in the frame loop (exit code 0) |
| `--log-every N` | status line every N frames: scene, retrace count, ms per frame, fade, sound, DVD queue (default 60) |
| `--shot-dir D --shot f1,f2` | PNG screenshots of the window at those game frames (Windows; `PrintWindow` asks the compositor for the window's own content, so windows in front do not show; the window must not be minimised) |
| `--window-pos X,Y` or `PORT_WINDOW_POS=X,Y` | place the window at desktop coordinates X,Y (the flag wins over the variable; without either the system places it). On the development machine the second monitor starts at X = 1920, so automated runs use `PORT_WINDOW_POS=2080,100` to keep the window off the main monitor |
| `--window WxH`, `--fullscreen`, `--windowed`, `--aspect 4:3\|wide\|stretch`, `--hud-anchor edges\|center`, `--set key=value`, `--settings <file>`, `--settings-script "FRAME:key=value,..."` | display and window settings, any key of the settings store, and a test hook that changes settings at game frames; the settings file `yugioh_fk.ini` next to the executable, `PORT_*` variables and these flags (`display.md`). Alt+Enter and F11 toggle borderless fullscreen |
| `--card-dir D` or `PORT_CARD_DIR=D` | the memory card (and Aurora's other per-user files) live in folder D instead of the default under `%APPDATA%`; created if missing. Every test run uses a scratch folder so that it never touches a real save (`settings-menu.md`, "Memory card isolation") |
| `--menu-script "FRAME:op,..."` | test hook for the settings menu: open it, pick a tab, press keys, start a rebind, take its screenshot at game frames (`settings-menu.md`). F1 shows and hides the menu in a normal run |
| `--debug-clear` | diagnostic: set HSD's copy-clear colour to blue through the game's own setter (`game_set_clear_color`); shows that the game's GX state reaches Aurora while nothing is drawn |
| `--selftest` | after `game_init`, run the checks (281 before the settings menu, 353 with it) of the host DVD loader, the effect stub, the prim handles, the TPL conversion, the model archives, the raw game file conversion (`file-conversion.md`), the input layer, the display layer (settings store, HUD anchoring rule: `display.md`) and the host audio (voices, mixer, driver shutdown and restart, battle banks: `audio.md`) through the game's own entry points (`src/port_selftest*.c`), then exit (status 0 = all pass; all 281 pass) |
| `--skip-prim-flush` | diagnostic: draw no prims at all (the pass is still reset) |
| `--skip-text` | diagnostic: skip the fade text (`fade_screen_text`); from the time before TPL files were converted, no longer needed |
| `--debug-prims` | diagnostic: four test rectangles through the game's own prim functions, direct and queued (`prim-handles.md`, last section) |
| `--debug-models` | diagnostic: loads every model of `MONSTER.MRG` in turn into slot 0x10 (one per `PORT_DEBUG_MODELS_PERIOD` frames, default 20) and submits its draw in the 3D pass (`port_debug_models.c`) |
| `--set graphics.fps=<30\|60\|90\|120\|144\|165\|240\|display\|unlimited>`, `--set graphics.interpolation=<on\|off>` | frame rate above the game's 30 Hz ticks, interpolated frames on or off (`frame-rate.md`); also `PORT_GRAPHICS_FPS` and the Enhancements tab |
| `--mute`, `--audio-wav <path>` | no audio device (`PORT_AUDIO=0`); write the mixed sound of the driver to a WAV file (`PORT_AUDIO_WAV=<path>`); both in `audio.md` |
| `--effects c\|stub`, `PORT_EFFECTS`, `PORT_EFFECT_STUB=b032,z061`, `PORT_TRACE_EFFECTS=1\|2`, `PORT_FX_GALLERY=<dir>` | the decompiled effect modules or the stub, single modules back to the stub, a trace of every module load and effect start, and the gallery tool that runs every module in a battle and takes shots (`effects.md`) |
| `--input-script S` | scripted pad input injected below `PADRead`, for example `"400:START,470:DOWN/3"` (`input.md`) |

`yugioh_fk.exe` is a windowed program (GUI subsystem, `src/win_console.c`): starting it opens no console window. Log output goes to the pipe or file the parent passes (scripts and workers capture it as before, exit codes unchanged), or to the terminal it was started from; started from Explorer it has none.

The `PORT_TRACE_*` switches can be flipped while the game runs from the menu's Developer tab (`settings-menu.md`, "Developer").
`PORT_TRACE_DVD=1` prints every loader request and every path the disc does not have. `PORT_TRACE_FRAME=1` announces the
phases of the first frame (for failures that kill the process without a stack). A crash, an `abort()` (Aurora's fatal
log messages end there) or a CRT invalid-parameter error prints the reason and a symbolised stack (`crash_handler.c`,
uses the PDB next to the exe).

`PORT_TRACE_SND=1` (or `2`) prints the sound driver's reads, ARAM transfers and voice events (`sound-host.md`; every voice start with its addresses, ratio and volumes: `audio.md`).

`PORT_TRACE_EVT=1` (`port_loop.c`) traces the event script player (script id, position, window texts) and, in the story hub and the
map scene, the mission script interpreters: one `[script]` line whenever the command the context points at, the context's mode or the
map scene's mode or phase changes (command index, kind, opcode, first three argument words in host order, map mode and phase).
`PORT_TRACE_MAP=<n>` prints, every n game frames in the map scene, the flags, base, position, target and velocity of every unit that
exists (`file-conversion.md` used it to follow a scripted order of the team).

`PORT_TURBO=1` (diagnostic, `sdk_vi.c`) turns the 30 Hz pacing off: `VIWaitForRetrace` delivers its retrace at once instead of
sleeping to the virtual clock. The game and the audio count retraces, not host time, so an unpaced run is the same run frame for
frame (same scene changes, same draw call counts) at 500 to 1000 game frames per second instead of 30; it is what makes scripted
runs of tens of thousands of frames practical (`file-conversion.md`). Not for playing: nothing limits the speed to the display.

Model and graphics diagnostics (`model-archives.md`): `PORT_TRACE_MODEL=1` prints every archive conversion;
`PORT_TRACE_EVT=1` traces the event script player; `PORT_TRACE_PRIM=1` describes every prim, drains Aurora's command
stream after it and prints the call stack of non-rectangle prims; `PORT_GX_SYNC=1` drains the stream after each phase of
the frame and names the phase. The last two find the writer of a stream that Aurora's worker thread aborts on. The final
summary line of every run prints the model, `GXSetArray`, display list and prim counters. A stack-cookie failure
(`/GS`, a function wrote past a local) is named by `crash_handler.c` like an exception.

Typical runs (screenshots are written to `--shot-dir`):

```
yugioh_fk.exe --disc <image> --frames 150 --shot-dir <dir> --shot 20,100                              the fade text
yugioh_fk.exe --disc <image> --frames 420 --shot-dir <dir> --shot 220,400                             the title logo, PUSH START
yugioh_fk.exe --disc <image> --frames 560 --input-script "400:START" --shot-dir <dir> --shot 500      the NEW GAME / LOAD GAME menu
```

## What the port added

| Piece | File | Status |
|---|---|---|
| Main loop: `game_init`, then main.c's per-frame calls in the original order, `aurora_update` / `aurora_begin_frame` before and `aurora_end_frame` (present) right after the XFB copy | `src/port_loop.c` | real. A deliberate copy of `main()`'s body (the original has no hook points): follow `decomp/src/game/main.c` if it changes. At 30 Hz each game frame is presented once, live. With a frame rate above 30 (2026-10-09, `frame-rate.md`) the tick's GX commands are held back and presented several times with interpolated matrices inside the retrace waits (`port_framegen.c`); the game's own code and the retrace clock are unchanged. |
| Entry: argument parsing, `aurora_dvd_open` on the user's disc, `OSInit()` (Aurora sets the arena up there; on the console the boot ROM has done it before `main`) | `src/pc_main.c` | real |
| Virtual retrace: `VIWaitForRetrace` sleeps to the next 1/60 s boundary of the host clock and delivers one retrace (callbacks run inside the wait); slow frames delay the clock, stalls over 4 periods are forgiven. Measured 33.3 ms per frame, 2.001 retraces per frame over 2240 frames. | `src/sdk_vi.c`, `src/port_time.c` | real |
| DVD loader: the decomp's `dvd_file.c` is compiled inside `dvd_host.c` (included, not copied) with `DVDReadAsyncPrio` redirected to a synchronous read that runs the callback in place. Requests are served by `port_dvd_pump()` once per frame (where the original resumed the loader thread) and by model.c's own `dvd_loader_step` drain. | `src/dvd_host.c` | real for the title boot; reads block the main thread |
| Effect loader: replaces `effect_module.c`. Same state machine and API; a module is a table of host function pointers: the decompiled code of every module whose C is complete (104 of 233 on 2026-10-10, built by `gen_effect_modules.py`), the stub (entry returns 5 at once) for the others. No `OSLink`, no read of `*_MODULE.MRG`. `docs/effects.md` | `src/effect_module_host.c`, `src/effect_host.c`, `src/port_fx_gallery.c` | real for the complete modules (gallery, battle demo, mission 1 flow); stub for the rest |
| Video / XFB: HSD's retrace-callback state machine runs unchanged on the virtual retrace (`VISetNextFrameBuffer` and `GXCopyDisp` do nothing, Aurora presents from `aurora_end_frame`). No override of `video.c` was needed. | (none) | works: no hang over 2240 frames |
| `port_GXSetArray`: always big-endian, size = the archive loader's recorded extent of the array (fallback 64 KiB cut at the end of the arena, never used); `port_GXCallDisplayList` counts lists outside loaded archives | `src/compat.c` | works: 0 of 178,239 `GXSetArray` calls without an extent, 0 of 414,090 display lists stale (`model-archives.md`) |
| HSD model archives: `model.c` is compiled inside `model_host.c` with the archive parse, `game_free` and the two custom MObj class sizes redirected; `scene_data` is converted through the generated descriptors | `model-archives.md`; `src/model_host.c`, `src/port_selftest_model.c` | works: 186 of 186 MONSTER.MRG models and two scenery archives load and build joint trees (selftest); three title models, team editor previews and battle demo draw |
| `gxstate.c` is compiled inside `gxstate_host.c`: a counter and a log for prims whose vertex program does not emit their vertices (they used to be skipped, and `gfx_draw_main_tex_fullscreen`'s record was padded here; both are fixed on the decomp side now) | `model-archives.md`; `src/gxstate_host.c` | works |
| `PADClamp` shim: `pad.c:game_pad_adjust_sticks` calls `PADClamp(&status)` on one `PADStatus` local; the SDK function (Aurora's too) clamps four channels, so it wrote 48 bytes past the local and the stack-cookie check killed the process intermittently (depends on the garbage behind the local). The shim clamps one entry through a four-entry scratch array. The same overrun existed on the console, unchecked. | `src/decomp_shims.c`, `CMakeLists.txt` | fixed; 5 of 5 runs clean afterwards |
| Crash reporter, PNG screenshot | `src/crash_handler.c`, `src/port_screenshot.c` | debug aids |
| Prim buffer on 64-bit: 32-bit link and texture handles in `gxstate.c` / `gxstate.h` under `TARGET_PC` (the one user-approved decomp edit; the `#else` branches are the original code) | `prim-handles.md`; `src/port_layout_check.c` (compile-time record sizes), `src/port_selftest.c` (21 runtime checks) | works: untextured prims, queued and direct, on screen |
| `--debug-prims`, `--skip-text` | `src/port_debug_prims.c`, `src/port_loop.c` | diagnostics |
| Host audio: AX voice emulation driven by the virtual retrace, the sound driver's DVD reads and ARAM transfers served on the main thread with completions at the next AX frame, byte-order conversion of its pack, bank and stream headers, a host-layout copy of its state header, a 32-bit voice handle; behind the voices a mixer (ADPCM decode, converter, envelope and mixer volumes) and an SDL3 output with a WAV dump; the driver's shutdown wait served with AX frames | `sound-host.md`, `audio.md`; `src/snd_ax.cpp`, `src/snd_mix.cpp`, `src/audio_out.cpp`, `src/snd_host.cpp`, `src/audio_stubs.c`, `decomp/include/dolphin/ar.h`, `tools/gen_pc_sources.py` | works: the title jingle, the menu sounds, the story and battle music and the battle banks play; matches an independent decoder and Dolphin's AX dump of the jingle (correlation 0.999 to 1.000) |
| Input: default keyboard layout on port 0, `--input-script` through `PADSetVirtualStatus` | `input.md`; `src/port_input.c` | works (key path verified with synthesised SDL events, no human at a keyboard yet) |
| Sound cue tables (`SECTL.MRG`, bit-field words) rebuilt after the read | `src/dvd_host.c` | selftest only (no battle or map scene runs yet) |
| TPL textures and the font: `asset_path.c` is compiled inside `asset_host.c` (included, not copied) with two calls redirected; TPL files and the DOL's font table are rebuilt in host layout by `tpl_convert.c` over `dat_convert.c` | `tpl-textures.md`; `src/asset_host.c`, `src/tpl_convert.c`, `src/port_selftest_tpl.c` | works: SYSTEM.MRG members 0, 1, 2, 5 and the font load; the font and the title's textures draw |

Decomp source changed on 2026-10-08 for the model archives: `decomp/include/game/model.h` only, `SceneData` gained its two
unread members `lights` and `fog` and the two small structs behind them (annotations and members, no code; `model-archives.md`).
Earlier: `decomp/include/game/gxstate.h` and `decomp/src/game/gxstate.c`, guarded by `#ifdef TARGET_PC` only (user
decision 2026-10-07, see `prim-handles.md`); on 2026-10-08 the same guard went around the 28 `hdr.next = NULL` stores in
six other units and the one texture pointer store in `title.c`, and `-Wno-int-conversion` was dropped from the
build (`prim-handles.md`, "Int-conversion audit").

## Where it stops (in the order met)

1. **The prim buffer (`gxstate.c`): done** (`prim-handles.md`), including the one texture pointer stored straight into
   a layer slot (`title.c:1331`, fixed 2026-10-08).
2. **Texture palettes (`Texture/*.MRG`) and the font: done** (`tpl-textures.md`, 2026-10-08). `tpl_unpack` could not
   relocate a TPL on the host (32-bit slots, big-endian magic), so every `SYSTEM.MRG` load failed and the font lookup
   read garbage at `text.c:320`. The files and the DOL's font table are now rebuilt in host layout at load.
3. **HSD archives: done** (`model-archives.md`, 2026-10-08). `HSD_ArchiveParse` is redirected to the descriptor
   converter; the three title models, the scenery archives and every MONSTER.MRG member load and draw. The next blocker
   on the story path was the mission script format (big-endian `.lsc` and map files read raw, `text.c:149` crash; solved
   in `file-conversion.md`), and the draws showed tinted or dark 3D models and no arena or map ground (solved
   2026-10-08: three causes, `lighting.md`).
4. **The sound driver: done as far as logic goes** (`sound-host.md`, 2026-10-08). It was never ready because its bank
   load is a state machine stepped from the AX frame callback, which the port did not run, and whose DVD reads and ARQ
   transfers Aurora completes on the wrong thread or too early. The port now emulates AX voices, steps the frame callback
   200 times per virtual second on the main thread and serves the reads and ARAM copies itself: the interface is `ready`
   about 0.2 s of virtual time after start-up, the fade finishes (`started` 1) and the title's jingle wait ends by itself.
5. **Movies (THP): done (2026-10-09)**, see `playability.md`, "Movies". The title's opening movie plays (picture and sound checked), START
   skips it; the player's thread runs on the main thread (`sdk_os.c`), the file's header words are converted at load (`thp_convert.c`) and the
   AI is modelled (`snd_ai.cpp`, `audio.md`, "THP"). (Before: `AIRegisterDMACallback` returned no previous callback, so the player refused
   mode 1, and its decode thread never ran.)
6. **Input: done** (`input.md`, 2026-10-08). Aurora's PAD layer gets a default keyboard layout for port 0 and a scripted
   source; the title reacts to START.

## Not verified

- Textures beyond the first ones: only SYSTEM.MRG members 0, 1, 2 and 5 and the font have been drawn (the fade text,
  the title logo with two layers, the copyright line). Colour-indexed images (the palette path), mipmapped images, EFB
  copy textures and every other archive are loaded and checked by the selftest where possible but not shown
  (`tpl-textures.md`, "Not verified"). Untextured prims are verified on screen (`--debug-prims`, screenshots
  of 2026-10-07: overlap order, alpha blend, fade overlay). `--debug-clear` shows nothing in the screenshots of this
  session (blue was not visible even with `--skip-prim-flush`); use `--debug-prims` to see that prims reach the window.
- Prim types other than the type 7 rectangle (lines, strips, points, per-vertex colours): the first non-rectangle prim
  (a trail, a line strip) showed that the vertex program is wrong on the host for the overlay structs of several units;
  those prims are skipped (`model-archives.md`, decomp-side finding 3), so no non-rectangle prim has been seen on screen.
- The loader order and callbacks for anything beyond the boot requests and the model, scenery and picture loads
  (THP reads).
- The 24 MB MEM1 (`MEM1_DEFAULT_SIZE`) as the arena for 64-bit structures: converted model structs live in host memory
  (`model-archives.md`), so the HSD heap is what is left after the game's 0xD38000-byte reservation, XFBs and FIFO
  (about 8 MB); no run, including 4000 frames of menus with models and the battle demo, ran out. Props made it run out (a base building
  costs about 14 KB of heap per copy), so since 2026-11-01 `config.mem1Size` in `pc_main.c` is 64 MB (about 48 MB of heap; `props.md`).
- Effects: the modules that are not complete in C are still stubs in a battle (no picture and no hit sound for those attacks); the complete ones run (`effects.md`).
- Soft reset (`OSResetSystem` exits the process).
