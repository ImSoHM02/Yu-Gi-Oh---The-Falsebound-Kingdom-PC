# Crash reports (2026-10-11)

When the game dies (an access violation, `abort()`, an Aurora `FATAL` line, a stack overflow, a stack-cookie failure, a CRT call with a bad
argument), the PC build writes a report. `yugioh_fk.exe` is a GUI-subsystem program, so a crash from Explorer or a shortcut used to leave
nothing: stderr went nowhere. Now the report goes to **a file** and to stderr.

## Where the file is

| Case | Folder |
|---|---|
| normal | `crash/` next to `yugioh_fk.exe` (made when the report is written); file name `crash-<yyyymmdd>-<hhmmss>.txt` |
| `--data-dir <dir>` / `PORT_DATA_DIR` | `crash/` in that folder |
| the exe's folder cannot be written (a read-only install) | `crash\` in the per-user folder, `%APPDATA%\Yu-Gi-Oh! The Falsebound Kingdom\crash\` (since 2026-10-29: the folder of the memory card and, in that case, of the settings and mods, `disc.md` "Where the port's own files go"; before, `%LOCALAPPDATA%\yugioh_fk\crash\`) |
| `PORT_CRASH_DIR=<folder>` | exactly that folder, nothing else tried (developer and test use) |

