# Linux build (release checklist R14)

The PC port builds and runs on Linux x64 with clang and the same Aurora pin as Windows. The parts that need no window give the same
results as the Windows build byte for byte (the archive descriptors, `archive_test`, `--dump-data`, `--verify-disc`, the struct layouts
of the game, HSD and sound headers). The game runs under X11 and Wayland, with SDL's PipeWire, PulseAudio and ALSA backends; the self
test passes apart from the Windows-only checks (the Windows crash reporter, file names that differ only in case, Windows file
locking). `tools/package.py` makes a Linux release as a tarball and an AppImage ("Making a Linux release"). What has not been tried on a
real desktop is under "Not verified".

## Building

Tools: CMake, ninja, clang and clang++ (the clang 20 release tarball from GitHub works; it is the version of the Windows build's
clang-cl), GNU ld and GCC's libstdc++ (lld from the tarball needs `libxml2.so.2`, which recent Ubuntu no longer has), git (the Aurora
patches are applied with `git apply`), Python 3.11 or later for the generators.

```
export PATH=<llvm>/bin:<ninja dir>:$PATH
git clone --recurse-submodules <port repository> src   # on WSL: the Linux file system, not /mnt/c or /mnt/f (several times faster)
python3 src/tools/pcbuild.py --build-dir <build> configure [-DSDL_UNIX_CONSOLE_BUILD=ON]
python3 src/tools/pcbuild.py --build-dir <build> build all -j 4
```

The decomp comes in as the `decomp/` submodule (`git submodule update --init` when the clone was made without
`--recurse-submodules`). `pcbuild.py` on Linux uses `clang`/`clang++` from `PATH` (or `$CC`/`$CXX`) and no MSVC environment. Keep `-j`
at 4 or less on an 8 GB machine. A build folder is about 660 MB; configure downloads Aurora, Dawn, SDL3, nod and the libraries.

Packages SDL needs to open a window and play sound (Debian and Ubuntu names; needs root): `libx11-dev libxext-dev libxrandr-dev
libxcursor-dev libxfixes-dev libxi-dev libxss-dev libxtst-dev libxkbcommon-dev libwayland-dev wayland-protocols libdecor-0-dev
libegl-dev libgl-dev libdrm-dev libgbm-dev`, `libasound2-dev libpulse-dev libpipewire-0.3-dev`, and `libudev-dev libdbus-1-dev` (SDL's
Linux build list); a Vulkan loader and driver at run time (`libvulkan.so.1`; `mesa-vulkan-drivers` for lavapipe). Without the X11 and
Wayland headers, `-DSDL_UNIX_CONSOLE_BUILD=ON` makes a build whose SDL has only its `dummy` and `offscreen` video drivers: it can
never open a window (useful for headless checks, useless for playing).

The executable is static apart from glibc, libstdc++, libgcc and the zlib-ng the build makes (`libz.so.1`, found through the
RUNPATH): Dawn, SDL3, nod and abseil are linked in. Vulkan is loaded at run time.

What is Linux-specific in the port's build:

* `tools/gen_dat_types.py`: the GameCube layout comes from clang's `i686-pc-linux-gnu -malign-double` (8-byte doubles and long longs
  in structs, as the MSVC i686 layout and the PowerPC EABI have) and the host layout from `x86_64-pc-linux-gnu`; no Windows headers
  needed. A stand-in `gnu/stubs-32.h` covers glibc's 32-bit headers when the multilib package is missing.
