# Crash reports

When the game dies (an access violation, `abort()`, an Aurora `FATAL` line, a stack overflow, a stack-cookie failure, a CRT call with a bad
argument), the PC build writes a report to **a file** and to stderr. `yugioh_fk.exe` is a GUI-subsystem program: started from Explorer or a
shortcut its stderr goes nowhere, so the file is what a player has.

## Where the file is

| Case | Folder |
|---|---|
| normal | `crash/` next to `yugioh_fk.exe` (made when the report is written); file name `crash-<yyyymmdd>-<hhmmss>.txt` |
| `--data-dir <dir>` / `PORT_DATA_DIR` | `crash/` in that folder |
| the exe's folder cannot be written (a read-only install) | `crash\` in the per-user folder, `%APPDATA%\Yu-Gi-Oh! The Falsebound Kingdom\crash\` (the folder of the memory card and, in that case, of the settings and mods, `disc.md` "Where the port's own files go") |
| `PORT_CRASH_DIR=<folder>` | exactly that folder, nothing else tried (developer and test use) |

The choice is made at start-up (`port_paths.c`: a probe file that deletes itself in the exe's folder); there is one folder, and the
portable mode never touches the per-user folder. A second report in the same second gets `-2`, `-3`, ... The settings menu's Help tab
shows the folder in a line of text ("If the game crashes, a report is written to: ..."); it has no button (nothing launches Explorer).

## What is in a report

`Version` (git describe of the build, set at start so a report from Aurora's own start-up has it), time, what happened, the exception
code with its meaning, the faulting address with `module+offset`, the address an access violation touched, the thread (and whether it is
the main thread), the **game frame and scene** the loop was in, the **phase** (what `pc_main.c` was doing: reading the settings, starting
Aurora (window, graphics device, swapchain: Aurora, Dawn and the driver), starting the port's layers, opening the disc, running the game,
shutting down), the executable's path, the **command line**, a snapshot of the settings that matter (aspect, HUD anchor, fullscreen,
internal resolution, MSAA, frame rate, interpolation, VSync, effects, mods, mouse, mute: refreshed whenever a setting changes), the main
registers, the stack as `module+offset` (for use with the PDB of that build), **the last 256 lines of Aurora's log and the port's own
notes** (one line each, with the time since start: an Aurora `FATAL` line that led to an `abort()` is the most useful line of the file),
then the same stack with symbols and source lines from the PDB next to the executable, and for an access violation the data symbol the
address falls in (`text_bank+0x5a1e0` says which table an index ran off).

Not in the report: ordinary console output (`printf` of the port and the game is not kept; a ring for it would need `stdout` redirected
through a pipe, which every scripted run's log reading depends on). The command line contains the path of the disc image; it is the
user's own path, so look at it before posting a report.

## How it is written (`src/crash_handler.c`)

The writer runs inside an exception filter, possibly with the heap or the CRT locked by the thread that crashed. It therefore formats into a
static buffer and writes with `WriteFile` (no allocation, no CRT stdio). The order is: everything that needs no heap (header, registers, the
stack unwound with `RtlVirtualUnwind`, the log ring) is written and flushed first; the symbol lookup (DbgHelp allocates) comes last, inside a
`__try`, so a crash in it keeps what is on disk. A **watchdog thread** (created at start-up, idle until a crash) ends the process 20 s after a
crash if the reporter hangs. A stack overflow is reported from a helper thread with its own stack. A second thread crashing at the same time waits
for the exit; a crash inside the reporter ends the process at once. The process exits with status 3.

**A call through a null (or stray) function pointer** leaves RIP = 0 (or an address in no module), which has no unwind data; the walker
then takes the caller's return address from the top of the stack, as for a leaf function, so the report lists `#00 0x0` and then the
caller.

The same writer serves `abort()` (SIGABRT handler: Aurora's assertions, `std::terminate`, the log callback on a fatal message), the CRT's invalid
parameter handler, and the `/GS` failure hook.

**No Windows Error Reporting dialog.** The process error mode is set to `SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX` at start
and **put back every game tick**: something in the process clears `SEM_NOGPFAULTERRORBOX` once the first GPU pipeline is created (code that
loads a GPU driver module sets and restores the mode from several threads; not pinned down). A crash that bypasses the filter (a fail-fast
from a library) then ends the process without a dialog.

**Linux** has its own reporter, `crash_handler_posix.c` (`linux.md` "Crash reports"): fatal signals on an alternate stack, the same report
text and folders, `backtrace()` and `dladdr()` for the stack. On macOS and other systems the reporter is a no-op.

## Developer switches

* `PORT_CRASH_TEST=<kind>[@<game frame>]`: crash on purpose (default frame 120). Kinds: `av` (null write), `thread` (null write on another thread),
  `abort`, `stack` (runaway recursion), `crt` (`printf(NULL)`), `div` (integer divide by zero), `null` (a call through a null function
  pointer). Developer-only; combine with `PORT_CRASH_DIR`.
* `PORT_CRASH_DIR=<folder>`: where reports go.
* `--gpu-backend auto|d3d12|vulkan|d3d11` (`graphics.backend`, `PORT_GRAPHICS_BACKEND`): the graphics API to try first (`display.md`,
  "Graphics API"); `PORT_GPU_BACKEND_RAW=6` makes Aurora fail its first try and fall back.

## Exit paths

Every way out of `main` shuts down what it started. As a last line of defence the flight recorder has a static guard object, destroyed
before its threads, that stops and joins the collector and the saver thread when the process exits without `port_flight_shutdown`
(`flight-recorder.md`, "Teardown"); a still-joinable `std::thread` would otherwise call `std::terminate` from its static destructor and
turn a plain exit into a crash report.

Opening the disc is one step (`port_disc_startup`, phase "opening the disc image and reading the game data from its main.dol",
`disc.md`): the header check (`GYFEA4`), the game data checks of the disc's `main.dol` (`port_doldata_start_check`, `dol-data.md`) and
its cut-scenes. It has three ways out, each with the same teardown (the disc closed, the flight recorder, the mouse, the menu and Aurora
shut down) and no crash report:

| Case | Status | Message |
|---|---|---|
| `--disc` or `YUGIOH_DISC` names an image that does not open, is not GYFEA4 or fails the game data checks | 1 | stderr (the message names the table and the reason), and a message box when stderr goes nowhere |
| a scripted run (`--selftest`, `--frames`, `--seconds`, `--input-script`, `--autoplay`, `PORT_NO_DIALOG=1`) with no image or a bad `disc.path` | 1 | the same |
| the player cancels the file dialog (no image, or after a refused pick) | 0 | `[disc] no disc image chosen: the game ends` |

The message box (shown only when stderr goes nowhere: started from Explorer or a shortcut, `port_console_present()` in
`win_console.c`) is the only thing a person who double-clicked the exe sees; a scripted run always has stderr, so it never waits on the
box. A refused `disc.path` or dialog pick is not a way out: its reason is shown (a box, or stderr only with `PORT_DISC_DIALOG` or
`PORT_NO_MESSAGE_BOX=1`) and the dialog opens again. Phases: "shutting down after the disc image could not be used", "shutting down
after the disc's game data failed its check", "shutting down: no disc image was chosen".

## Vulkan start-up crash

Seen once on an AMD machine after a driver update and before a restart: D3D12 found only WARP (`D3D12CreateDevice failed with
DXGI_ERROR_UNSUPPORTED`, "Ignoring CPU adapter: Microsoft Basic Render Driver"), Aurora fell back to Vulkan, configured the surface and
died with an access violation executing address 0 before its next log line ("No bundled initial pipeline cache"). No port code runs
there (Aurora creates its copy and resample pipelines, the GPU profiler and the first swapchain), and after a restart with the same driver
both backends work, so the null call was inside Aurora, Dawn or the half-updated driver. A report of such a crash names the phase
("starting Aurora: window, graphics device and swapchain ...") and the caller of the null call; `--gpu-backend` lets a player whose
D3D12 or Vulkan driver is broken choose the other one.

## Tests

* Self test (`port_selftest_crash.c`): the writer is run as the filter runs it for a made-up access violation (`port_crash_write_test_report`,
  same folder choice, naming, text) without crashing, and the report is checked for every part listed above (phase and version included,
  and the caller of a made-up null call); a second report gets another name; with the first folder unwritable the report goes to the next
  folder; with no folder it says so and carries on; the error mode is put back after something clears it. The flight recorder's self test
  checks that the exit guard joins both threads.
* Real crashes: `PORT_CRASH_TEST` with each kind, windowed, muted, a scratch card and `PORT_CRASH_DIR`; each exits with status 3 and
  leaves a report naming the right exception and game frame, with no `WerFault.exe`.

## Not verified

* A crash from Explorer with a read-only install folder (the fallback is tested with a blocked folder, not a real read-only `Program
  Files` install).
* A heap corruption crash with the heap lock held by the crashed thread (the watchdog ends the process after 20 s; not provoked).
* A SIGSEGV of the game on Linux (the abort path has written reports there).
* The message box itself (every test run has stderr). Start `yugioh_fk.exe` from Explorer with no `YUGIOH_DISC` to see it.
* Aurora's fallback when D3D12 finds only WARP (the fallback was run with `PORT_GPU_BACKEND_RAW=6` only).
