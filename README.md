# Yu-Gi-Oh! The Falsebound Kingdom: native PC port

A native PC version of Yu-Gi-Oh! The Falsebound Kingdom (GameCube, USA, `GYFEA4`), built from its decompilation. The game's own
code is compiled for 64-bit Windows and Linux; the GameCube SDK is replaced by [Aurora](https://github.com/encounter/aurora), which
draws through Direct3D 12 or Vulkan (Dawn). There is no emulator in it. Features: higher resolutions, widescreen with an
anchored HUD, uncapped frame rates over the original 30 Hz game logic, keyboard and gamepad (mouse experimental), an in-game
settings menu, and data mods (new monsters, missions, stages, arenas and props among them).

The decompilation is its own repository, [falsebound](https://github.com/ImSoHM02/falsebound), included here as a git
submodule at `decomp/`, pinned to a commit. This repository holds only the port: the host replacements of the platform units,
the main loop, rendering glue, input, audio, the settings menu and the mod loader.

## You need your own disc

Nothing from the game is in this repository or in a build. You supply your own copy of the USA disc (`GYFEA4`) as an image
(ISO/GCM, RVZ, WIA, GCZ, CISO, NKit or TGC). The game reads every table, the text, the font and the cut-scenes from it at start
and refuses other regions. Put images in `game/` if you like; that folder is ignored.

## Playing a release

Windows releases are a zip of a folder: unpack it and start `yugioh_fk.exe` (its `README.txt` has the rest).

Linux releases (x86-64, a Vulkan driver; the current build needs glibc 2.43 and GCC 15's libstdc++ or later,
`docs/linux.md` "Making a Linux release") come in two forms with the same contents:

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

## Getting the source

```
git clone --recurse-submodules https://github.com/ImSoHM02/Yu-Gi-Oh---The-Falsebound-Kingdom-PC.git
```

In a clone made without `--recurse-submodules`, run `git submodule update --init`. When this repository moves its `decomp` pin,
`git submodule update` brings your checkout along. To build against another decomp checkout (for example one you are matching in), configure with `--decomp <dir>` or set
`PORT_DECOMP_DIR`.

### The toolkit (optional)

The Falsebound Kingdom Toolkit (`fk_toolkit`, the viewer, extractor and mod editor, with the command-line tools `fk_isotool`,
`fk_stage`, `fk_script`, `fk_data` and `fk_event`) is its own repository,
[Yu-Gi-Oh---The-Falsebound-Kingdom-Toolkit](https://github.com/ImSoHM02/Yu-Gi-Oh---The-Falsebound-Kingdom-Toolkit). Clone it into `toolkit/`
(ignored here) and the same build adds it:

```
git clone https://github.com/ImSoHM02/Yu-Gi-Oh---The-Falsebound-Kingdom-Toolkit.git toolkit
```

## Building

The build downloads Aurora at the commit pinned in `cmake/AuroraPin.cmake`, checks its hash and applies the patches in
`cmake/aurora-patches/`; nothing is installed system-wide.

### Windows

Needs Visual Studio 2022 or later with the C++ workload and its clang-cl (the "C++ Clang tools for Windows" component), CMake 3.25
or later, Ninja, Python 3.11 or later and git on `PATH`. From a plain shell at the repository root:

```
python tools/pcbuild.py --build-dir <build dir> configure
python tools/pcbuild.py --build-dir <build dir> build
```

`pcbuild.py` captures the MSVC environment itself (`tools/vcenv.py`). Keep the build directory path short (Aurora's dependencies
overflow `MAX_PATH` below a long one). `build yugioh_fk` builds only the game. The program is `<build dir>/yugioh_fk.exe`;
`tools/package.py` makes a release folder (`docs/link-bringup.md`, "Making a release").

### Linux

Needs clang and clang++ (20 or later), CMake, Ninja, Python 3.11 or later, git, and the X11/Wayland, ALSA/PulseAudio
development headers SDL3 uses. The same script, with `clang`/`clang++` from `PATH` (or `$CC`/`$CXX`):

```
python3 tools/pcbuild.py --build-dir ~/fbk-linux/build configure
python3 tools/pcbuild.py --build-dir ~/fbk-linux/build build all -j 4
```

`docs/linux.md` has the details.

### Checking a build

`yugioh_fk --selftest --windowed --mute --card-dir <scratch dir> --disc <image>` runs the built-in checks and must report
0 failures.

## Where the game keeps its files

Everything the game writes stays in its own folder: `yugioh_fk.ini` (the settings), `mods/`, `user/` (the memory card and the
controller mappings), `cache/` (shader caches), `crash/` and `replays/`. Deleting the folder removes the game. When the folder cannot
be written (an install under Program Files), these go to the per-user folder instead (`%APPDATA%\Yu-Gi-Oh! The Falsebound Kingdom\`,
`~/.local/share/Yu-Gi-Oh! The Falsebound Kingdom/`). `--data-dir <dir>` keeps them in another folder; `--print-paths` lists them
(`docs/disc.md`, "Where the port's own files go").

## Command line

None of these is needed for a normal run; `yugioh_fk --help` lists every option, including the test and developer ones.

| Option | What it does |
|---|---|
| `--disc <image>` | the disc image (else `YUGIOH_DISC`, the remembered image, then a file dialog) |
| `--fullscreen`, `--windowed` | borderless fullscreen or a window |
| `--data-dir <dir>` | keep everything the game writes in this folder (created if missing; also `PORT_DATA_DIR`) |
| `--settings <file>` | the settings file |
| `--mods-dir <dir>` | the mods folder |
| `--card-dir <dir>` | the memory card folder (saves) |
| `--cache-dir <dir>` | the shader cache folder (also `PORT_CACHE_DIR`) |
| `--no-mods` | run without mods |
| `--mute` | no sound |
| `--gpu-backend auto\|d3d12\|vulkan\|d3d11` | the graphics API tried first |
| `--set key=value` | any setting of `yugioh_fk.ini`, for this run only |
| `--print-paths` | print every folder and file the game would use, then exit (creates nothing) |
| `--version`, `--help` | print the version or every option, then exit |

`--settings`, `--mods-dir`, `--card-dir` and `--cache-dir` win over `--data-dir` for their part.

## Documentation

- `docs/`: the port's design and features (start with `docs/testing.md`, `docs/link-bringup.md` and
  `docs/release-checklist.md`), modding (`docs/modding-guide.md`, `docs/mods.md`) and known issues (`docs/known-issues.md`).
- `decomp/docs/game-engine.md`: how the game itself works (engine, systems, data, file formats), in the decomp's repository.
- `CONTRIBUTING.md`: the rules for changes to this repository.

## Licence

No licence has been chosen yet: all rights reserved. The credits for imported code, libraries and community research are in CREDITS.md.

## Credits and licences

`CREDITS.md` lists the work this port builds on; `dist/THIRD_PARTY_NOTICES.txt` (written by `tools/gen_notices.py`) has the
licence texts of the libraries a release links and ships. The decompiled game code is credited in `decomp/CREDITS.md`.