* `CMakeLists.txt`: the game and port libraries in one rescanned link group (`$<LINK_GROUP:RESCAN,...>`; they call each other both
  ways, and GNU ld reads each archive once, where the MSVC linker rescans), `-rdynamic` for the crash reporter's symbol names,
  `-Wno-c++11-narrowing` for the sound driver and unresolved symbols ignored for `archive_test` (`-no-pie`: in a PIE GNU ld leaves them
  as PLT entries the loader refuses). Only the generated copy of `battle.c` is compiled (with both, GNU ld would take the decomp's
  first and lose the cheats' hooks).
* MSVC-only CRT names map to POSIX ones (`_stricmp`, `_strnicmp`, `strtok_s`). The decomp's `-Wno-implicit-function-declaration` also
  covers port files, so a missing name compiles as an implicit declaration and fails only at the link or where an `int` becomes a pointer.
* The effect modules' work areas must be below 4 GB (`effect_host.c`): Linux maps them with `mmap` at the same fixed addresses
  (`MAP_FIXED_NOREPLACE`).
* **A narrow parameter declared wider.** `snd_play_in_group` passes `0x9000 | index` to `sd_play_a`, which the C header declares with an
  `int` and `sd_group.cpp` defines with a `u8` (as the console code does; the callee keeps the low byte). The Windows x64 ABI leaves the
  narrowing to the callee, as the console does; under System V clang's callee assumes the caller narrowed, so it would read slot
  0x9000 + index and play nothing. The generated `sound_if.c` passes the low byte (`gen_pc_sources.py`). The other functions defined
  with a narrow parameter and declared wider are views limited to the console build (`event.c`'s `asset_load`, `battle.c`'s
  `cam_fx_start`) and `sd_script_run_ok`, whose only caller passes a value that fits.
* `crash_handler_posix.c`: the crash reporter ("Crash reports").

## Running without a visible window (WSL, CI)

Aurora creates a surface only for SDL's `x11` and `wayland` video drivers (`lib/dawn/BackendBinding.cpp`), so a headless run needs a
private X server (`xvfb`) or a headless Wayland compositor, and Mesa's lavapipe (Vulkan on the CPU). Aurora skips CPU adapters unless
`PORT_ALLOW_CPU_ADAPTER=1` (test hook, `port_display.c`: `AuroraConfig.allowCpuAdapter`; off by default, a machine with a real GPU never
needs it; without it Aurora goes on to OpenGL ES on llvmpipe, which crashes in Mesa).

```
env -u WAYLAND_DISPLAY -u DISPLAY xvfb-run -a -n 99 -s "-screen 0 1280x960x24" \
  env SDL_VIDEODRIVER=x11 PORT_ALLOW_CPU_ADAPTER=1 PORT_CACHE_DIR=<scratch>/cache PORT_CRASH_DIR=<scratch>/crash \
  ./yugioh_fk --selftest --mute --windowed --card-dir <scratch>/card --settings <scratch>/yugioh_fk.ini --mods-dir <scratch>/mods \
  --disc <image>
```

Check inside the session that `DISPLAY` is the Xvfb server, not WSLg's `:0`, and put a kill timeout inside the session so that
`xvfb-run` still stops its server. On WSL an unmuted run would also find WSLg's PulseAudio server (`PULSE_SERVER`, the Windows
speakers) and, without `SDL_VIDEODRIVER=x11`, WSLg's Wayland socket in `/run/user/<uid>`: unset `PULSE_SERVER` and point
`XDG_RUNTIME_DIR` at a private folder too ("Sound and Wayland"). On lavapipe the game runs at 30 presents a second at the default
settings, a little less in battles. Screenshots (`--shot`, `SHOT`) are Windows-only; the autoplay command `FLIGHT` with
`--set dev.flight_enabled=true` saves the flight recorder's frames instead (`input.md`).

## Sound and Wayland

`cmake/AuroraPin.cmake` and `cmake/sdl-system-libs.cmake` (`link-bringup.md` "Aurora pin" has the details): pkg-config is turned back on
only in SDL's own directory scope (a file CMake runs at SDL's `project()` call), so SDL finds the system's sound and window libraries,
while Aurora's scope keeps it off and zlib-ng, libpng, FreeType, SQLite, zstd and the others come from their downloads. Aurora's first
`find_package(ZLIB)` is answered by a placeholder in CMake's redirect folder, so the system zlib is never taken. With the packages of
"Building", SDL's configure summary lists the audio drivers `alsa disk dummy pipewire pulseaudio` and the video drivers `dummy kmsdrm
offscreen wayland x11`. Every backend is loaded at run time: the executable's `NEEDED` list is only `libz.so.1`, `libm`, `libstdc++`,
`libgcc_s`, `libc` and the loader, and names `libpulse.so.0`, `libpipewire-0.3.so.0`, `libwayland-client.so.0`, `libdecor-0.so.0`,
`libxkbcommon.so.0`, `libasound.so.2` and `libdbus-1.so.3` only as strings, so a machine without them still starts.

The port's log names the drivers SDL took: `[audio] playback device '...': 48000 Hz, 2 channels (SDL driver pulseaudio)` and
`[gpu] backend Vulkan; SDL video driver wayland; ...`. Without `SDL_AUDIO_DRIVER` SDL tries PipeWire first, then PulseAudio. The line
`[audio] overrun of 'ax' (queue 265 ms, dropped) at 0.24 s of audio` at the start of an unmuted run is expected: the first audio arrives
while the disc loads. With no sound device at all the game runs silent (`[audio] cannot open the playback device ... (running silent)`).

To check sound and Wayland without touching a desktop: an environment without `DISPLAY`, `WAYLAND_DISPLAY`, `PULSE_SERVER` and the
session bus, `XDG_RUNTIME_DIR` a private folder, and private servers on sockets in it:

```
pulseaudio -n --daemonize=no --use-pid-file=no --exit-idle-time=-1 --disable-shm=yes \
  --load="module-native-protocol-unix socket=<rt>/pulse/la.sock auth-anonymous=1" \
  --load="module-null-sink sink_name=la_null rate=48000 channels=2"   # check first: pactl info, one sink, la_null
