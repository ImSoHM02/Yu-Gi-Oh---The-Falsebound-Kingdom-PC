# Linux build (2026-10-30, release checklist R14)

The PC port builds and links on Linux x64 (Ubuntu 26.04 in WSL2, clang 20.1.8, the same Aurora pin as Windows). The parts that
need no window run and agree with the Windows build byte for byte. **Since 2026-10-31 the game runs on Linux** under a private
X server (Xvfb) on Mesa's lavapipe (Vulkan on the CPU): the self test passes (1,868 / 0, every check Windows has apart from 27
Windows-only ones), and a scripted run goes from the opening movie through the title, NEW GAME, the first story dialogue, Team
Make Up and the map of mission 1 into the first battle and back to the map, with the decompiled effect modules (see "Running the
game"). **Since 2026-10-31 (lane LINUXAUDIO) SDL has its PipeWire, PulseAudio and Wayland backends** next to X11 and ALSA: the
game's sound reached private PipeWire and PulseAudio servers, and it ran on a headless Wayland compositor (see "Sound and
Wayland"). A real Linux desktop, a real GPU and sound on real speakers are not tried yet. **Since 2026-11-18 (lane LINUXPKG)
`package.py` makes a Linux release** as a tarball and an AppImage (see "Making a Linux release").

## Running the game (2026-10-31, lane LINUXRUN)

Packages installed in the owner's WSL (Ubuntu 26.04, `apt-get install -y` as root, owner's permission of 2026-10-31):
`xvfb` 21.1.22, `libx11-dev` 1.8.13, `libxext-dev` 1.3.4, `libxrandr-dev` 1.5.4, `libxcursor-dev` 1.2.3, `libxfixes-dev` 6.0.0,
`libxi-dev` 1.8.2, `libxss-dev` 1.2.3, `libxtst-dev` 1.2.5, `libxkbcommon-dev` 1.13.1, `libwayland-dev` 1.24.0, `wayland-protocols`
1.47, `libdecor-0-dev` 0.2.5, `libegl-dev`/`libgl-dev` 1.7.0, `libdrm-dev` 2.4.131, `libgbm-dev` and `mesa-vulkan-drivers` 26.0.8,
`libasound2-dev` 1.2.15.3, `libpulse-dev` 17.0, `libpipewire-0.3-dev` 1.6.2, `libudev-dev` 259.9, `libdbus-1-dev` 1.16.2 (apt added
their dependencies, among them `zlib1g-dev`, `libglib2.0-dev` and `libxcb1-dev`). Configure without `-DSDL_UNIX_CONSOLE_BUILD`
(137 s from scratch), build `yugioh_fk` (130 s, `-j 4`).

