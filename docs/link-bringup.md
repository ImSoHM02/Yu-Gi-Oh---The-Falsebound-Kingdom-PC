# Link bring-up (x64, clang-cl, Aurora)

State: `yugioh_fk.exe` links on x64 once region A's `.data` (`map_stage_nodes`, `map_radar_blink`) is defined in C by the
decomp. It has never been started; nothing past the link is verified. The runtime tasks (main loop, DVD/video/pad
host replacements, effect-loader stub, audio) come next.

## Build

From a plain shell at the repo root (nothing is installed; `tools/vcenv.py` captures the MSVC environment):

```
python tools/pcbuild.py configure          # Aurora at the pinned commit (below); --aurora <checkout> for Aurora work
python tools/pcbuild.py build yugioh_fk
python tools/pcbuild.py census          # exit status 1 while something is missing
```

The build directory defaults to `%LOCALAPPDATA%/Temp/ps/fbk64` (short on purpose, see spike section 2); override with
`--build-dir` or `PORT_BUILD_DIR`. Aurora is downloaded at the pinned commit ("Aurora pin" below) and not modified.
The build reads no game file (since 2026-10-29, release blocker R1): there is no `PORT_DOL` and no `--dol` any more (`pcbuild.py`
still accepts `--dol` and ignores it). Every game table, the text bank, the font and the event scripts are read from the disc image
at start (`dol-data.md`).

## Aurora pin (release blocker R8, 2026-10-29)

`cmake/AuroraPin.cmake` names the Aurora commit the port builds against, `77997d4591df5196bd81e5cc758a430864111988`
(encounter/aurora `main` of 2026-10-02, "Allow null output pointers in CARDProbeEx (#261)"). Configured without `PORT_AURORA_DIR`, the
build downloads GitHub's archive of that commit into `<build>/_deps/aurora-src` and checks its SHA-256. The checkout every build used
before (`build/port-eval/aurora` in the main checkout: remote `https://github.com/encounter/aurora.git`, a shallow clone at that
commit, `origin/main` the same, no local change, no untracked file) is byte for byte the archive (line endings aside).