parecord --device=la_null.monitor --file-format=wav monitor.wav     # the sink's monitor, while the game runs
pipewire & wireplumber &     # a pipewire.conf.d fragment adds a support.null-audio-sink node "la_null"; no pipewire-pulse
pw-record -P stream.capture.sink=true --target la_null monitor.wav
weston --backend=headless --renderer=pixman --socket=la-wayland-1 --width=1280 --height=960 --idle-time=0 --no-config
```

Packages for that: `pulseaudio`, `pulseaudio-utils`, `pipewire`, `pipewire-bin`, `wireplumber`, `weston`. Disable their per-user autostart
units (`systemctl --global disable pulseaudio pipewire wireplumber`) on a machine where another sound server runs (WSLg).

## Crash reports

`crash_handler_posix.c` has the API of `crash_handler.c`: SIGSEGV, SIGBUS, SIGFPE, SIGILL and SIGABRT (so `abort()`) are caught on
an alternate signal stack; the report has the same lines as on Windows (version, time, what, signal with the faulting address and
for SIGSEGV whether it was a read, write or execute, thread, game frame and scene, phase, process and command line, settings,
registers, stack as module+offset, the log ring) and goes to stderr and the crash folder (`crash-reports.md`); `PORT_CRASH_DIR`
overrides. The stack comes from `backtrace()`, the names from `dladdr()` after everything else is written (the executable exports its
functions with `-rdynamic`; static functions print `?`, and `addr2line -f -e yugioh_fk <offset>` names them from the debug info).
`alarm(20)` is the watchdog. `PORT_CRASH_TEST` takes `av`, `null`, `thread`, `abort`, `stack` and `div`. `port_symbol_name`,
`port_stack_addresses` and `port_print_stack` (diagnostics of the display layer and the EFB copy) work through the same calls.

Not ported: the Error Reporting dialog switch (`port_crash_error_mode()` is 0), the CRT invalid-parameter and `/GS` hooks (glibc has
no equivalent), and the self test of the reporter (`port_selftest_crash.c` checks Windows behaviour; it reports nothing on Linux).

## Running a Linux package

There are no Linux release packages yet (the current build's runtime needs, "glibc baseline" below, are too new for most
systems). A package made with `tools/package.py` ("Making a Linux release") needs x86-64, a Vulkan driver, glibc 2.43 and GCC 15's
libstdc++ or later, and comes in two forms with the same contents:

- `yugioh_fk-<version>-linux-x86_64.tar.gz`, a plain folder: unpack it anywhere you can write to and start `./yugioh_fk`.
  Everything the game writes stays inside that folder. Launchers that deploy games from inside a sandbox (Flatpak) can use it
  without extracting an AppImage.
- `yugioh_fk-<version>-x86_64.AppImage`, one file: `chmod +x` it and start it. The image is read-only, so the game keeps what it
  writes in `yugioh_fk-data` next to the `.AppImage` (or in its per-user folder when that folder cannot be written). Without
  FUSE, add `--appimage-extract-and-run`.

Both take `--disc <image>` (otherwise the game asks for the image at the first start and remembers it) and
`--data-dir <folder>`, one folder for everything the game writes (settings, saves, mods, caches, crash reports); a launcher
that passes `--data-dir` to the AppImage replaces `yugioh_fk-data`. For example:

```
./yugioh_fk-<version>-x86_64.AppImage --disc ~/games/gyfea4.rvz --data-dir ~/games/fbk-data
```

## Making a Linux release

Two downloads with the same files: a plain tarball (`yugioh_fk-<version>-linux-x86_64.tar.gz`, for players and for launchers that
deploy games from inside a sandbox such as Flatpak, where extracting an AppImage is awkward) and an AppImage
(`yugioh_fk-<version>-x86_64.AppImage`). Both come from `tools/package.py` on the Linux build (on Linux `--platform linux` is the
default):

```
PORT_DECOMP_DIR=<decomp checkout> python3 tools/package.py --build-dir <build> --out <folder> \
  --dol <decomp>/orig/GYFEA4/sys/main.dol --disc <image> --tar --appimage
