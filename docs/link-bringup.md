# Building, the Aurora pin and making a release (x64, clang-cl, Aurora)

How to build the PC executable, how the Aurora dependency is pinned and patched, how to make a release folder, and the build's targets.
Linux: `linux.md`.

## Build

From a plain shell at the repo root (nothing is installed; `tools/vcenv.py` captures the MSVC environment):

```
python tools/pcbuild.py configure          # Aurora at the pinned commit (below); --aurora <checkout> for Aurora work
python tools/pcbuild.py build yugioh_fk
```

The build directory defaults to `%LOCALAPPDATA%/fbk-build` (short on purpose: Aurora's dependencies overflow `MAX_PATH` below a long path); override with
`--build-dir` or `PORT_BUILD_DIR`. Aurora is downloaded at the pinned commit and patched ("Aurora pin" below).
`--decomp <dir>` (or `PORT_DECOMP_DIR`) names the decomp checkout to build from (default: the `decomp/` submodule).
The build reads no game file (release checklist R1; `pcbuild.py` accepts `--dol` and ignores it): every game table, the text bank, the
font and the event scripts are read from the disc image at start (`dol-data.md`).

## Aurora pin (release checklist R8)

`cmake/AuroraPin.cmake` names the Aurora commit the port builds against, `77997d4591df5196bd81e5cc758a430864111988`
(encounter/aurora `main` of 2026-10-02, "Allow null output pointers in CARDProbeEx (#261)"). Configured without `PORT_AURORA_DIR`, the
build downloads GitHub's archive of that commit into `<build>/_deps/aurora-src` and checks its SHA-256.

**Patches.** Fixes the port needs before upstream has them are patch files in `cmake/aurora-patches/`
(`NNNN-name.patch`, `git diff` format with `a/` and `b/` paths from Aurora's root, a free-text header saying what and why and where the
upstream report is). `port_fetch_pinned_aurora()` (`AuroraPin.cmake`) replaces the FetchContent download of Aurora: it downloads the
archive once to `<build>/_deps/aurora-<commit>.tar.gz`, checks its SHA-256, extracts it to `<build>/_deps/aurora-src` with fresh file
times, applies every patch in name order with `git apply` (any platform's git; `GIT_CEILING_DIRECTORIES` keeps it from treating a
repository around the build folder as its own) and writes a stamp, `_deps/aurora-src/.port-aurora-pin`, with the commit, the archive
hash and every patch's SHA-256, last. Each configure compares that stamp with the patch files: when a patch was added, changed or
removed (or the pin bumped, or an earlier extraction was interrupted) the tree is deleted and extracted again, so a build never keeps
an old or missing patch, and everything compiled from the tree is rebuilt. The patch files are configure dependencies, so `cmake --build`
re-runs configure after an edit. A patch that does not apply stops configure with git's message. With `PORT_AURORA_DIR` (a checkout
for Aurora work) nothing is applied or changed there: configure reports for each patch whether the checkout has it (`git apply
--check --reverse`), lacks it (a warning with the command that applies it) or differs from the pin at that place (a warning).

