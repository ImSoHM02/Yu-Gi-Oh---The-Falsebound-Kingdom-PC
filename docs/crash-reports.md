# Crash reports (2026-10-11)

When the game dies (an access violation, `abort()`, an Aurora `FATAL` line, a stack overflow, a stack-cookie failure, a CRT call with a bad
argument), the PC build writes a report. `yugioh_fk.exe` is a GUI-subsystem program, so a crash from Explorer or a shortcut used to leave
nothing: stderr went nowhere. Now the report goes to **a file** and to stderr.

## Where the file is

| Case | Folder |
|---|---|
| normal | `crash/` next to `yugioh_fk.exe` (made when the report is written); file name `crash-<yyyymmdd>-<hhmmss>.txt` |
| the exe's folder cannot be written (a read-only install) | `%LOCALAPPDATA%\yugioh_fk\crash\` |
| `PORT_CRASH_DIR=<folder>` | exactly that folder, nothing else tried (developer and test use) |

The choice is made at start-up (a probe file that deletes itself in the exe's folder); if the first folder still fails when the crash comes,
the second is tried. A second report in the same second gets `-2`, `-3`, ... The settings menu's Help tab shows the folder in a line of text
("If the game crashes, a report is written to: ..."); it has no button (nothing launches Explorer).

## What is in a report

`Version` (git describe of the build), time, what happened, the exception code with its meaning, the faulting address with
`module+offset`, the address an access violation touched, the thread (and whether it is the main thread), the **game frame and scene**
the loop was in, the executable's path, the **command line**, a snapshot of the settings that matter (aspect, HUD anchor, fullscreen,
internal resolution, MSAA, frame rate, interpolation, VSync, effects, mods, mouse, mute: refreshed whenever a setting changes), the main
registers, the stack as `module+offset` (for use with the PDB of that build), **the last 256 lines of Aurora's log and the port's own
notes** (one line each, with the time since start: an Aurora `FATAL` line that led to an `abort()` is the most useful line of the file),
then the same stack with symbols and source lines from the PDB next to the executable, and for an access violation the data symbol the
address falls in (`lbl_800F157C+0x5a1e0` says which table an index ran off).

Not in the report: ordinary console output (`printf` of the port and the game is not kept; a ring for it would need `stdout` redirected through
a pipe, which every scripted run's log reading depends on, so it was left out). The command line contains the path of the disc image; it is
the user's own path, but look at it before posting a report.

## How it is written (`port/src/crash_handler.c`)

The writer runs inside an exception filter, possibly with the heap or the CRT locked by the thread that crashed. It therefore formats into a
static buffer and writes with `WriteFile` (no allocation, no CRT stdio). The order is: everything that needs no heap (header, registers, the
stack unwound with `RtlVirtualUnwind`, the log ring) is written and flushed first; the symbol lookup (DbgHelp allocates) comes last, inside a
`__try`, so a crash in it keeps what is on disk. A **watchdog thread** (created at start-up, idle until a crash) ends the process 20 s after a
crash if the reporter hangs. A stack overflow is reported from a helper thread with its own stack. A second thread crashing at the same time waits
for the exit; a crash inside the reporter ends the process at once. The process exits with status 3.

The same writer serves `abort()` (SIGABRT handler: Aurora's assertions, `std::terminate`, the log callback on a fatal message), the CRT's invalid
parameter handler, and the `/GS` failure hook.

**No Windows Error Reporting dialog.** The process error mode is set to `SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX` at start
and **put back every game tick**: the self test found `SEM_NOGPFAULTERRORBOX` gone (mode `0x8001`) once the flight recorder had created its first GPU
pipeline, so something in the process (code that loads a GPU driver module sets and restores the mode from several threads; not pinned down) clears it.
A crash that bypasses the filter (a fail-fast from a library) then ends the process without a dialog.

## Developer switches

* `PORT_CRASH_TEST=<kind>[@<game frame>]`: crash on purpose (default frame 120). Kinds: `av` (null write), `thread` (null write on another thread),
  `abort`, `stack` (runaway recursion), `crt` (`printf(NULL)`), `div` (integer divide by zero). Developer-only; combine with `PORT_CRASH_DIR`.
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

## Not verified

* A crash from Explorer with a read-only install folder (the fallback was tested by the self test with a blocked folder, not with a real read-only
  `Program Files` install).
* A heap corruption crash with the heap lock held by the crashed thread (the watchdog ends the process after 20 s; not provoked).
* Other platforms: the file is Windows-only (`#ifdef _WIN32`); elsewhere the handler is a no-op as before.