```

The tree (`<folder>`, also the tarball's top folder `yugioh_fk-<version>-linux-x86_64/`):

| File | Size | What |
|---|---|---|
| `yugioh_fk` | about 38 MB | the program, debug info moved out (`objcopy --strip-debug`, a `.gnu_debuglink` to `yugioh_fk.debug`), RUNPATH `$ORIGIN/lib` |
| `lib/libz.so.1` | 0.2 MB | zlib-ng (the one shared library the build makes; the real file under its soname, no symlinks) |
| `initial_pipeline_cache.db` | 3 MB | the starter pipeline cache (`pipeline-seed.md`) |
| `THIRD_PARTY_NOTICES.txt` | 0.2 MB | `dist/`, LF line ends; its header and the `In:` lines name the Linux files |
| `README.txt` | 5 KB | `dist/README-linux.txt` |
| `online-connect.md` | 4 KB | from `docs/` |
| `yugioh_fk.debug` | about 70 MB | the debug info (`--no-pdb` leaves it out); tarball only |

The tarball is about 40 MB, the AppImage about 15 MB (zstd squashfs, without `yugioh_fk.debug`).

What the program needs from the system: glibc (`libc.so.6`, `libm.so.6`, `ld-linux-x86-64.so.2`), `libstdc++.so.6` and `libgcc_s.so.1`
(not shipped, see "glibc baseline"); at run time it opens Vulkan (`libvulkan.so.1` and the driver's ICD), and SDL opens the X11,
Wayland, libdecor, PipeWire, PulseAudio, ALSA, udev and D-Bus libraries it finds, all parts of the desktop. Dawn, SDL3, nod, libpng,
FreeType, SQLite, zstd and the rest are static archives inside `yugioh_fk`. Without `libusb-1.0-dev` on the build machine the Linux SDL
has no libusb support (the Windows `SDL3.dll` links libusb; with the package SDL opens the system's libusb at run time).

Checks, as for Windows (`link-bringup.md` "Making a release"): every `NEEDED` library of the program (read from its ELF dynamic
section, recursively through the shipped ones) is either shipped from the build folder or one of the system libraries above; every
shipped library and every archive and `-l` name of the program's link line (`build.ninja`) has a notices entry; no other file is in
the tree; the content scan (`content_scan.py`) runs on the program, the library, the seed and the debug file, with `--disc` also
against the host-layout tables (`--dump-data` of the build's own program into a temporary folder): 0 CONTENT hits, about 130 code hits
(the decompiled units' own constants, as on Windows).

The RUNPATH: the build links `libz.so.1` through a RUNPATH into its `_deps` folder; `package.py` writes `$ORIGIN/lib` over that string
in the copy (shorter, NUL-filled; no patchelf needed) and compares `readelf -d --dyn-syms -V` before and after (only the RUNPATH line
may change).

**The AppImage** is the same tree plus `AppRun`, `yugioh_fk.desktop` and a placeholder icon (`yugioh_fk.png` and `.DirIcon`, a plain
gold diamond drawn by `package.py`: the project has no artwork, and nothing from the game may ship), built by appimagetool 1.9.1 with
the static type-2 runtime of 2025-11-08 (both pinned by URL and SHA-256 in `package.py`, downloaded into `--tools-dir`, default
`~/.cache/yugioh_fk-release-tools`; appimagetool runs from a copy extracted there, so packaging needs no FUSE). The static runtime
needs no libfuse2 on the player's machine (FUSE 3, or `--appimage-extract-and-run` without FUSE, which leaves the extracted copy in
`/tmp/appimage_extracted_<hash>`). The image is read-only, so **AppRun passes `--data-dir "<folder of the .AppImage>/yugioh_fk-data"`**
(created at the first start): everything the game writes sits in one folder next to the file, and replacing the `.AppImage` with a
newer one keeps the saves, settings and mods. AppRun passes nothing when the command line has its own `--data-dir` (a launcher's), when
`PORT_DATA_DIR` is set, or when that folder cannot be created or written (the game then uses its per-user folder,
`~/.local/share/Yu-Gi-Oh! The Falsebound Kingdom/`). The tarball needs no such step: its folder is writable, so the portable mode keeps
everything inside it.

To test a package: unpack the tarball into a fresh folder (or run the AppImage, through FUSE and with `--appimage-extract-and-run`),
with HOME and the XDG folders pointed into a scratch folder, and run `--selftest` (0 failures; the starter cache must be merged from the
folder or the mounted image) and a short run; everything the game writes must land inside the game's folder (or `yugioh_fk-data/`
next to the AppImage), apart from Mesa's own shader cache and D-Bus' session file in HOME. `--print-paths --data-dir <dir>` names
`<dir>` for every folder.

**glibc baseline.** Built on Ubuntu 26.04 the program needs **glibc 2.43** (`objdump -T`: `acosf`, `asinf`, `atan2f`, `log10f`,
`sinhf`, `coshf`, `acoshf` and `atanhf` bind to their `GLIBC_2.43` versions; next `pidfd_spawnp`/`pidfd_getpid` 2.39 and the C23
`__isoc23_strtol` family 2.38) and **libstdc++ of GCC 15** (`GLIBCXX_3.4.34`). That runs on Ubuntu 26.04 and distributions of the
same age, not on Ubuntu 24.04, Debian 13 or SteamOS (older glibc). Bundling glibc is never an option, and bundling `libstdc++.so.6`
breaks graphics drivers that need a newer one (Mesa's LLVM loads into the process). The way to a lower baseline is to build on an
older system: a container or sysroot of the oldest distribution to support (for example Debian 12 or Ubuntu 22.04, glibc 2.35-2.36,
or the Steam Runtime 3 "sniper" SDK, glibc 2.31) with the same clang 20 tarball (it runs there), so every glibc symbol binds to its
old version, plus `-static-libstdc++ -static-libgcc` with `-Wl,--exclude-libs,libstdc++.a:libgcc.a:libgcc_eh.a` (the program is
linked with `-rdynamic` for the crash reporter; without the exclusion it would offer its copy of libstdc++ to the drivers). This needs
podman or docker, or the older distribution's `-dev` packages unpacked into a sysroot (libc6-dev, libstdc++-dev and the X11, Wayland
and audio headers SDL is built against); it has not been done yet.

Notes for a release builder: the program carries the absolute source paths of the build (assert messages, `__FILE__`), so build in a
neutral path; the version in the file names is the build's own (`git describe` in `port_version.h`; `--version` overrides). Every
self test uses `port_fs_temp_dir()` (`TMPDIR` or `/tmp`) for its scratch files.

## Disabled or different on Linux

* The screenshot (`--shot`, F12, autoplay's screenshots, the frame generation shots, the Developer tab's button): `port_screenshot_png`
  is a PrintWindow capture of the window, Windows only; elsewhere it writes nothing and reports failure. The flight recorder's own
  frames (read back from the GPU) are portable; the autoplay command `FLIGHT` saves them from a script.
* `win_console.c` (attaching to the parent's console) does nothing; stdout and stderr are the terminal's.
* The pinned downloads (R8): `AuroraPin.cmake` also hashes Dawn's and nod's Linux x64 packages (`dawn-linux-x86_64.tar.gz`,
  `libnod-linux-x86_64.tar.gz`). SDL3 has no Linux package: Aurora builds it from the `release-3.4.10` source tarball with its own patch
  steps, unhashed, so configure warns that `sdl3_prebuilt` is not pinned and that the SDL3 provider is `vendor` (pinning it would mean
  copying Aurora's declaration with its patch commands). The pinned Aurora itself is the same everywhere: CMake downloads and extracts it
  and applies the patches in `cmake/aurora-patches/` with `git apply` (`link-bringup.md` "Aurora pin"), so git must be on the PATH.
* Aurora could learn to render without a surface (an offscreen target when SDL's driver is `offscreen`); that would be an Aurora
  change.

## Not verified

* The game on a real Linux desktop (X11 or Wayland), on a real GPU (only lavapipe), with sound on real speakers (only private null
  sinks), with a real keyboard, mouse or pad (only scripted input), fullscreen and frame rates above 30. Wayland ran on a headless
  Weston only: window decorations (libdecor), scaling and a compositor on a GPU are untried.
* The alternate stack on a stack overflow (the SIGSEGV path has produced full reports).
* GCC as the compiler (only clang was used; the decomp relies on clang's acceptance of a few CodeWarrior forms).
* Behaviour that depends on `long` being 64 bits on Linux (32 on Windows) outside struct layouts: the decomp uses `s32`/`u32` (`int`);
  the port's `long` locals are `strtol`/`ftell` results. Nothing found, nothing run.
