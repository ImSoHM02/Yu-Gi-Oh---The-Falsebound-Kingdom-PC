# Boot bring-up (x64): first run of `yugioh_fk.exe`

State (2026-10-08): the executable starts, opens the user's disc image, runs `game_init` to the end, enters the
frame loop at the game's own 30 Hz (two virtual retraces per frame) and keeps running with the title scene (scene 8)
active. The prim buffer works on 64-bit (`prim-handles.md`) and TPL textures and the font are converted at load
(`tpl-textures.md`): the fade's "Licensed by Nintendo" text draws, and with `--assume-sound-done` so does the title
scene's logo animation (two texture layers) and the copyright line. The three title models (HSD archives), the movie,
the sound and input are the next blockers (below). Build and link steps are in `link-bringup.md`.

## Run

```
python port/tools/pcbuild.py --build-dir <short dir> --aurora <aurora checkout> --dol <main.dol> configure
python port/tools/pcbuild.py --build-dir <short dir> build yugioh_fk
<short dir>/yugioh_fk.exe --disc <GYFEA4 image> [options]      (or set YUGIOH_DISC)
```

| Option | Meaning |
|---|---|
| `--frames N`, `--seconds S` | stop after N game frames / S seconds in the frame loop (exit code 0) |
| `--log-every N` | status line every N frames: scene, retrace count, ms per frame, fade, sound, DVD queue (default 60) |
| `--shot-dir D --shot f1,f2` | PNG screenshots of the window at those game frames (Windows; `PrintWindow` asks the compositor for the window's own content, so windows in front do not show; the window must not be minimised) |
| `--debug-clear` | diagnostic: set HSD's copy-clear colour to blue through the game's own setter (`fn_8008F74C`); shows that the game's GX state reaches Aurora while nothing is drawn |
| `--selftest` | after `game_init`, run 71 checks of the host DVD loader, the effect stub, the prim handles and the TPL conversion through the game's own entry points (`src/port_selftest.c`, `src/port_selftest_tpl.c`), then exit (status 0 = all pass; all 71 pass) |
| `--skip-prim-flush` | diagnostic: draw no prims at all (the pass is still reset) |
| `--skip-text` | diagnostic: skip the fade text (`fn_8009D9A8`); from the time before TPL files were converted, no longer needed |
| `--debug-prims` | diagnostic: four test rectangles through the game's own prim functions, direct and queued (`prim-handles.md`, last section) |
| `--assume-sound-ready` | diagnostic: mark the sound interface ready (see blocker 4) |
| `--assume-sound-done` | diagnostic: once the scene fade has finished, mark the sound interface inactive so that the game's own "no sound system" paths report every cue finished; the title waits for its jingle otherwise (`tpl-textures.md`, last section) |

`PORT_TRACE_DVD=1` prints every loader request and every path the disc does not have. `PORT_TRACE_FRAME=1` announces the
phases of the first frame (for failures that kill the process without a stack). A crash, an `abort()` (Aurora's fatal
log messages end there) or a CRT invalid-parameter error prints the reason and a symbolised stack (`crash_handler.c`,
uses the PDB next to the exe).

Typical runs (400 frames: the fade, then the title scene; screenshots are written to `--shot-dir`):

```
yugioh_fk.exe --disc <image> --assume-sound-ready --frames 150 --shot-dir <dir> --shot 20,100        the fade text
yugioh_fk.exe --disc <image> --assume-sound-ready --assume-sound-done --frames 400 --shot-dir <dir> --shot 170,250,350   the title logo
```

## What the port added

| Piece | File | Status |
|---|---|---|
| Main loop: `game_init`, then main.c's per-frame calls in the original order, `aurora_update` / `aurora_begin_frame` before and `aurora_end_frame` (present) right after the XFB copy | `src/port_loop.c` | real. A deliberate copy of `main()`'s body (the original has no hook points): follow `src/game/main.c` if it changes. Each game frame is presented once; interpolation and uncapped FPS are later work. |
| Entry: argument parsing, `aurora_dvd_open` on the user's disc, `OSInit()` (Aurora sets the arena up there; on the console the boot ROM has done it before `main`) | `src/pc_main.c` | real |
| Virtual retrace: `VIWaitForRetrace` sleeps to the next 1/60 s boundary of the host clock and delivers one retrace (callbacks run inside the wait); slow frames delay the clock, stalls over 4 periods are forgiven. Measured 33.3 ms per frame, 2.001 retraces per frame over 2240 frames. | `src/sdk_vi.c`, `src/port_time.c` | real |
| DVD loader: the decomp's `dvd_file.c` is compiled inside `dvd_host.c` (included, not copied) with `DVDReadAsyncPrio` redirected to a synchronous read that runs the callback in place. Requests are served by `port_dvd_pump()` once per frame (where the original resumed the loader thread) and by model.c's own `fn_80092264` drain. | `src/dvd_host.c` | real for the title boot; reads block the main thread |
| Effect loader: replaces `effect_module.c`. Same state machine and API; a module is a table of host function pointers, every module is a stub whose entry returns 5 at once. No `OSLink`, no read of `*_MODULE.MRG`. Decompiled modules plug into `port_effect_module_code()`. | `src/effect_module_host.c` | stub, as decided |
| Video / XFB: HSD's retrace-callback state machine runs unchanged on the virtual retrace (`VISetNextFrameBuffer` and `GXCopyDisp` do nothing, Aurora presents from `aurora_end_frame`). No override of `video.c` was needed. | (none) | works: no hang over 2240 frames |
| `port_GXSetArray`: always big-endian; unknown extent = 64 KiB cut at the end of the arena | `src/compat.c` | UNVERIFIED (nothing drew) |
| `PADClamp` shim: `pad.c:fn_80092DC8` calls `PADClamp(&status)` on one `PADStatus` local; the SDK function (Aurora's too) clamps four channels, so it wrote 48 bytes past the local and the stack-cookie check killed the process intermittently (depends on the garbage behind the local). The shim clamps one entry through a four-entry scratch array. The same overrun existed on the console, unchecked. | `src/decomp_shims.c`, `CMakeLists.txt` | fixed; 5 of 5 runs clean afterwards |
| Crash reporter, PNG screenshot | `src/crash_handler.c`, `src/port_screenshot.c` | debug aids |
| Prim buffer on 64-bit: 32-bit link and texture handles in `gxstate.c` / `gxstate.h` under `TARGET_PC` (the one user-approved decomp edit; the `#else` branches are the original code) | `prim-handles.md`; `src/port_layout_check.c` (compile-time record sizes), `src/port_selftest.c` (21 runtime checks) | works: untextured prims, queued and direct, on screen |
| `--debug-prims`, `--skip-text`, `--assume-sound-done` | `src/port_debug_prims.c`, `src/port_loop.c` | diagnostics |
| TPL textures and the font: `asset_path.c` is compiled inside `asset_host.c` (included, not copied) with two calls redirected; TPL files and the DOL's font table are rebuilt in host layout by `tpl_convert.c` over `dat_convert.c` | `tpl-textures.md`; `src/asset_host.c`, `src/tpl_convert.c`, `src/port_selftest_tpl.c` | works: SYSTEM.MRG members 0, 1, 2, 5 and the font load; the font and the title's textures draw |

Decomp source changed: `include/game/gxstate.h` and `src/game/gxstate.c`, guarded by `#ifdef TARGET_PC` only (user
decision 2026-10-07, see `prim-handles.md`); on 2026-10-08 the same guard went around the 28 `hdr.next = NULL` stores in
six other units and the one texture pointer store in `unit_800CCF1C.c`, and `-Wno-int-conversion` was dropped from the
build (`prim-handles.md`, "Int-conversion audit").

## Where it stops (in the order met)

1. **The prim buffer (`gxstate.c`): done** (`prim-handles.md`), including the one texture pointer stored straight into
   a layer slot (`unit_800CCF1C.c:1331`, fixed 2026-10-08).
2. **Texture palettes (`Texture/*.MRG`) and the font: done** (`tpl-textures.md`, 2026-10-08). `fn_8008FDBC` could not
   relocate a TPL on the host (32-bit slots, big-endian magic), so every `SYSTEM.MRG` load failed and the font lookup
   read garbage at `text.c:320`. The files and the DOL's font table are now rebuilt in host layout at load.
3. **HSD archives are not converted (`dat_convert` integration).** The three title models
   (`Model/MONSTER.MRG`, ids 0x11-0x13) fail in `HSD_ArchiveParse` ("byte-order mismatch"); the model slots stay empty.
   This is the planned integration task.
4. **The sound driver never becomes ready (needs an audio backend).** `fn_800CAC84` waits for group 0 (common bank 0xBC)
   to finish loading. The bank load is a state machine (`fn_800E1714`, `unit_800E16C0.cpp`) that the driver steps from
   its AX frame callback (`fn_800DC1E8`, registered with `AXRegisterCallback`, which `audio_stubs.c` drops), so it never
   runs. Driving that callback from the port would not be enough: the load reads with the driver's own
   `DVDReadAsyncPrio` calls (Aurora completes those on its DVD worker thread, so driver code would run off the main
   thread) and sends the data to ARAM with `ARQPostRequest` using `(u32)` pointers, which Aurora would dereference
   truncated (`link-bringup.md`, rule 2 call sites). The scene fade therefore stays in state 2 (`started` 0) and the title
   never starts. `--assume-sound-ready` sets the flag by hand: the fade then finishes after 60 frames and `started`
   becomes 1. The title then stays in `TITLE_WAIT_JINGLE` (`fn_800CA764(0x103D)` waits for a cue that never played) and
   draws nothing; `--assume-sound-done` skips that wait by marking the interface inactive after the fade.
5. **Movies (THP): skipped by the game, not working.** The title scene asks `fn_800CCD4C` for the movie player; it
   fails (`AIRegisterDMACallback` has no previous callback to return because the sound driver never registered one,
   and the player refuses mode 1/2 without it), the status line shows `movie player 0`, and the title carries on without
   a movie (its own fallback). No movie request appeared in 75 s of idling. A working player needs the thread story (its
   decode thread `fn_800CC614` would never run under the `OSCreateThread` bookkeeping stub) and audio DMA.
6. **Input.** Not looked at: with no pad the title idles. Aurora's PAD layer is untested with the game.

## Not verified

- Textures beyond the first ones: only SYSTEM.MRG members 0, 1, 2 and 5 and the font have been drawn (the fade text,
  the title logo with two layers, the copyright line). Colour-indexed images (the palette path), mipmapped images, EFB
  copy textures and every other archive are loaded and checked by the selftest where possible but not shown
  (`tpl-textures.md`, "Not verified"). Untextured prims are verified on screen (`--debug-prims`, screenshots
  of 2026-10-07: overlap order, alpha blend, fade overlay). `--debug-clear` shows nothing in the screenshots of this
  session (blue was not visible even with `--skip-prim-flush`); use `--debug-prims` to see that prims reach the window.
- Prim types other than the type 7 rectangle (lines, strips, points, per-vertex colours): the code paths are the
  console's, and nothing in the title draws them.
- The loader order and callbacks for anything beyond the boot requests (model drain with the loader paused, THP reads).
- The 24 MB MEM1 (`MEM1_DEFAULT_SIZE`) as the arena for 64-bit structures: the HSD heap is what is left after the game's
  0xD38000-byte reservation, XFBs and FIFO (about 8 MB). If it runs out, raise `config.mem1Size` in `pc_main.c`.
- Effect stubs under battle (no battle was reached).
- Soft reset (`OSResetSystem` exits the process).