**Patches (2026-10-30, lane AURLINES).** Fixes the port needs before upstream has them are patch files in `cmake/aurora-patches/`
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
| `0001-gx-lines.patch` | GX lines grow along x or y only (taller than wide: left and right; otherwise up and down), the line texture offset goes on S at the right or lower side; points take their T offset on the lower row; the half-aspect bit halves a wide line's vertical growth (`lighting.md` "Mission 1 against the console" item 3; release checklist D6) | issue text and PR diff ready for the owner (`<scratch>/review/files/aurlines/upstream.md`), not filed yet |
| `0002-gx-pixel-center.patch` | GX's pixel centre: the console samples a pixel at 7/12 of its width and height, WebGPU at 1/2; every vertex moves 1/12 of a render pixel up and left after the line and point expansion, as Dolphin's `pixel_center_correction` does (`lighting.md` "Pixel centres against the console"; release checklist D8) | issue text and PR diff ready for the owner (`<scratch>/review/files/pixcenter/upstream.md`), not filed yet |
| `0003-pipeline-progress-stats.patch` | two counters at the end of `AuroraStats`, both since start: `finishedPipelines` (queued pipelines whose compile finished, one per queue entry; with `queuedPipelines` a burst's "N of M") and `skippedDraws` (draws skipped because their pipeline was not compiled yet); for the "Preparing shaders N / M" message (`pipeline-seed.md`, "The shader message") and the `PORT_FRAME_TIMES` columns | issue text and PR diff ready for the owner (`<scratch>/review/files/shadermsg/upstream.md`), not filed yet |
| `0004-gfx-growing-frame-buffers.patch` | the per-frame vertex, uniform, index and storage buffers grow between frames (up to 64, 64, 32 and 64 MiB) instead of `abort()` when a frame passes one; a GX draw checks for room first and is left out whole when it does not fit (that frame only); `aurora_reserve_frame_buffers` lets the host ask for room before a heavy scene; `AuroraStats` gets `droppedDraws`, `frameBufferGrowths` and the four sizes (`props.md`, "The budget"; lane HEAVYPROPS) | not filed (the patch header explains the bug: 2 MiB of indices is about 20 copies of a large scenery piece) |
| `0005-gfx-frame-pipeline-wait.patch` | `aurora_set_pipeline_wait(ms)`: before a render pass is handed to the render thread, wait (up to `ms` per frame in all) for the pipelines its draws asked for instead of skipping their draws; default 0, the port sets 500 (`pipeline-seed.md`, "Waiting for a frame's pipelines"; lane HEAVYPROPS) | not filed |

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

**SDL's system libraries and zlib (2026-10-31, lane LINUXAUDIO).** Two exceptions keep that search narrow instead of global:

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

Checked 2026-10-31: on Windows (`<scratch>/review4` against `<scratch>/fbk`) the exe's link line is identical, `package.py` ships the same
11 files, `SDL3.dll`, `webgpu_dawn.dll`, `nod.dll`, `dxcompiler.dll` and `dxil.dll` are byte-identical and `zlib1.dll`/`libpng16.dll`
differ only by the PDB path of their build folder; no configure warning. On Linux SDL's summary went from `Audio drivers: alsa disk
dummy` / `Video drivers: dummy offscreen x11` to `alsa disk dummy pipewire pulseaudio` / `dummy kmsdrm offscreen wayland x11`, and the
executable needs no new shared library (`libz.so.1` is now the build's zlib-ng; `linux.md` "Sound and Wayland"). On Linux the
two warnings about SDL remain: Aurora builds SDL from an unhashed source archive there (`linux.md`, "Disabled or different").

`-DPORT_AURORA_DIR=<checkout>` (or `pcbuild.py --aurora <checkout>`, `PORT_AURORA_DIR`) still builds against a local checkout, for Aurora
work; both CMake and `pcbuild.py` warn when its HEAD is not the pin or it has local changes. `pcbuild.py --aurora ""` clears a checkout
an existing build folder remembers.

**Bumping the pin:** set `PORT_AURORA_COMMIT` and `PORT_AURORA_SHA256` (download
`https://github.com/encounter/aurora/archive/<commit>.tar.gz` and hash it); compare the new commit's
`cmake/AuroraDependencyVersions.cmake` and `extern/CMakeLists.txt` with the old ones and update `PORT_PIN_*_VERSION` and the four
hashes (GitHub shows each release asset's sha256; or hash the file FetchContent downloaded into `_deps/<name>-subbuild`); drop the
patches upstream now has and rebase the others (configure fails on one that no longer applies); configure a fresh build folder (no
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
   (every release carries it, owner's decision 2026-10-29; `--no-pdb` leaves it out), the DLLs the exe loads (from its import table,
   plus `dxcompiler.dll` and `dxil.dll`, which Dawn loads at run time: below), `initial_pipeline_cache.db` (the starter pipeline cache
the build makes from `data/pipeline_seed.txt`, `pipeline-seed.md`), the notices, the players'
   readme (`dist/README.txt`) and `online-connect.md` (from `docs/`, with Windows line ends: the online hosting help the Host
   panel's UPnP failure line names; since 2026-11-02, lane OV4X) and nothing else, then fails on a DLL import that is neither shipped nor Windows or the Visual C++
   runtime, on a shipped DLL or a library of the exe's link line (`build.ninja`) without a notices entry, and on any game content the
   content scan (`dol-data.md`) finds; `--disc` also scans for the tables in host layout (written by `--dump-data` into a temporary folder
   that is deleted). The scan needs the disc's `main.dol` (`--dol`, default `decomp/orig/GYFEA4/sys/main.dol` of the checkout).
5. Run the packaged folder once (a copy, so the release folder stays as packaged) and its self test.

The release needs the Visual C++ Redistributable (x64) on the player's PC (`MSVCP140.dll`, `MSVCP140_ATOMIC_WAIT.dll`,
`VCRUNTIME140.dll`, `VCRUNTIME140_1.dll`; the readme says so) and is not signed. `yugioh_fk.pdb` (43 MB, 11 MB zipped) is in it:
with it next to the exe a crash report carries function names and source lines (`crash-reports.md`); without it only `module+offset`,
which the PDB of the same build turns into names later. The package of 2026-10-29: 11 files, 92.2 MB, 32.0 MB zipped.

### The shader compiler DLLs (tested 2026-10-29)

`dxcompiler.dll` (20.2 MB) and `dxil.dll` (1.5 MB) stay in the release: **without them the default D3D12 backend does not start.**
Aurora asks Dawn for the `use_dxc` toggle on Windows (`lib/webgpu/gpu.cpp`). With the two DLLs Dawn keeps it and compiles HLSL with DXC.
Without them Dawn does not fall back to FXC: it refuses the D3D12 device (`Device request failed: DynamicLib.Open: dxil.dll Windows
Error: 126`), and Aurora quietly moves on to Vulkan. FXC (`d3dcompiler_47.dll`, part of Windows) is used only by the D3D11 backend.
Using FXC on D3D12 would mean patching Aurora's toggle list, which was not done.

How the compiler was identified: the line `[gpu] backend ...; HLSL compiler: ...` that the program prints at start
(`port_gpu_info.cpp`, from `dawn::native::GetTogglesUsed` on Aurora's device: `use_dxc` is listed only when Dawn really uses DXC), and
the modules loaded in the process 25 s after start (DXC package: `dxcompiler.dll`, `dxil.dll`, `d3d12.dll`; without the DLLs: `d3d12.dll`,
`vulkan-1.dll`; `--gpu-backend d3d11`: `d3dcompiler_47.dll`). The package of 2026-10-29 with the DLLs: D3D12 and DXC.

The comparison (same build, `PORT_SEED=15`, a 1280x960 window, 30 fps, the title's battle demo for 2,950 frames: the title,
the night castle arena, the blue flame attack; the mission 1 map by the autoplay driver). The shader cache was started empty with
`PORT_CACHE_DIR`, and the frame times were written by `PORT_FRAME_TIMES` (both are test hooks: `port_card.c`, `port_loop.c`):

| | D3D12 + DXC (package) | without the DLLs: Vulkan | `--gpu-backend d3d11`: FXC |
|---|---|---|---|
| self test | 1,663 PASS, 0 failures | 1,663 PASS, 0 failures | not run |
| pictures against D3D12 (11 demo frames, 2 map frames) | the same run twice: identical; empty cache against a warm one: identical | demo: 69 to 2,530 pixels of 1,228,800 differ by 1 level of 255; map: about 4,900 pixels, at most 6 levels | demo: up to 137,000 pixels by at most 4 levels; the title frame with PUSH START has 240 pixels that differ by up to 134 |
| empty cache: frames with pipelines still compiling (Aurora skips those draws) | 90 (max 18 waiting) | 73 (max 18) | 183 (max 24) |
| empty cache: CPU time per frame, mean / 99th percentile / max | 2.88 / 10.2 / 26.9 ms | 2.53 / 8.2 / 29.8 ms | 2.54 / 8.4 / 24.5 ms |
| warm cache: the same | 2.91 / 10.0 / 31.3 ms | 2.53 / 8.7 / 14.7 ms | 2.50 / 8.3 / 17.9 ms |
| frames longer than 50 ms (any cache) | 57 | 56 | 56 |

No backend stutters in frame time: frames longer than 50 ms are the game's own two-frame waits (loads, scene changes), the same count
in every run. An empty cache shows instead as draws that Aurora skips until their pipeline is compiled: 3.0 s of such frames with DXC,
2.4 s on Vulkan, 6.1 s with FXC. The Vulkan backend runs from a package without the two DLLs (the demo, the map and the self test
above). The mission 1 map was reached by the autoplay driver; there, the same backend twice differs too (the map's animation at the
moment of an unpaced screenshot), so only pairs taken in the same state were compared.

## Targets (`CMakeLists.txt`)

| Target | Contents |
|---|---|
| `decomp_game` | `decomp/src/game/*.c` without `card_tables.c` (data only: read from the disc, `dol-data.md`), `decomp/src/sysdolphin/baselib/*.c`, generated `math.c`/`debug.c`/`battle.c`/`map.c`/`card_data.c` (`gen_pc_sources.py`; `card_data.c` without its mission tables) |
| `decomp_sound` | `decomp/src/sound/*.cpp`, each compiled through a generated wrapper that puts the file in `extern "C"` (CodeWarrior does not mangle variables; clang-cl does, and `sd_init.cpp` defines `sd_event_scripts`/`sd_str_header` outside its `extern "C"` blocks) |
| `port_sdk` | `sdk_os.c`, `sdk_vi.c`, `sdk_gx.c`, `audio_stubs.c`, `snd_ax.cpp`, `snd_host.cpp`: SDK symbols Aurora declares but does not define (the last two are the silent host audio) |
| `port_glue` | `compat.c`, `hsd_glue.c` (`HSD_JObjSetupMatrix`, `HSD_Synth_804D6018`) |
| `yugioh_fk` | `pc_main.c` (Aurora init, then `game_main_original`) plus everything above and Aurora (now including `aurora::thp`) |

## Stubs and shims

Status: **real** = does what the SDK does; **minimal** = keeps the bookkeeping, `TODO(port-runtime)` in the file says
what the game expects; **silent** = no effect.

| File | Symbols | Status |
|---|---|---|
| `sdk_os.c` | `OSReport`, `OSVReport`, `OSPanic` | real (stdout / stderr + abort) |
| | `OSDisableInterrupts`, `OSEnableInterrupts`, `OSRestoreInterrupts` | real (state flag, returns previous) |
| | `OSGetSoundMode`, `OSSetSoundMode`, `OSGetResetSwitchState` | real (stored value; switch always off) |
| | `OSCreateThread`, `OSSuspendThread`, `OSResumeThread`, `OSGetCurrentThread`, `OSCancelThread` | minimal: bookkeeping only, no thread ever runs (`dvd_file.c` loader, `thp.c` decoder) |
| | `OSResetSystem` | minimal: `exit(0)` |
| | `OSLink` (returns FALSE), `OSUnlink` | minimal: the effect loader stub must keep real modules away from them |
| `sdk_vi.c` | `VIGetRetraceCount`, `VISet{Pre,Post}RetraceCallback`, `port_vi_retrace()` | real (virtual retrace: a counter and the two callbacks) |
| | `VIWaitForRetrace` | real since the boot task: sleeps to the next 1/60 s boundary of the host clock, then delivers one retrace |
| | `VISetNextFrameBuffer`, `VISetBlack`, `VIGetNextField` | silent (field 0) |
| `sdk_gx.c` | `GXSetCopyClamp`, `GXSetMisc`, `GXWaitDrawDone` | silent |
| | `GXInitFogAdjTable` | silent: zeroes the table |
| `audio_stubs.c` | `AIInit`, `AIRegisterDMACallback`, `AIInitDMA`, `AIStartDMA`, `AIGetDMAStartAddr`, `AISetStreamPlayState`, `AISetStreamVolLeft/Right`, `ARGetBaseAddress` | silent (values kept, nothing plays; `ARGetBaseAddress` is real, 0x4000) |
| | `AXFXReverbStdInit`, `AXFXReverbStdCallback` | silent |
| `snd_ax.cpp` | `AXInit`, `AXQuit`, `AXSetMode`, `AXRegisterCallback`, `AXRegisterAuxACallback`, `AXAcquireVoice`, `AXFreeVoice`, `AXSetVoice{Priority,State,Type,Mix,Ve,VeDelta,Loop,LoopAddr,EndAddr,AdpcmLoop}` | real since the audio task: voice pool and DSP-side voice state without mixing, AX frames from the virtual retrace (`sound-host.md`) |
| `snd_host.cpp` | `port_ARStartDMA`, `port_ARQPostRequest` (the `ARStartDMA` / `ARQPostRequest` macros of the `dolphin/ar.h` shim), `port_snd_DVDReadAsyncPrio` (the sound units' `DVDReadAsyncPrio`) | real: copies and reads at once, completions at the next AX frame, headers converted to host byte order |
| `hsd_glue.c` | `HSD_Synth_804D6018` | zero-initialised definition |

Header shims added: `decomp/include/dolphin/ar.h` (pulls in Aurora's `arq.h`; `ARStartDMA` and `ARQPostRequest` become the
port's own functions with `uintptr_t` addresses and a deferred ARQ callback), `include/port_vi.h`, `include/port_audio.h`,
`include/port_snd_vpb.h`; the prelude now pre-includes the C++ standard headers for the sound driver
(its header wraps the SDK includes in `extern "C"` and `#define wchar_t`).

The decomp's `snprintf` conflict from the spike no longer exists (the units call the C library's), and
`HSD_JObjSetupMatrix`, `CARDFormatAsync`, `GXWaitDrawDone`, `GXInitFogAdjTable` and `VIPadFrameBufferWidth` were
already handled by `hsd_glue.c` and `decomp/include/dolphin/{card,gx,vi}.h`.

## Game data from the DOL

Until 2026-10-29 `tools/extract_dol_data.py` and `tools/dol_data.toml` wrote the tables the decomp declares but does not define
(`text_msg_index`, `text_bank`, `font_image`, `evt_offsets`, `evt_commands`) into a generated `dol_data_gen.c` from the build machine's
`main.dol`. Both are gone: the program reads those tables, and every other game table, from the disc image's `main.dol` at start
(`port_dol_data.c`, `port_events.c`, `dol-data.md`), so the executable carries no game content. `font_image` is a 4-byte token in
`asset_host.c`; `text_host.c` and `port_events.c` define the writable copies the game reads.

## Things the runtime tasks must know

* **Pointers through 32-bit parameters** (rule 2) that the build accepts but that break at run time on x64:
  `thp.c` passes `(u32)p->dma[...]` to `AIInitDMA` and reads the buffer back as `AIGetDMAStartAddr() + 0x80000000`
  (the movie task). The sound driver's `ARStartDMA` and `ARQPostRequest` calls carry `uintptr_t` through the port's
  macros (`decomp/include/dolphin/ar.h`), so those are fixed.
* 12 implicit declarations remain in decomp code (`battle.c`: `game_pad_get_stick`, `game_pad_query`, `evt_start_id`,
  `cmenu_load_ranking_pictures`, `fog_set_simple`; `map.c`: `evt_start_id`, `evt_talk`, `evt_portrait_selected`, `evt_window_busy`,
  `battle_intro_draw`). All return at most 32 bits, so they are harmless on x64 today, but they break rule 1.
* The thread stubs never run the DVD loader; `dvd_host.c` (boot task, `boot-bringup.md`) serves its queue from the
  main loop instead. The movie decode thread (`thp.c`) and the effect loader are covered there too.
* Aurora is configured with `AURORA_ENABLE_THP=ON` now (`thp.c` calls `THPInit`, `THPVideoDecode`,
  `THPAudioDecode`).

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
should use the macros (the compiled object shows a `divw` there: `build/cw/worker_tools/effect_modules/run12/divscan.py`).

## Not verified

The executable was never started. The link was verified with the two region A symbols defined by a scratch object
(and with the real `map.c` from main compiled by hand), not with the merged tree. Aurora's AR/ARQ
implementation, THP, the generated wrappers' behaviour under C++ exceptions, and every `TODO(port-runtime)` item
are untested.
