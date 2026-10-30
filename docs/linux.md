# Linux build (2026-10-30, release checklist R14)

The PC port builds and links on Linux x64 (Ubuntu 26.04 in WSL2, clang 20.1.8, the same Aurora pin as Windows). The parts that
need no window run and agree with the Windows build byte for byte. **The game itself has not run on Linux yet:** Aurora needs a
window surface (X11 or Wayland), the build machine had no virtual display server and no X11/Wayland development headers, and
installing them needs `sudo` (see "What is missing"). WSLg would show a real window on the Windows desktop, which test runs must
never do, so the game was only started with no display at all, where Aurora stops at once.

## What was run (2026-10-30, WSL2 on the owner's PC, 6 cores, 8 GB)

| Check | Linux | Windows (same commit) |
|---|---|---|
| Build (`yugioh_fk`, `archive_test`) | links, 0 errors | links |
| `gen_dat_types.py` (archive descriptors) | output identical to Windows except the comment naming the target | reference |
| `archive_test --all --scan-models --no-stock --check-extents --tpl` (every model archive and TPL through the descriptor loader) | 197 lines, identical to Windows apart from paths, one pointer value and the timing; same host-layout digest `0xD7E887DFDBBAEE30` | reference |
| `--dump-data` (every table, the text bank and the event scripts decoded from the disc's `main.dol`, written as mod files) | 33 files, SHA-1 identical to Windows | reference |
| `--verify-disc` (SHA-1 of the whole image through nod) | DIFFERS, `4668698...`, 60 s | DIFFERS, `4668698...`, 67 s (the owner's image, `disc.md`) |
| `--selftest` | does not start: Aurora finds no surface (below) | **1,760 PASS / 0 FAIL** (`<scratch>/review6`) |
| Struct layouts: every header of `include/game`, `include/sysdolphin/baselib`, `include/sound` compiled alone with clang's record layout dump, SysV against MSVC bit-field rules (`-mms-bitfields`) | 450 records, the same under both rules (only glibc's `FILE` differs); the only `long` fields (8 bytes here, 4 on Windows) are the SDK's AXFX and AX aux structs, run-time only and unused by the port (silent reverb stand-in, the aux callback is never called) | (MSVC rules) |
| Crash report on `abort()` | written to stderr and `PORT_CRASH_DIR` (Aurora's fatal "Error creating window") | (Windows reporter unchanged) |

The headless start, in order: Aurora tries Vulkan, OpenGL ES and Null, each fails with "Failed to create surface", then
`FATAL: aurora; Error creating window` and `abort()`; the crash reporter writes its report and the process exits with status 3.
Aurora (`lib/dawn/BackendBinding.cpp`) creates a surface only for SDL's `x11` and `wayland` video drivers; there is no headless
path, and `aurora_begin_frame` draws nothing without a surface.

## Building

Tools (nothing installed system-wide in this run): CMake 4.2 and GCC 15 (for libstdc++ and GNU ld) were already there; clang
20.1.8 (`LLVM-20.1.8-Linux-X64.tar.xz`, the version of the Windows build's clang-cl) and ninja 1.13.1 came from their GitHub
releases into the home folder. lld from that tarball needs `libxml2.so.2`, which Ubuntu 26.04 no longer has, so GNU ld links.
Python 3.11 or later (3.14 here) for the generators.

```
export PATH=<llvm>/bin:<ninja dir>:$PATH
git clone <repository> src            # on WSL: the Linux file system, not /mnt/c or /mnt/f (several times faster)
python3 src/port/tools/pcbuild.py --build-dir ~/fbk-linux/build configure [-DSDL_UNIX_CONSOLE_BUILD=ON]
python3 src/port/tools/pcbuild.py --build-dir ~/fbk-linux/build build all -j 4
```

`pcbuild.py` on Linux uses `clang`/`clang++` from `PATH` (or `$CC`/`$CXX`) and no MSVC environment. Keep `-j` at 4 or less
on an 8 GB machine. `-DSDL_UNIX_CONSOLE_BUILD=ON` is needed only when the X11 and Wayland headers are missing: SDL then has only its
`dummy` and `offscreen` video drivers, so that build can never open a window (useful for headless checks, useless for playing).

Timings (WSL2, 6 cores, `-j 4`, from scratch through `pcbuild.py`): configure 145 s (with the downloads of Aurora, Dawn,
SDL3, nod and the libraries), build 123 s for 1,148 steps; the build folder is 660 MB, `yugioh_fk` 88 MB (RelWithDebInfo, debug
info inside). The executable is static apart from glibc,
libstdc++, libgcc and the zlib-ng the build makes (`libz.so.1`, found through the RUNPATH): Dawn, SDL3, nod and abseil are linked in.
Vulkan is loaded at run time (`libvulkan.so.1` and Mesa's drivers were installed; lavapipe is the CPU device WSL would use).

What changed for Linux (all in `port/`):

* `port/tools/gen_dat_types.py`: the GameCube layout comes from clang's `i686-pc-linux-gnu -malign-double` (8-byte doubles and long
  longs in structs, as the MSVC i686 layout and the PowerPC EABI have) and the host layout from `x86_64-pc-linux-gnu`; no Windows
  headers needed. A stand-in `gnu/stubs-32.h` covers glibc's 32-bit headers when the multilib package is missing. Output identical.
* `port/CMakeLists.txt`: the game and port libraries in one rescanned link group (`$<LINK_GROUP:RESCAN,...>`; they call each other
  both ways, and GNU ld reads each archive once, where the MSVC linker rescans), `-rdynamic` for the crash reporter's symbol names,
  `-Wno-c++11-narrowing` for the sound driver and unresolved symbols ignored for `archive_test` (`-no-pie`: in a PIE GNU ld leaves
  them as PLT entries the loader refuses), as the MSVC options already did.
* MSVC-only CRT names used by the port mapped to POSIX ones (`_stricmp`, `_strnicmp`, `strtok_s` in `port_autoplay.c`,
  `port_input.c`, `audio_out.cpp`). They had compiled as implicit declarations (the decomp's `-Wno-implicit-function-declaration`
  covers port files too) and only failed where an `int` became a pointer or at the link.
* `sdk_vi.c`: `port_vi_period_ns` defined with its declared type (`uint64_t` is `unsigned long` on Linux, not `unsigned long long`).
* `crash_handler_posix.c` (new): the crash reporter for Linux (below).

No decomp source changed.

## Crash reports

`crash_handler_posix.c` has the API of `crash_handler.c`: SIGSEGV, SIGBUS, SIGFPE, SIGILL and SIGABRT (so `abort()`) are caught on
an alternate signal stack; the report has the same lines as on Windows (version, time, what, signal with the faulting address and
for SIGSEGV whether it was a read, write or execute, thread, game frame and scene, phase, process and command line, settings,
registers, stack as module+offset, the log ring) and goes to stderr and `crash/crash-<date>-<time>.txt` next to the executable,
else `crash/` in the per-user folder; `PORT_CRASH_DIR` overrides. The stack comes from `backtrace()`, the names from `dladdr()`
after everything else is written (the executable exports its functions with `-rdynamic`; static functions print `?`, and
`addr2line -f -e yugioh_fk <offset>` names them from the debug info). `alarm(20)` is the watchdog. `PORT_CRASH_TEST` takes `av`,
`null`, `thread`, `abort`, `stack` and `div`. `port_symbol_name`, `port_stack_addresses` and `port_print_stack` (diagnostics of the
display layer and the EFB copy) work through the same calls.

Not ported: the Error Reporting dialog switch (`port_crash_error_mode()` is 0), the CRT invalid-parameter and `/GS` hooks (glibc has
no equivalent), and the self test of the reporter (`port_selftest_crash.c` checks Windows behaviour; it reports nothing on Linux).

## Disabled or different on Linux

* The screenshot (`--shot`, F12, autoplay's screenshots, the frame generation shots, the Developer tab's button): `port_screenshot_png`
  is a PrintWindow capture of the window, Windows only; elsewhere it writes nothing and reports failure. The flight recorder's own frames (read back from the GPU) are portable.
* `win_console.c` (attaching to the parent's console) does nothing; stdout and stderr are the terminal's.
* The release folder (`package.py`) and the third-party notices are written for the Windows package (DLL names, `dxcompiler.dll`).
* The pinned downloads (R8): `AuroraPin.cmake` pins the Windows packages only. On Linux Aurora downloads Dawn's and nod's Linux
  packages without a hash and builds SDL3 from source, and configure warns that `sdl3_prebuilt` is not pinned. A Linux release would
  need those hashes too. The pinned Aurora itself is the same everywhere: CMake downloads and extracts it and applies the patches in
  `port/cmake/aurora-patches/` with `git apply` (`link-bringup.md` "Aurora pin"), so git must be on the PATH, as it is for a clone
  (2026-10-30; not run on Linux yet, the patch step uses only CMake commands and git).

## What is missing to run the game

On the build machine (needs `sudo`, which this run did not have):

* to make SDL able to open a window: `libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxfixes-dev libxi-dev libxss-dev
  libxtst-dev libxkbcommon-dev libwayland-dev wayland-protocols libdecor-0-dev libegl-dev libgl-dev libdrm-dev libgbm-dev`, sound:
  `libasound2-dev libpulse-dev libpipewire-0.3-dev`, and `libudev-dev libdbus-1-dev` (SDL's Linux build list); then configure without
  `-DSDL_UNIX_CONSOLE_BUILD=ON`;
* to run with no visible window (WSL, CI): `xvfb` (a private X server), then for example
  `env -u WAYLAND_DISPLAY xvfb-run -a -s "-screen 0 1280x960x24" env SDL_VIDEODRIVER=x11 ./yugioh_fk --selftest --mute --windowed
  --card-dir <scratch> --settings <scratch>/yugioh_fk.ini --mods-dir <scratch>/mods --disc <image>`. Check first that `DISPLAY` points
  at the Xvfb server and not at WSLg's `:0`. Vulkan on lavapipe (`mesa-vulkan-drivers`, installed) is then the likely device.

Alternatively Aurora could learn to render without a surface (an offscreen target when SDL's driver is `offscreen`); that is an
Aurora change, not a port one.

## Not verified

* The game on Linux: boot, the title, the self test, sound, input, a real desktop (X11 or Wayland), a real GPU.
* The SIGSEGV path of the crash reporter (only `abort()` happened); the alternate stack on a stack overflow.
* GCC as the compiler (only clang was used; the decomp relies on clang's acceptance of a few CodeWarrior forms).
* Behaviour that depends on `long` being 64 bits on Linux (32 on Windows) outside struct layouts (checked above): the decomp uses
  `s32`/`u32` (`int`); the port's `long` locals are `strtol`/`ftell` results. Nothing found, nothing run.
