# Yu-Gi-Oh! The Falsebound Kingdom: native PC port

A native PC version of Yu-Gi-Oh! The Falsebound Kingdom (GameCube, USA), built from its decompilation. The game's own code is
compiled for 64-bit Windows and Linux; the GameCube SDK is replaced by [Aurora](https://github.com/encounter/aurora), which draws
through Direct3D 12 or Vulkan. There is no emulator in it, and nothing from the game in it: it runs from your own disc image.

How the game works (systems, file formats, quirks and bugs) is written up on the project's website: <https://snorl.ax/fbk/>.

## Features

- Higher resolutions and widescreen, with the HUD anchored to the screen edges.
- Uncapped frame rates over the original 30 Hz game logic.
- Keyboard and gamepad, every button remappable (mouse experimental).
- An in-game settings menu (F1).
- Data mods: new monsters, missions, stages, arenas and props among them.
- Online versus.

## What you need

- Your own copy of the USA disc (`GYFEA4`) as an image (ISO/GCM, RVZ, WIA, GCZ, CISO, NKit or TGC). The game reads every table,
  the text, the font and the cut-scenes from it at start and refuses other regions. Nothing from the game is in this repository
  or in a release.
- Windows 10 or 11, 64-bit.
- A graphics card with Direct3D 12 or Vulkan.
- The Microsoft Visual C++ Redistributable (x64); most PCs already have it. If the game says `VCRUNTIME140.dll` or
  `MSVCP140.dll` is missing, install it from Microsoft: <https://aka.ms/vs/17/release/vc_redist.x64.exe>.

## Download and play

Releases are on the [Releases page](https://github.com/ImSoHM02/Yu-Gi-Oh---The-Falsebound-Kingdom-PC/releases). The first one is a
Windows pre-release.

1. Unzip it anywhere you can write to.
2. Start `yugioh_fk.exe`.
3. Pick your disc image in the file dialog; the game remembers it.

F1 opens the settings menu. The zip's `README.txt` has the keyboard layout, where the game keeps its files and what to do after a
crash.

Linux release packages come later; on Linux the game builds from source today ([docs/linux.md](docs/linux.md)).

## Source

The decompilation is its own repository, [falsebound](https://github.com/ImSoHM02/falsebound), included here as a git
submodule at `decomp/`, pinned to a commit. This repository holds only the port: the host replacements of the platform units,
the main loop, rendering glue, input, audio, the settings menu and the mod loader. To get it:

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
(ignored here) and the same build adds it (the toolkit also has its own releases):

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

- `docs/`: the port's design and features (start with `docs/testing.md` and `docs/link-bringup.md`), modding
  (`docs/modding-guide.md`, `docs/mods.md`), Linux (`docs/linux.md`) and known issues (`docs/known-issues.md`).
- `decomp/docs/game-engine.md`: how the game itself works (engine, systems, data, file formats), in the decomp's repository.
  The project's website explains it for readers: <https://snorl.ax/fbk/>.
- `CONTRIBUTING.md`: the rules for changes to this repository.

## Use of AI

This project was made with heavy use of AI: most of the code, the tools and the docs were written by Claude (Anthropic) working as
coding agents under the maintainer's direction, and the maintainer decides, reviews and tests. Changes are checked by the
program's built-in self test (`--selftest`, "Checking a build" above); underneath, the decompiled game code is the decomp's, whose
build is byte-identical to the original; and the maintainer plays the game and reviews every port change before it is merged.

## Credits

`CREDITS.md` lists the work this port builds on; `dist/THIRD_PARTY_NOTICES.txt` (written by `tools/gen_notices.py`) has the
licence texts of the libraries a release links and ships. The decompiled game code is credited in `decomp/CREDITS.md`.

## Licence

No licence has been chosen yet: all rights reserved. The credits for imported code, libraries and community research are in CREDITS.md.