| Patch | What | Upstream |
|---|---|---|
| `0001-gx-lines.patch` | GX lines grow along x or y only (taller than wide: left and right; otherwise up and down), the line texture offset goes on S at the right or lower side; points take their T offset on the lower row; the half-aspect bit halves a wide line's vertical growth (`lighting.md` "Mission 1 against the console" item 3; release checklist D6) | not filed yet |
| `0002-gx-pixel-center.patch` | GX's pixel centre: the console samples a pixel at 7/12 of its width and height, WebGPU at 1/2; every vertex moves 1/12 of a render pixel up and left after the line and point expansion, as Dolphin's `pixel_center_correction` does (`lighting.md` "Pixel centres against the console"; release checklist D8) | not filed yet |
| `0003-pipeline-progress-stats.patch` | two counters at the end of `AuroraStats`, both since start: `finishedPipelines` (queued pipelines whose compile finished, one per queue entry; with `queuedPipelines` a burst's "N of M") and `skippedDraws` (draws skipped because their pipeline was not compiled yet); for the "Preparing shaders N / M" message (`pipeline-seed.md`, "The shader message") and the `PORT_FRAME_TIMES` columns | not filed yet |
| `0004-gfx-growing-frame-buffers.patch` | the per-frame vertex, uniform, index and storage buffers grow between frames (up to 64, 64, 32 and 64 MiB) instead of `abort()` when a frame passes one; a GX draw checks for room first and is left out whole when it does not fit (that frame only); `aurora_reserve_frame_buffers` lets the host ask for room before a heavy scene; `AuroraStats` gets `droppedDraws`, `frameBufferGrowths` and the four sizes (`props.md`, "The budget") | not filed (the patch header explains the bug: 2 MiB of indices is about 20 copies of a large scenery piece) |
| `0005-gfx-frame-pipeline-wait.patch` | `aurora_set_pipeline_wait(ms)`: before a render pass is handed to the render thread, wait (up to `ms` per frame in all) for the pipelines its draws asked for instead of skipping their draws; default 0, the port sets 500 (`pipeline-seed.md`, "Waiting for a frame's pipelines") | not filed |

A patch leaves the pin when upstream has the fix and the pin is bumped past it (delete the file; the stamp makes every build folder
extract a clean tree).

Aurora's own CMake pins its other dependencies, but four downloads carry no hash: the prebuilt Dawn (`v20260807.225922`), SDL3
(`3.4.10`, encounter/sdl3-build) and nod (`v2.0.0-alpha.12`) packages and abseil (`20240722.0`). `port_pin_aurora_downloads()`
declares those four first, with Aurora's URL and a `URL_HASH` (FetchContent keeps the first declaration of a name), so they are checked
without touching Aurora. xxHash, fmt, zlib-ng, libpng, FreeType, Dear ImGui, SQLite, zstd and Tracy have hashes in Aurora already.
Aurora prefers an installed copy (find_package, pkg-config) over its download for most of them; the port switches that search off
(`CMAKE_DISABLE_FIND_PACKAGE_<name>` for absl, xxHash, fmt, PNG, Freetype, SQLite3, zstd, Tracy, BZip2 and PkgConfig), and
`port_check_aurora_downloads()` warns at configure time when any of them did not come from a pinned download, or when Aurora asks for
other Dawn/SDL3/nod versions than the pin.

**SDL's system libraries and zlib.** Two exceptions keep that search narrow instead of global:

* *pkg-config inside SDL only.* Where Aurora builds SDL from source (Linux; Windows uses the pinned package), SDL finds PulseAudio,
  PipeWire, Wayland, libdecor, xkbcommon, libdrm/gbm and D-Bus through pkg-config and loads them at run time (`*_SHARED`, `dlopen`).
  `port_pin_aurora_downloads()` sets `CMAKE_PROJECT_SDL3_INCLUDE_BEFORE` to `cmake/sdl-system-libs.cmake`, which CMake runs at
  SDL's own `project(SDL3)` call, in SDL's directory scope; it sets `CMAKE_DISABLE_FIND_PACKAGE_PkgConfig` back to false there only.
  The variable is a directory-scope one, so Aurora's `extern/` scope, where the pkg-config fallbacks for zlib, libpng, FreeType, SQLite
  and zstd live, still has it on, and those stay the downloads. (FreeType includes `FindPkgConfig` directly; it only asks for
  `bzip2.pc` metadata, and BZip2 itself stays disabled.)
* *zlib.* libpng and FreeType find Aurora's zlib-ng with `find_package(ZLIB)` through the config file Aurora writes into CMake's
  redirect folder (`CMAKE_FIND_PACKAGE_REDIRECTS_DIR`, searched before any Find module), so ZLIB cannot simply be disabled. Aurora's
  own `find_package(ZLIB)` comes before that file exists and took an installed zlib (Linux's `zlib1g-dev`; on Windows a vcpkg or
  MSYS copy would do the same). `port_pin_aurora_downloads()` writes a placeholder `ZLIBConfig.cmake` there first (`ZLIB_FOUND`, no
  target): Aurora's lookup finds no `ZLIB::ZLIB`, its pkg-config step is off, so it fetches zlib-ng and overwrites the file with its
  own redirect. A fresh configure and a configure in place both end with Aurora's file. If a later Aurora stopped falling through, the
  missing `zlib` download would show in `port_check_aurora_downloads()`'s warning.

On Linux SDL then finds the PipeWire, PulseAudio and Wayland drivers (`linux.md` "Sound and Wayland"), and the executable needs no
new shared library (`libz.so.1` is the build's zlib-ng). On Linux two warnings about SDL remain: Aurora builds SDL from an unhashed
source archive there (`linux.md`, "Disabled or different").

`-DPORT_AURORA_DIR=<checkout>` (or `pcbuild.py --aurora <checkout>`, `PORT_AURORA_DIR`) builds against a local checkout, for Aurora
work; both CMake and `pcbuild.py` warn when its HEAD is not the pin or it has local changes. `pcbuild.py --aurora ""` clears a checkout
an existing build folder remembers.

**Bumping the pin:** set `PORT_AURORA_COMMIT` and `PORT_AURORA_SHA256` (download
`https://github.com/encounter/aurora/archive/<commit>.tar.gz` and hash it); compare the new commit's
`cmake/AuroraDependencyVersions.cmake` and `extern/CMakeLists.txt` with the old ones and update `PORT_PIN_*_VERSION` and the four
hashes (GitHub shows each release asset's sha256; or hash the file FetchContent downloaded into `_deps/<name>-subbuild`); drop the
patches upstream has and rebase the others (configure fails on one that no longer applies); configure a fresh build folder (no
warnings), rebuild, run the self test; then regenerate the notices (`gen_notices.py`, below) with the new versions and the starter
pipeline cache (`python tools/make_pipeline_seed.py --exe <build>/yugioh_fk.exe --work <scratch>`, about an hour;
`pipeline-seed.md`): its rows are Aurora's pipeline configuration bytes, so a new `GXPipelineConfigVersion` or layout makes the old one
useless (Aurora skips it; `pipeline_seed.py` refuses a database that does not fit its layout, update the layout there first). The
port's own Aurora patches change only shader generation (`lib/gx/shader.cpp`), not the configuration, so a patch alone needs no
new seed.

## Making a release

1. Configure a fresh build folder `<build>` (a short path: MAX_PATH) without `PORT_AURORA_DIR`: `python tools/pcbuild.py --build-dir <build> configure`,
   then `python tools/pcbuild.py --build-dir <build> build yugioh_fk`. Configure must print no `port:` warning.
2. Self test of that build (`yugioh_fk.exe --selftest --windowed --mute --card-dir <scratch> --disc <image>`): 0 failures.
3. If a dependency changed: `python tools/gen_notices.py --deps <build>/_deps` rewrites `dist/THIRD_PARTY_NOTICES.txt`
   (texts from `_deps` and from upstream at the pinned commits; the versions are written in the script, keep them in step with the pin).
   Review the diff and commit it.
4. `python tools/package.py --build-dir <build> --out <folder> --disc <image> --zip`. It copies the exe, `yugioh_fk.pdb`
   (every release carries it; `--no-pdb` leaves it out), the DLLs the exe loads (from its import table,
   plus `dxcompiler.dll` and `dxil.dll`, which Dawn loads at run time: below), `initial_pipeline_cache.db` (the starter pipeline cache
the build makes from `data/pipeline_seed.txt`, `pipeline-seed.md`), the notices, the players'
   readme (`dist/README.txt`) and `online-connect.md` (from `docs/`, with Windows line ends: the online hosting help the Host
   panel's UPnP failure line names) and nothing else, then fails on a DLL import that is neither shipped nor Windows or the Visual C++
   runtime, on a shipped DLL or a library of the exe's link line (`build.ninja`) without a notices entry, and on any game content the
   content scan (`dol-data.md`) finds; `--disc` also scans for the tables in host layout (written by `--dump-data` into a temporary folder
   that is deleted). The scan needs the disc's `main.dol` (`--dol`, default `decomp/orig/GYFEA4/sys/main.dol` of the checkout).
5. Run the packaged folder once (a copy, so the release folder stays as packaged) and its self test.

The release needs the Visual C++ Redistributable (x64) on the player's PC (`MSVCP140.dll`, `MSVCP140_ATOMIC_WAIT.dll`,
`VCRUNTIME140.dll`, `VCRUNTIME140_1.dll`; the readme says so) and is not signed. `yugioh_fk.pdb` (43 MB, 11 MB zipped) is in it:
with it next to the exe a crash report carries function names and source lines (`crash-reports.md`); without it only `module+offset`,
which the PDB of the same build turns into names later. A package is about 11 files, 90 MB, 32 MB zipped.

### The shader compiler DLLs

`dxcompiler.dll` (20.2 MB) and `dxil.dll` (1.5 MB) stay in the release: **without them the default D3D12 backend does not start.**
Aurora asks Dawn for the `use_dxc` toggle on Windows (`lib/webgpu/gpu.cpp`). With the two DLLs Dawn keeps it and compiles HLSL with DXC.
Without them Dawn does not fall back to FXC: it refuses the D3D12 device (`Device request failed: DynamicLib.Open: dxil.dll Windows
Error: 126`), and Aurora quietly moves on to Vulkan. FXC (`d3dcompiler_47.dll`, part of Windows) is used only by the D3D11 backend.
Using FXC on D3D12 would mean patching Aurora's toggle list.

The program prints `[gpu] backend ...; HLSL compiler: ...` at start (`port_gpu_info.cpp`, from `dawn::native::GetTogglesUsed` on
Aurora's device: `use_dxc` is listed only when Dawn really uses DXC). The three backends draw nearly the same pictures (Vulkan and D3D11
differ from D3D12 by a few levels in some pixels) and have no frame-time stutter; on an empty shader cache D3D11 with FXC needs about
twice as long as the others before every pipeline is compiled (`known-issues.md`).

## Targets (`CMakeLists.txt`)

| Target | Contents |
|---|---|
| `decomp_game` | `decomp/src/game/*.c` without `card_tables.c` (data only: read from the disc, `dol-data.md`), `decomp/src/sysdolphin/baselib/*.c`, generated `math.c`/`debug.c`/`battle.c`/`map.c`/`card_data.c` (`gen_pc_sources.py`; `card_data.c` without its mission tables) |
| `decomp_sound` | `decomp/src/sound/*.cpp`, each compiled through a generated wrapper that puts the file in `extern "C"` (CodeWarrior does not mangle variables; clang-cl does, and `sd_init.cpp` defines `sd_event_scripts`/`sd_str_header` outside its `extern "C"` blocks) |
| `port_sdk`, `port_glue`, `port_runtime` and the other `port_*` libraries | the SDK functions Aurora does not define (`sdk_os.c`, `sdk_vi.c`, `sdk_gx.c`, `sdk_padclamp.c`), the audio interface and AX (`snd_ai.cpp`, `snd_ax.cpp`, `snd_mix.cpp`, `audio_out.cpp`, `audio_stubs.c`; `audio.md`, `sound-host.md`), the sound driver's DVD and ARAM (`snd_host.cpp`), the DVD loader (`dvd_host.c`), the effect loader (`effect_module_host.c`, `effects.md`), HSD glue (`compat.c`, `hsd_glue.c`, `decomp_shims.c`) |
| `yugioh_fk` | `pc_main.c` (Aurora init, then the game's main loop) plus everything above and Aurora (with `aurora::thp`, `AURORA_ENABLE_THP=ON`) |

Header shims: `decomp/include/dolphin/ar.h` (pulls in Aurora's `arq.h`; `ARStartDMA` and `ARQPostRequest` become the port's own
functions with `uintptr_t` addresses and a deferred ARQ callback) and `include/dolphin/gx.h` (the GX redirects of `display.md`,
`lighting.md`, `frame-rate.md`); the prelude pre-includes the C++ standard headers for the sound driver (its header wraps the SDK
includes in `extern "C"` and `#define wchar_t`).

## Integer division by a value that can be 0

The console's `divw`/`divwu` do not trap on a zero divisor (quotient 0, or -1 for a negative signed dividend; the remainder is then the
dividend); x64 `idiv`/`div` trap, which would crash the PC build where the original silently carries on. The decomp writes every game-code,
sound-driver and HSD division whose divisor is not provably non-zero through `GAME_DIV`/`GAME_MOD`/`GAME_DIVU`/`GAME_MODU`
(`decomp/include/game/gdiv.h`; the effect library's `FX_DIV`/`FX_MOD` in `decomp/include/effect/lib/fxdiv.h` use the same helpers). They are the plain
operators on CodeWarrior and the console's results under `TARGET_PC`, so the port needs nothing special: no shim, no `-fsanitize` switch.
The list of sites with their verdicts (guarded in the original, proven non-zero, or wrapped) is `decomp/docs/game-engine.md` 7.1, "Division sites".
`port_selftest_div.c` checks the four macros and `FX_DIV`/`FX_MOD` against `divw`'s definition over a grid with 0, -1 and the extremes;
`port_selftest_snd.cpp` calls the sound driver's random range with a zero divisor. The SDK and MSL objects (48 `divw`/`divwu`) are not covered:
the port replaces the SDK layer with Aurora, and the MSL ones divide by constants from tables. New decomp code that divides by a variable
should use the macros (the compiled object shows a `divw` there).