The choice is made at start-up (`port_paths.c`: a probe file that deletes itself in the exe's folder). Since 2026-11-18 there is one folder
(before, the per-user folder's `crash\` was a second choice in portable mode too; the portable mode no longer touches the per-user folder). A second report in the same second gets `-2`, `-3`, ... The settings menu's Help tab shows the folder in a line of text
("If the game crashes, a report is written to: ..."); it has no button (nothing launches Explorer).

## What is in a report

`Version` (git describe of the build; set at start since 2026-10-21, before only by the settings menu, so a report from Aurora's own
start-up said "unknown"), time, what happened, the exception code with its meaning, the faulting address with
`module+offset`, the address an access violation touched, the thread (and whether it is the main thread), the **game frame and scene**
the loop was in, the **phase** (2026-10-21: what `pc_main.c` was doing: reading the settings, starting Aurora (window, graphics device,
swapchain: Aurora, Dawn and the driver), starting the port's layers, opening the disc, running the game, shutting down), the executable's path, the **command line**, a snapshot of the settings that matter (aspect, HUD anchor, fullscreen,
internal resolution, MSAA, frame rate, interpolation, VSync, effects, mods, mouse, mute: refreshed whenever a setting changes), the main
registers, the stack as `module+offset` (for use with the PDB of that build), **the last 256 lines of Aurora's log and the port's own
notes** (one line each, with the time since start: an Aurora `FATAL` line that led to an `abort()` is the most useful line of the file),
then the same stack with symbols and source lines from the PDB next to the executable, and for an access violation the data symbol the
address falls in (`text_bank+0x5a1e0` says which table an index ran off).

Not in the report: ordinary console output (`printf` of the port and the game is not kept; a ring for it would need `stdout` redirected through
a pipe, which every scripted run's log reading depends on, so it was left out). The command line contains the path of the disc image; it is
the user's own path, but look at it before posting a report.

## How it is written (`src/crash_handler.c`)

The writer runs inside an exception filter, possibly with the heap or the CRT locked by the thread that crashed. It therefore formats into a
static buffer and writes with `WriteFile` (no allocation, no CRT stdio). The order is: everything that needs no heap (header, registers, the
stack unwound with `RtlVirtualUnwind`, the log ring) is written and flushed first; the symbol lookup (DbgHelp allocates) comes last, inside a
`__try`, so a crash in it keeps what is on disk. A **watchdog thread** (created at start-up, idle until a crash) ends the process 20 s after a
crash if the reporter hangs. A stack overflow is reported from a helper thread with its own stack. A second thread crashing at the same time waits
for the exit; a crash inside the reporter ends the process at once. The process exits with status 3.

**A call through a null (or stray) function pointer** leaves RIP = 0 (or an address in no module), which has no unwind data; the walker
then takes the caller's return address from the top of the stack, as for a leaf function, so the report lists `#00 0x0` and then the
caller (before 2026-10-21 the stack of such a crash was empty).

The same writer serves `abort()` (SIGABRT handler: Aurora's assertions, `std::terminate`, the log callback on a fatal message), the CRT's invalid
parameter handler, and the `/GS` failure hook.

**No Windows Error Reporting dialog.** The process error mode is set to `SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX` at start
and **put back every game tick**: the self test found `SEM_NOGPFAULTERRORBOX` gone (mode `0x8001`) once the flight recorder had created its first GPU
pipeline, so something in the process (code that loads a GPU driver module sets and restores the mode from several threads; not pinned down) clears it.
A crash that bypasses the filter (a fail-fast from a library) then ends the process without a dialog.

## Developer switches

* `PORT_CRASH_TEST=<kind>[@<game frame>]`: crash on purpose (default frame 120). Kinds: `av` (null write), `thread` (null write on another thread),
  `abort`, `stack` (runaway recursion), `crt` (`printf(NULL)`), `div` (integer divide by zero), `null` (a call through a null function
  pointer). Developer-only; combine with `PORT_CRASH_DIR`.
* `--gpu-backend auto|d3d12|vulkan|d3d11` (`graphics.backend`, `PORT_GRAPHICS_BACKEND`): the graphics API to try first (`display.md`,
  "Graphics API"); `PORT_GPU_BACKEND_RAW=6` makes Aurora fail its first try and fall back.

## Exit paths (2026-10-21)

Every way out of `main` shuts down what it started: the normal end, and since 2026-10-21 the "cannot open the disc image" return too
(no `--disc`, no `YUGIOH_DISC`, or a path that does not open). As a last line of defence the flight recorder has a static guard object,
destroyed before its threads, that stops and joins the collector and the saver thread when the process exits without
`port_flight_shutdown` (`flight-recorder.md`, "Teardown"); a still-joinable `std::thread` would otherwise call `std::terminate` from
its static destructor.

The bug it fixes: started with no arguments at all (the owner's run of 2026-10-21 21:44), the port printed "Cannot open the game disc
image ..." and returned from `main` without `port_flight_shutdown`, so the collector thread was still joinable when the CRT ran the
static destructors: `std::terminate`, `abort()`, a crash report (`dynamic atexit destructor for 'g_collector'`, `port_flight.cpp:226`)
and exit status 3. Now: exit status 1 and no report. The message goes to stderr as before; when stderr goes nowhere (started from
Explorer or a shortcut, `port_console_present()` in `win_console.c`), it is also shown in a message box, which is the only thing a
person who double-clicked the exe sees. A scripted run always has stderr, so it never waits on the box.

Since 2026-10-29 a second return of the same kind follows right after the disc opens: the game data check (`port_doldata_start_check`,
`dol-data.md`). When a table of the disc's `main.dol` fails its check, or its cut-scenes cannot be read, the port prints the message that
names the table and the reason, shows it in the same message box when stderr goes nowhere, closes the disc, shuts down the flight recorder,
the mouse, the menu and Aurora, and returns 1 (phase "shutting down after the disc's game data failed its check"). No crash report.

Since 2026-10-29 (release blockers R2, R3, `disc.md`) both checks, and the header check (`GYFEA4`), are one step (`port_disc_startup`,
phase "opening the disc image and reading the game data from its main.dol"), and the step has three ways out, each with the same teardown
(the disc closed, the flight recorder, the mouse, the menu and Aurora shut down), and no crash report:

| Case | Status | Message |
|---|---|---|
| `--disc` or `YUGIOH_DISC` names an image that does not open, is not GYFEA4 or fails the game data checks | 1 | stderr, and a message box when stderr goes nowhere (as before) |
| a scripted run (`--selftest`, `--frames`, `--seconds`, `--input-script`, `--autoplay`, `PORT_NO_DIALOG=1`) with no image or a bad `disc.path` | 1 | the same |
| the player cancels the file dialog (no image, or after a refused pick) | 0 | `[disc] no disc image chosen: the game ends` |

A refused `disc.path` or dialog pick is not a way out: its reason is shown (a box, or stderr only with `PORT_DISC_DIALOG` or
`PORT_NO_MESSAGE_BOX=1`) and the dialog opens again. Phases: "shutting down after the disc image could not be used", "shutting down: no
disc image was chosen".

## Vulkan start-up crash (2026-10-21, environmental)

Two self-test runs on the owner's machine, after an AMD driver update and before a restart, ended 2 s after start with an access
violation executing address 0 on the main thread, frame -1, and an empty stack. The log: `D3D12CreateDevice failed with
DXGI_ERROR_UNSUPPORTED`, "Ignoring CPU adapter: Microsoft Basic Render Driver" (the only D3D12 adapter left was WARP), Aurora fell back
to Vulkan, got the RX 6700 XT (driver 26.10.1), configured the surface (RGBA8Unorm, Immediate) and died before its next log line
("No bundled initial pipeline cache"). Between those two lines Aurora creates its copy and resample pipelines, the GPU profiler and
the first swapchain; no port code runs there (the port's first code after the surface is the settings menu's ImGui callback, which
comes after "Using framebuffer size"), and none of it is backend-specific in the port. After the restart, with the same driver version,
Vulkan works: the self test passes on Vulkan and on D3D12 (0 failures each), and `playability_flows.py win` passes on both. So the null
call was inside Aurora, Dawn or the half-updated driver. What changed so that the next one is easier to read: the report now has the
phase ("starting Aurora: window, graphics device and swapchain ...") and the build version, and the stack shows the caller of a null
call; `--gpu-backend` lets a player whose D3D12 or Vulkan driver is broken choose the other one.
* `PORT_CRASH_DIR=<folder>`: where reports go.

## Verification (2026-10-11)

* Self test (`port_selftest_crash.c`, 19 checks): the writer is run as the filter runs it for a made-up access violation (`port_crash_write_test_report`,
  same folder choice, naming, text) without crashing: the report has its header, the exception with its meaning and touched address, the game
  frame and scene, the settings, command line, thread, stack with module offsets and with symbols, the log lines in order, the saved path; a second
  report gets another name; with the first folder unwritable (a file in the way) the report goes to the next folder; with no folder it says so and
  carries on; the error mode is put back after something clears it.
* Real crashes (`python crash_kinds.py`, game on monitor 2, windowed, muted, scratch card and `PORT_CRASH_DIR`): `av`, `thread`, `abort`, `stack`, `crt`, `div` all
  exit with status 3 in about 4 s, leave a report that names the right exception and the game frame 60, and started no `WerFault.exe`. The old flight
  recorder crash (below) produced a report with `collector_main ... port_flight.cpp:250` on a non-main thread.

Checks of 2026-10-21 (exit paths, null calls, phase): the self test gained three checks (the report has the phase and the build
version, the walker lists the caller of a made-up null call) and the flight self test one (the exit guard joins both threads); no
arguments and a missing `--disc` path both exit with status 1 and no report (the build before the fix: status 3 and the
`g_collector` report, reproduced); `PORT_CRASH_TEST=null@60` gives `#00 0x0`, `#01 run_test_crash`, `#02 port_run_game`,
`#03 aurora_main`.

## Not verified

* A crash from Explorer with a read-only install folder (the fallback was tested by the self test with a blocked folder, not with a real read-only
  `Program Files` install).
* A heap corruption crash with the heap lock held by the crashed thread (the watchdog ends the process after 20 s; not provoked).
* Other platforms: `crash_handler.c` is Windows-only (`#ifdef _WIN32`). Linux has its own reporter, `crash_handler_posix.c` (2026-10-30,
  `linux.md` "Crash reports"): fatal signals on an alternate stack, the same report text and folders, `backtrace()` and `dladdr()`
  for the stack. Its abort path wrote a report on Linux (Aurora's fatal error at start-up, `linux.md`); a SIGSEGV in the game was
  not provoked (the game does not run there yet). macOS and the rest: a no-op as before.
* The no-disc message box (2026-10-21): shown only when stderr goes nowhere; every test run has stderr, so the box itself was not seen.
  Start `yugioh_fk.exe` from Explorer with no `YUGIOH_DISC` to see it.
* The Vulkan start-up crash itself: not reproducible with a healthy driver; Aurora's fallback from a failed first backend was run with
  `PORT_GPU_BACKEND_RAW=6` (OpenGL ES fails, D3D12 follows), not with a D3D12 that finds only WARP and then Vulkan.