The run command (scripts in the lane's scratch folder `xrun.sh`, `xboot.sh`):

```
env -u WAYLAND_DISPLAY -u DISPLAY xvfb-run -a -n 99 -s "-screen 0 1280x960x24" \
  env SDL_VIDEODRIVER=x11 PORT_ALLOW_CPU_ADAPTER=1 PORT_CACHE_DIR=<scratch>/cache PORT_CRASH_DIR=<scratch>/crash \
  ./yugioh_fk --selftest --mute --windowed --card-dir <scratch>/card --settings <scratch>/yugioh_fk.ini --mods-dir <scratch>/mods \
  --disc <image>
```

The wrapper checks inside the session that `DISPLAY` is Xvfb's (`:99`), never WSLg's `:0`, and puts the kill timeout inside the
session so that `xvfb-run` still stops its server. The disc was read in place from `/mnt/f` (fast enough: the self test takes 12 s).

| Check | Linux (lavapipe) | Windows (same commit, `<scratch>/review6`) |
|---|---|---|
| `--selftest` | **1,868 PASS / 0 FAIL**, 12 s | 1,895 PASS / 0 FAIL, 37 s |
| Boot run (`--autoplay`, opening movie to the first battle and back, unpaced) | 13,959 game frames in 350 s, no error | (story runs, `playability.md`) |
| The same, paced | 14,109 frames in 486 s; 30 presents per second at the default settings; game frames median 33.3 ms, 90th percentile 38.5 ms; in the battle the presents cost 34 ms on the CPU device and the rate drops to 28-29 | |
| Device | Vulkan, `llvmpipe (LLVM 21.1.8, 256 bits) (CPU)`, surface RGBA8Unorm, Mailbox | |
| Sound | SDL had only ALSA then (since LINUXAUDIO also PipeWire and PulseAudio, "Sound and Wayland"); WSL has no ALSA card: `[audio] cannot open the playback device ... (running silent)`, the game goes on | |
| Effects | the decompiled modules run (a monster's special attack is drawn in the battle frames) | |

The 27 Windows-only checks: the crash reporter's self test (22: the Windows reporter, the Error Reporting dialog), file names
that differ only in case (3: case-insensitive on Windows, the card check's "save name in other case") and a file held open by
another program (2: Windows file locking). Every other PASS line is the same on both.

Frames (the flight recorder's, 640 x 480, `half`): `<scratch>/review/files/linuxrun/` (game content, not for the repository):
`01_opening_movie`, `01b_title`, `02_hub_first_dialogue`, `03_team_make_up`, `04_map_intro`, `05_map_free_cursor`,
`06_map_orders_given`, `07_battle_start`, `08`-`10_battle_later_a`-`c`, `11_map_after_battle`. They are taken with the autoplay
command `FLIGHT` (`input.md`) and `--set dev.flight_enabled=true --set dev.flight_seconds=1 --set dev.screenshot_dir=<scratch>/shots`.

Problems found and fixed (each its own commit; Windows self test unchanged at 1,895 / 0):

* **No device under Xvfb.** Aurora skips CPU adapters, so Vulkan refused lavapipe and Aurora went on to OpenGL ES on llvmpipe, which
  crashed in Mesa (`libgallium` SIGSEGV in Dawn's `PipelineGL::InitializeBase`, the first pipeline). `PORT_ALLOW_CPU_ADAPTER=1`
  (test hook, `port_display.c`) sets `AuroraConfig.allowCpuAdapter`. Off by default: a machine with a real GPU never needs it.
* **The effect modules ran as stubs.** The modules' work areas must be below 4 GB (`effect_host.c`); only Windows had an allocator for
  that. Linux now maps them with `mmap` at the same fixed addresses (`MAP_FIXED_NOREPLACE`).
* **The cheats' battle hooks were missing.** `CMakeLists.txt` compiled the decomp's `battle.c` next to the generated copy; both
  defined the same 176 symbols in one library and the linker took the first member it met: the generated one with MSVC, the decomp's
  with GNU ld. Only the generated copy is compiled now.
* **No battle or event cue sound.** `snd_play_in_group` passes `0x9000 | index` to `sd_play_a`, which the C header declares with an
  `int` and `sd_group.cpp` defines with a `u8` (as the console code does; the callee keeps the low byte). The Windows x64 ABI leaves
  the narrowing to the callee, as the console does; under System V clang's callee assumes the caller narrowed, so on Linux it read
  slot 0x9000 + index and played nothing. The generated `sound_if.c` passes the low byte (`gen_pc_sources.py`). A scan of the decomp
  for other functions defined with a narrow parameter and declared wider found only views already limited to the console build
  (`event.c`'s `asset_load`, `battle.c`'s `cam_fx_start`) and `sd_script_run_ok`, whose only caller passes a value that fits.

Problems left:

* SDL's PulseAudio, PipeWire and Wayland were off, and configure warned that `zlib` was the system's (`zlib1g-dev`), because
  `AuroraPin.cmake` switched pkg-config off for the whole build. Both settled on 2026-10-31 without unpinning anything ("Sound and
  Wayland" below).

## Sound and Wayland (2026-10-31, lane LINUXAUDIO)

**What changed** (`cmake/AuroraPin.cmake`, `cmake/sdl-system-libs.cmake`; `link-bringup.md` "Aurora pin" has the details):
pkg-config is turned back on only in SDL's own directory scope (a file CMake runs at SDL's `project()` call), so SDL finds the
system's sound and window libraries, while Aurora's scope keeps it off and zlib-ng, libpng, FreeType, SQLite, zstd and the others
still come from their downloads. Aurora's first `find_package(ZLIB)` is answered by a placeholder in CMake's redirect folder, so the
system zlib is no longer taken (no `Found ZLIB` in the configure log; `zlib`, `libpng`, `Freetype`, `sqlite3`, `zstd` all "Fetching").
The port's log names the drivers SDL took: `[audio] playback device '...': 48000 Hz, 2 channels (SDL driver pulseaudio)` and
`[gpu] backend Vulkan; SDL video driver wayland; ...` (Windows: `windows`).

SDL's configure summary on the WSL machine (the dev packages of "Running the game"), before and after:

| | Before | After |
|---|---|---|
| Audio drivers | `alsa(dynamic) disk dummy` | `alsa(dynamic) disk dummy pipewire(dynamic) pulseaudio(dynamic)` |
| Video drivers | `dummy offscreen x11(dynamic)` | `dummy kmsdrm(dynamic) offscreen wayland(dynamic) x11(dynamic)` |
| Options that changed | | `SDL_PULSEAUDIO`, `SDL_PIPEWIRE`, `SDL_WAYLAND`, `SDL_WAYLAND_LIBDECOR`, `SDL_KMSDRM` (each with its `_SHARED`), `SDL_DBUS` |

pkg-config found libpipewire-0.3 1.6.2, libpulse 17.0, wayland-client/-egl/-cursor, egl, xkbcommon 1.13.1, libdecor-0 0.2.5, libdrm
and gbm; not found (optional): jack, sndio, fribidi, libthai, libunwind, libusb-1.0. Every backend is loaded at run time: the
executable's `NEEDED` list is the same as before (`libz.so.1`, `libm`, `libstdc++`, `libgcc_s`, `libc`, the loader) and names
`libpulse.so.0`, `libpipewire-0.3.so.0`, `libwayland-client.so.0`, `libdecor-0.so.0`, `libxkbcommon.so.0`, `libasound.so.2` and
`libdbus-1.so.3` only as strings, so a machine without them still starts. `libz.so.1` is now the build's zlib-ng (found through the
RUNPATH, as on 2026-10-30 before `zlib1g-dev` was installed); a Linux release folder would ship it or rely on the system's
`libz.so.1` (zlib-ng is built in zlib-compatible mode).

**Test packages** (WSL, `apt-get install -y --no-install-recommends` as root, owner's permission for the Linux test run):
`pulseaudio` and `pulseaudio-utils` 1:17.0+dfsg1-2ubuntu4, `weston` 14.0.2-5, `pipewire` and `pipewire-bin` 1.6.2-1ubuntu1.2,
`wireplumber` 0.5.13-1ubuntu1.1; apt added their dependencies (among them `libasound2-plugins`, which routes ALSA's default device
through PulseAudio when a server answers, and FFmpeg, FreeRDP and GStreamer libraries). Their per-user autostart units (`pulseaudio`,
`pipewire`, `wireplumber`) were disabled again with `systemctl --global disable`, so no sound server starts next to WSLg's.

**How the checks ran** (scripts `la_*.sh` in the lane's scratch folder; nothing reached the owner's desktop or speakers): every run
has an environment without `DISPLAY`, `WAYLAND_DISPLAY`, `PULSE_SERVER` (WSLg sets it to `/mnt/wslg/PulseServer`, the Windows
speakers) and the session bus, and `XDG_RUNTIME_DIR` points at a private folder (WSL's `/run/user/<uid>` holds links to WSLg's
Wayland socket and PulseAudio folder). The sound servers and the compositor were private instances on sockets in that folder:

```
pulseaudio -n --daemonize=no --use-pid-file=no --exit-idle-time=-1 --disable-shm=yes \
  --load="module-native-protocol-unix socket=<rt>/pulse/la.sock auth-anonymous=1" \
  --load="module-null-sink sink_name=la_null rate=48000 channels=2"   # checked first: pactl info, one sink, la_null
parecord --device=la_null.monitor --file-format=wav monitor.wav     # the sink's monitor, while the game runs
pipewire & wireplumber &     # a pipewire.conf.d fragment adds a support.null-audio-sink node "la_null"; no pipewire-pulse
pw-record -P stream.capture.sink=true --target la_null monitor.wav
weston --backend=headless --renderer=pixman --socket=la-wayland-1 --width=1280 --height=960 --idle-time=0 --no-config
```

| Check | Result |
|---|---|
| `--selftest` under Xvfb (`SDL_AUDIO_DRIVER=dummy`) | **1,977 PASS / 0 FAIL**, 11 s (Windows, same commit, `<scratch>/review4`: 2,004 / 0) |
| Sound, `SDL_AUDIO_DRIVER=pulseaudio`, unmuted, 45 s under Xvfb | `[audio] playback device 'LA_null': 48000 Hz, 2 channels (SDL driver pulseaudio)`; the null sink's monitor: silence for 14 s (loading), then RMS 1,700-7,600 through the opening movie and 1,900-3,000 on the title, 67% non-zero samples; the same levels as the game's own `PORT_AUDIO_WAV` dump over the same seconds |
| Sound, `SDL_AUDIO_DRIVER=pipewire` | `... 'LA_null': 44100 Hz, 2 channels (SDL driver pipewire)`; the monitor recording: RMS 1,850-7,700 from second 15 on, 66% non-zero |
| Sound, no `SDL_AUDIO_DRIVER`, only the PulseAudio server running (a PulseAudio-only desktop) | SDL took `pulseaudio` (its own order puts PipeWire first; no PipeWire server was running); the movie's sound on the monitor |
| Wayland: headless Weston, `SDL_VIDEODRIVER=wayland`, no X server, `--autoplay` | `[gpu] backend Vulkan; SDL video driver wayland`, surface BGRA8Unorm, Mailbox; opening movie, title and NEW GAME to the hub's first dialogue (frame 1,351) in 36 s unpaced; flight recorder frames in `<scratch>/review/files/linuxaudio/` (`wayland_01_opening_movie`, `wayland_02_title`, `wayland_03_hub_first_dialogue`) |

The recordings of both sinks (`pulse_null_sink_monitor.wav`, `pipewire_null_sink_monitor.wav`; game content, not for the
repository) and the per-second levels (`sound_levels.txt`) are in the same folder. The line `[audio] overrun of 'ax' (queue 265 ms,
dropped) at 0.24 s of audio` appears at the start of every unmuted run: the first audio arrives while the disc loads.

## What was run (2026-10-30, WSL2 on the owner's PC, 6 cores, 8 GB)

| Check | Linux | Windows (same commit) |
|---|---|---|
| Build (`yugioh_fk`, `archive_test`) | links, 0 errors | links |
| `gen_dat_types.py` (archive descriptors) | output identical to Windows except the comment naming the target | reference |
| `archive_test --all --scan-models --no-stock --check-extents --tpl` (every model archive and TPL through the descriptor loader) | 197 lines, identical to Windows apart from paths, one pointer value and the timing; same host-layout digest `0xD7E887DFDBBAEE30` | reference |
| `--dump-data` (every table, the text bank and the event scripts decoded from the disc's `main.dol`, written as mod files) | 33 files, SHA-1 identical to Windows | reference |
| `--verify-disc` (SHA-1 of the whole image through nod) | DIFFERS, `4668698...`, 60 s | DIFFERS, `4668698...`, 67 s (the owner's image, `disc.md`) |
| `--selftest` | did not start then: Aurora found no surface (below; runs since 2026-10-31, above) | **1,760 PASS / 0 FAIL** (`<scratch>/review6`) |
| Struct layouts: every header of `decomp/include/game`, `decomp/include/sysdolphin/baselib`, `decomp/include/sound` compiled alone with clang's record layout dump, SysV against MSVC bit-field rules (`-mms-bitfields`) | 450 records, the same under both rules (only glibc's `FILE` differs); the only `long` fields (8 bytes here, 4 on Windows) are the SDK's AXFX and AX aux structs, run-time only and unused by the port (silent reverb stand-in, the aux callback is never called) | (MSVC rules) |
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
git clone --recurse-submodules <port repository> src   # on WSL: the Linux file system, not /mnt/c or /mnt/f (several times faster)
python3 src/tools/pcbuild.py --build-dir ~/fbk-linux/build configure [-DSDL_UNIX_CONSOLE_BUILD=ON]
python3 src/tools/pcbuild.py --build-dir ~/fbk-linux/build build all -j 4
```

The decomp comes in as the `decomp/` submodule (`git submodule update --init` when the clone was made without
`--recurse-submodules`). Until the repository split of 2026-11-02 the port was the `port/` folder of the decomp's repository and these
commands ran `src/port/tools/pcbuild.py`.

`pcbuild.py` on Linux uses `clang`/`clang++` from `PATH` (or `$CC`/`$CXX`) and no MSVC environment. Keep `-j` at 4 or less
on an 8 GB machine. `-DSDL_UNIX_CONSOLE_BUILD=ON` is needed only when the X11 and Wayland headers are missing: SDL then has only its
`dummy` and `offscreen` video drivers, so that build can never open a window (useful for headless checks, useless for playing).

Timings (WSL2, 6 cores, `-j 4`, from scratch through `pcbuild.py`): configure 145 s (with the downloads of Aurora, Dawn,
SDL3, nod and the libraries), build 123 s for 1,148 steps; the build folder is 660 MB, `yugioh_fk` 88 MB (RelWithDebInfo, debug
info inside). The executable is static apart from glibc,
libstdc++, libgcc and the zlib-ng the build makes (`libz.so.1`, found through the RUNPATH): Dawn, SDL3, nod and abseil are linked in.
Vulkan is loaded at run time (`libvulkan.so.1` and Mesa's drivers were installed; lavapipe is the CPU device WSL would use).

What changed for Linux (all in `port/`):

* `tools/gen_dat_types.py`: the GameCube layout comes from clang's `i686-pc-linux-gnu -malign-double` (8-byte doubles and long
  longs in structs, as the MSVC i686 layout and the PowerPC EABI have) and the host layout from `x86_64-pc-linux-gnu`; no Windows
  headers needed. A stand-in `gnu/stubs-32.h` covers glibc's 32-bit headers when the multilib package is missing. Output identical.
* `CMakeLists.txt`: the game and port libraries in one rescanned link group (`$<LINK_GROUP:RESCAN,...>`; they call each other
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

## Making a Linux release (2026-11-18, lane LINUXPKG)

Two downloads with the same files: a plain tarball (`yugioh_fk-<version>-linux-x86_64.tar.gz`, for players and for launchers that
deploy games from inside a sandbox such as Flatpak, where extracting an AppImage is awkward) and an AppImage
(`yugioh_fk-<version>-x86_64.AppImage`). Both come from `tools/package.py` on the Linux build (on Linux `--platform linux` is the
default):

```
PORT_DECOMP_DIR=<decomp checkout> python3 tools/package.py --build-dir <build> --out <folder> \
  --dol <decomp>/orig/GYFEA4/sys/main.dol --disc <image> --tar --appimage
```

The tree (`<folder>`, also the tarball's top folder `yugioh_fk-<version>-linux-x86_64/`), from the build of 2026-11-18 (`0cfe3e5`):

| File | Bytes | What |
|---|---|---|
| `yugioh_fk` | 37.8 M | the program, debug info moved out (`objcopy --strip-debug`, a `.gnu_debuglink` to `yugioh_fk.debug`), RUNPATH `$ORIGIN/lib` |
| `lib/libz.so.1` | 203 k | zlib-ng 2.3.3 (the one shared library the build makes; the real file under its soname, no symlinks) |
| `initial_pipeline_cache.db` | 3.1 M | the starter pipeline cache (`pipeline-seed.md`) |
| `THIRD_PARTY_NOTICES.txt` | 233 k | `dist/`, LF line ends; its header and the `In:` lines name the Linux files |
| `README.txt` | 4.9 k | `dist/README-linux.txt` |
| `online-connect.md` | 4.0 k | from `docs/` |
| `yugioh_fk.debug` | 69.2 M | the debug info (`--no-pdb` leaves it out); tarball only |

Total 110.6 MB; the tarball is 39.2 MB, the AppImage 14.5 MB (zstd squashfs, without `yugioh_fk.debug`).

What the program needs from the system: glibc (`libc.so.6`, `libm.so.6`, `ld-linux-x86-64.so.2`), `libstdc++.so.6` and `libgcc_s.so.1`
(not shipped, see "glibc baseline"); at run time it opens Vulkan (`libvulkan.so.1` and the driver's ICD), and SDL opens the X11,
Wayland, libdecor, PipeWire, PulseAudio, ALSA, udev and D-Bus libraries it finds, all parts of the desktop. Dawn, SDL3, nod, libpng,
FreeType, SQLite, zstd and the rest are static archives inside `yugioh_fk`. SDL on the build machine found no libusb, so the Linux SDL
has none (the Windows `SDL3.dll` links libusb; a build machine with `libusb-1.0-dev` would make SDL open the system's libusb at run
time).

Checks, as for Windows (`link-bringup.md` "Making a release"): every `NEEDED` library of the program (read from its ELF dynamic
section, recursively through the shipped ones) is either shipped from the build folder or one of the system libraries above; every
shipped library and every archive and `-l` name of the program's link line (`build.ninja`) has a notices entry; no other file is in
the tree; the content scan (`content_scan.py`) runs on the program, the library, the seed and the debug file, with `--disc` also
against the host-layout tables (`--dump-data` of the build's own program into a temporary folder). 2026-11-18: 0 CONTENT hits; 130
code hits in `yugioh_fk` (14,860 bytes: the decompiled units' own constants, as on Windows).

The RUNPATH: the build links `libz.so.1` through a RUNPATH into its `_deps` folder; `package.py` writes `$ORIGIN/lib` over that string
in the copy (shorter, NUL-filled; no patchelf needed) and compares `readelf -d --dyn-syms -V` before and after (only the RUNPATH line
may change).

**The AppImage** is the same tree plus `AppRun`, `yugioh_fk.desktop` and a placeholder icon (`yugioh_fk.png` and `.DirIcon`, a plain
gold diamond drawn by `package.py`: the project has no artwork, and nothing from the game may ship), built by appimagetool 1.9.1 with
the static type-2 runtime of 2025-11-08 (both pinned by URL and SHA-256 in `package.py`, downloaded into `--tools-dir`, default
`~/.cache/yugioh_fk-release-tools`; appimagetool runs from a copy extracted there, so packaging needs no FUSE). The static runtime
needs no libfuse2 on the player's machine (FUSE 3, or `--appimage-extract-and-run` without FUSE). The image is read-only, so **AppRun
passes `--data-dir "<folder of the .AppImage>/yugioh_fk-data"`** (created at the first start): everything the game writes sits in one
folder next to the file, and replacing the `.AppImage` with a newer one keeps the saves, settings and mods. AppRun passes nothing when
the command line has its own `--data-dir` (a launcher's), when `PORT_DATA_DIR` is set, or when that folder cannot be created or
written (the game then uses its per-user folder, `~/.local/share/Yu-Gi-Oh! The Falsebound Kingdom/`). The tarball needs no such
step: its folder is writable, so the portable mode keeps everything inside it.

**Tests** (2026-11-18, WSL2, Xvfb + lavapipe, `PORT_ALLOW_CPU_ADAPTER=1`, `--mute --windowed`, the disc from `/mnt/f`, HOME and the
XDG folders pointed into the scratch folder; scripts in the decomp checkout's `build/cw/worker_tools/LINUXPKG/`):

* Tarball, unpacked into a fresh folder: `--selftest` 0 failures (2,360 PASS lines); the starter cache was merged from the folder
  (749 rows); the run wrote only `cache/dawn_cache.db`, `cache/pipeline_cache.db` and `user/USA/Card A/` inside the game's folder
  (plus Mesa's own shader cache and D-Bus' session file in HOME, which are not the game's).
* AppImage, through FUSE and with `--appimage-extract-and-run`: `--selftest` 0 failures; the seed came from the mounted image
  (`/tmp/.mount_*`); everything the game wrote went to `yugioh_fk-data/` next to the `.AppImage`; `--print-paths --data-dir <dir>`
  names `<dir>` for every folder. AppRun's argument handling, with a stand-in program: writable folder, own `--data-dir`,
  read-only folder and no `APPIMAGE` all behave as described. `--appimage-extract-and-run` leaves the extracted copy in
  `/tmp/appimage_extracted_<hash>` (the runtime's behaviour).

**glibc baseline.** Built on Ubuntu 26.04 the program needs **glibc 2.43** (`objdump -T`: `acosf`, `asinf`, `atan2f`, `log10f`,
`sinhf`, `coshf`, `acoshf` and `atanhf` bind to their `GLIBC_2.43` versions; next `pidfd_spawnp`/`pidfd_getpid` 2.39 and the C23
`__isoc23_strtol` family 2.38) and **libstdc++ of GCC 15** (`GLIBCXX_3.4.34`). That runs on Ubuntu 26.04 and distributions of the
same age, not on Ubuntu 24.04, Debian 13 or SteamOS (older glibc). Bundling glibc is never an option, and bundling `libstdc++.so.6`
breaks graphics drivers that need a newer one (Mesa's LLVM loads into the process). The way to a lower baseline is to build on an
older system: a container or sysroot of the oldest distribution to support (for example Debian 12 or Ubuntu 22.04, glibc 2.35-2.36,
or the Steam Runtime 3 "sniper" SDK, glibc 2.31) with the same clang 20 tarball (it runs there), so every glibc symbol binds to its
old version, plus `-static-libstdc++ -static-libgcc` with `-Wl,--exclude-libs,libstdc++.a:libgcc.a:libgcc_eh.a` (the program is
linked with `-rdynamic` for the crash reporter; without the exclusion it would offer its copy of libstdc++ to the drivers). Not done
here: the owner's WSL has no container tool and no root without asking; it needs podman or docker, or the older distribution's
`-dev` packages unpacked into a sysroot (libc6-dev, libstdc++-dev and the X11, Wayland and audio headers SDL is built against).

Also found and fixed while packaging (each its own commit): the menu font embedding step was not `VERBATIM`, so on Linux the shell
cut its `-DFILES` list at the first `;` and the build stopped (cmd on Windows does not split there); the manifest self test removed
the whole temp folder (`port_fs_remove_tree` on what `port_fs_temp_dir()` returns: `TMPDIR` or `/tmp`, on Windows `%TEMP%`) at its
end; the flight, menu, mouse and paths self tests fell back to the current folder on Linux (no `TEMP`), now `port_fs_temp_dir()`.

Notes for a release builder: the program carries the absolute source paths of the build (assert messages, `__FILE__`: 36 strings in
the Linux build, 38 in the Windows exe), so build in a neutral path; the version in the file names is the build's own (`git describe`
in `port_version.h`; `--version` overrides).

## Disabled or different on Linux

* The screenshot (`--shot`, F12, autoplay's screenshots, the frame generation shots, the Developer tab's button): `port_screenshot_png`
  is a PrintWindow capture of the window, Windows only; elsewhere it writes nothing and reports failure. The flight recorder's own frames (read back from the GPU) are portable;
  the autoplay command `FLIGHT` saves them from a script (2026-10-31).
* `win_console.c` (attaching to the parent's console) does nothing; stdout and stderr are the terminal's.
* The pinned downloads (R8): since 2026-11-18 (LINUXPKG) `AuroraPin.cmake` also hashes Dawn's and nod's Linux x64 packages
  (`dawn-linux-x86_64.tar.gz`, `libnod-linux-x86_64.tar.gz`: the digests GitHub lists, equal to the files configure downloaded). SDL3
  has no Linux package: Aurora builds it from the `release-3.4.10` source tarball with its own patch steps, unhashed, so configure
  still warns that `sdl3_prebuilt` is not pinned and that the SDL3 provider is `vendor` (pinning it would mean copying Aurora's
  declaration with its patch commands). The pinned Aurora itself is the same everywhere: CMake downloads and extracts it and applies
  the patches in `cmake/aurora-patches/` with `git apply` (`link-bringup.md` "Aurora pin"), so git must be on the PATH, as it is for
  a clone (2026-10-30; ran on Linux 2026-10-31: a fresh configure applied patches 0001 to 0003).

## What was missing to run the game (installed 2026-10-31, "Running the game")

On the build machine (needs `sudo`):

* to make SDL able to open a window: `libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxfixes-dev libxi-dev libxss-dev
  libxtst-dev libxkbcommon-dev libwayland-dev wayland-protocols libdecor-0-dev libegl-dev libgl-dev libdrm-dev libgbm-dev`, sound:
  `libasound2-dev libpulse-dev libpipewire-0.3-dev`, and `libudev-dev libdbus-1-dev` (SDL's Linux build list); then configure without
  `-DSDL_UNIX_CONSOLE_BUILD=ON`;
* to run with no visible window (WSL, CI): `xvfb` (a private X server), then for example
  `env -u WAYLAND_DISPLAY xvfb-run -a -s "-screen 0 1280x960x24" env SDL_VIDEODRIVER=x11 ./yugioh_fk --selftest --mute --windowed
  --card-dir <scratch> --settings <scratch>/yugioh_fk.ini --mods-dir <scratch>/mods --disc <image>`. Check first that `DISPLAY` points
  at the Xvfb server and not at WSLg's `:0`. Vulkan on lavapipe (`mesa-vulkan-drivers`, installed) is then the likely device.
  Since SDL has PulseAudio and Wayland (2026-10-31), an unmuted run on WSL would also find WSLg's PulseAudio server (`PULSE_SERVER`,
  the Windows speakers) and, without `SDL_VIDEODRIVER=x11`, WSLg's Wayland socket in `/run/user/<uid>`: unset `PULSE_SERVER` and point
  `XDG_RUNTIME_DIR` at a private folder too ("Sound and Wayland").

Alternatively Aurora could learn to render without a surface (an offscreen target when SDL's driver is `offscreen`); that is an
Aurora change, not a port one.

## Not verified

* The game on a real Linux desktop (X11 or Wayland), on a real GPU (only lavapipe), with sound on real speakers (the sound went only
  to private null sinks, "Sound and Wayland"), with a real keyboard, mouse or pad (only scripted input), fullscreen and frame rates
  above 30. Wayland ran on a headless Weston only: window decorations (libdecor), scaling and a compositor on a GPU are untried.
* The alternate stack on a stack overflow. (The SIGSEGV path ran on 2026-10-31: Mesa's crash on a worker thread gave a full report
  with the faulting address, "reading", and the stack with Dawn's symbol names.)
* GCC as the compiler (only clang was used; the decomp relies on clang's acceptance of a few CodeWarrior forms).
* Behaviour that depends on `long` being 64 bits on Linux (32 on Windows) outside struct layouts (checked above): the decomp uses
  `s32`/`u32` (`int`); the port's `long` locals are `strtol`/`ftell` results. Nothing found, nothing run.
