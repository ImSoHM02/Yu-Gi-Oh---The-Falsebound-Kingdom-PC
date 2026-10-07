# Boot bring-up (x64): first run of `yugioh_fk.exe`

State (2026-10-07): the executable starts, opens the user's disc image, runs `game_init` to the end, enters the
frame loop at the game's own 30 Hz (two virtual retraces per frame) and keeps running with the title scene (scene 8)
active. Nothing is drawn: the next blockers are below. Build and link steps are in `link-bringup.md`.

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
| `--selftest` | after `game_init`, run 21 checks of the host DVD loader and the effect stub through the game's own entry points (`src/port_selftest.c`), then exit (status 0 = all pass; all 21 pass) |
| `--skip-prim-flush` | diagnostic: draw no prims (see blocker 1) |
| `--assume-sound-ready` | diagnostic: mark the sound interface ready (see blocker 4) |

`PORT_TRACE_DVD=1` prints every loader request and every path the disc does not have. `PORT_TRACE_FRAME=1` announces the
phases of the first frame (for failures that kill the process without a stack). A crash, an `abort()` (Aurora's fatal
log messages end there) or a CRT invalid-parameter error prints the reason and a symbolised stack (`crash_handler.c`,
uses the PDB next to the exe).

Without the two diagnostic options the run stops in the first frame, in the first prim flush (blocker 1; the visible
failure varies with the uninitialised memory it walks: a NULL texture dereference at `gxstate.c:958`, or Aurora's
GX FIFO processor aborting with "draw vertex data overrun" on a stream of empty point draws).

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
| `fn_80094EB4` shim: `sys_init.c` declares its `GXColor*` parameter as `s32`; one compile definition redirects that file's call to a shim with the old signature | `src/decomp_shims.c`, `CMakeLists.txt` | goes away with the rule-1 prototype task |
| `PADClamp` shim: `pad.c:fn_80092DC8` calls `PADClamp(&status)` on one `PADStatus` local; the SDK function (Aurora's too) clamps four channels, so it wrote 48 bytes past the local and the stack-cookie check killed the process intermittently (depends on the garbage behind the local). The shim clamps one entry through a four-entry scratch array. The same overrun existed on the console, unchecked. | `src/decomp_shims.c`, `CMakeLists.txt` | fixed; 5 of 5 runs clean afterwards |
| Crash reporter, PNG screenshot | `src/crash_handler.c`, `src/port_screenshot.c` | debug aids |

No decomp source was changed.

## Where it stops (in the order met)

1. **The prim buffer (`gxstate.c`) is not 64-bit clean. Needs a design decision.** The first 3D flush
   (`fn_800A1A44(1)` -> `fn_800A181C` -> `fn_800A0C3C`) fails (a NULL texture, blocker 2, or garbage prims walked out of
   the misaligned list). Reading the code, it is wrong on x64 independently of the missing textures: `GfxPrim` embeds `struct GfxPrim* next` (the type grows to 0x18, `vtx_prog` moves to +0x10, so
   `GFX_PRIM_DATA` and every hand-computed offset in the stream shift), the ordering table is built from 8-byte buckets
   addressed as `base + (n << 3)` (`fn_800A19A4`, `fn_800A0A5C`, `fn_800A1940`, 8-byte overlay of a 16-byte-on-x64
   `GfxBucket`), the list sentinel is `(GfxPrim*)-1` stored in a 4-byte slot, and texture pointers are written into the
   byte stream at fixed offsets (`*(GameTexBuf**)(q + 2) = tex`, `fn_8009F7DC`/`fn_8009F914`, read back at
   `gxstate.c:957` and `:992`; layer records `GfxRectLayer` assume 4-byte pointers). About ten sites in `gxstate.c`, no
   caller outside it touches the layout (148 references to the types elsewhere only pass `GfxPrim*` around).
   Options: (a) keep the stream byte-identical to the console and make the pointer slots 32-bit handles
   (`#ifdef TARGET_PC` in `gxstate.c`: `next` as an offset from `game_arena_base`, texture slots as an index into a small
   port table of `TplDescriptor*`); (b) widen the layout (8-byte `next`, 8-byte texture slots, new bucket stride and new
   `GfxRectLayer` size) and fix every offset constant. (a) keeps every constant of the matched code valid.
2. **Texture palettes (`Texture/*.MRG`) are not converted.** `fn_8008FDBC` relocates the TPL in place with 32-bit offsets
   and checks `TPL_MAGIC` on a big-endian file, so every `Texture/SYSTEM.MRG` load fails and the registry stays empty; the
   next draw that looks a texture up (`fn_800913E0`, the "now loading" fade text in `fn_8009D9A8`) dereferences NULL
   (`text.c:320`). `--skip-prim-flush` also skips that call. Needs the 3-type conversion of spike section 5.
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
   becomes 1.
5. **Movies (THP): skipped by the game, not working.** The title scene asks `fn_800CCD4C` for the movie player; it
   fails (`AIRegisterDMACallback` has no previous callback to return because the sound driver never registered one,
   and the player refuses mode 1/2 without it), the status line shows `movie player 0`, and the title carries on without
   a movie (its own fallback). No movie request appeared in 75 s of idling. A working player needs the thread story (its
   decode thread `fn_800CC614` would never run under the `OSCreateThread` bookkeeping stub) and audio DMA.
6. **Input.** Not looked at: with no pad the title idles. Aurora's PAD layer is untested with the game.

## Not verified

- Anything drawn: no prim is flushed in the working runs, so the window is a flat colour (black, or the
  `--debug-clear` blue). The window opens and Aurora presents a frame per game frame; `aurora_begin_frame` never returned
  false in these runs.
- The loader order and callbacks for anything beyond the boot requests (model drain with the loader paused, THP reads).
- The 24 MB MEM1 (`MEM1_DEFAULT_SIZE`) as the arena for 64-bit structures: the HSD heap is what is left after the game's
  0xD38000-byte reservation, XFBs and FIFO (about 8 MB). If it runs out, raise `config.mem1Size` in `pc_main.c`.
- Effect stubs under battle (no battle was reached).
- Soft reset (`OSResetSystem` exits the process).
