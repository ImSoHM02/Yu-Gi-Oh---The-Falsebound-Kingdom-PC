# Link bring-up (x64, clang-cl, Aurora)

State: `yugioh_fk.exe` links on x64 once region A's `.data` (`map_stage_nodes`, `map_radar_blink`) is defined in C by the
decomp. It has never been started; nothing past the link is verified. The runtime tasks (main loop, DVD/video/pad
host replacements, effect-loader stub, audio) come next.

## Build

From a plain shell at the repo root (nothing is installed; `tools/vcenv.py` captures the MSVC environment):

```
python port/tools/pcbuild.py configure          # Aurora at the pinned commit (below); --aurora <checkout> for Aurora work
python port/tools/pcbuild.py build yugioh_fk
python port/tools/pcbuild.py census          # exit status 1 while something is missing
```

The build directory defaults to `%LOCALAPPDATA%/Temp/ps/fbk64` (short on purpose, see spike section 2); override with
`--build-dir` or `PORT_BUILD_DIR`. Aurora is downloaded at the pinned commit ("Aurora pin" below) and not modified.
The build reads no game file (since 2026-10-29, release blocker R1): there is no `PORT_DOL` and no `--dol` any more (`pcbuild.py`
still accepts `--dol` and ignores it). Every game table, the text bank, the font and the event scripts are read from the disc image
at start (`dol-data.md`).

## Aurora pin (release blocker R8, 2026-10-29)

`port/cmake/AuroraPin.cmake` names the Aurora commit the port builds against, `77997d4591df5196bd81e5cc758a430864111988`
(encounter/aurora `main` of 2026-10-02, "Allow null output pointers in CARDProbeEx (#261)"). Configured without `PORT_AURORA_DIR`, the
build downloads GitHub's archive of that commit into `<build>/_deps/aurora-src` and checks its SHA-256. The checkout every build used
before (`build/port-eval/aurora` in the main checkout: remote `https://github.com/encounter/aurora.git`, a shallow clone at that
commit, `origin/main` the same, no local change, no untracked file) is byte for byte the archive (line endings aside), so the pin needs
no patches.

Aurora's own CMake pins its other dependencies, but four downloads carry no hash: the prebuilt Dawn (`v20260807.225922`), SDL3
(`3.4.10`, encounter/sdl3-build) and nod (`v2.0.0-alpha.12`) packages and abseil (`20240722.0`). `port_pin_aurora_downloads()`
declares those four first, with Aurora's URL and a `URL_HASH` (FetchContent keeps the first declaration of a name), so they are checked
without touching Aurora. xxHash, fmt, zlib-ng, libpng, FreeType, Dear ImGui, SQLite, zstd and Tracy have hashes in Aurora already.
Aurora prefers an installed copy (find_package, pkg-config) over its download for most of them; the port switches that search off
(`CMAKE_DISABLE_FIND_PACKAGE_<name>` for absl, xxHash, fmt, PNG, Freetype, SQLite3, zstd, Tracy, BZip2 and PkgConfig; ZLIB stays
searchable because libpng finds the fetched zlib-ng that way), and `port_check_aurora_downloads()` warns at configure time when any of
them did not come from a pinned download, or when Aurora asks for other Dawn/SDL3/nod versions than the pin.

`-DPORT_AURORA_DIR=<checkout>` (or `pcbuild.py --aurora <checkout>`, `PORT_AURORA_DIR`) still builds against a local checkout, for Aurora
work; both CMake and `pcbuild.py` warn when its HEAD is not the pin or it has local changes. `pcbuild.py --aurora ""` clears a checkout
an existing build folder remembers.

**Bumping the pin:** set `PORT_AURORA_COMMIT` and `PORT_AURORA_SHA256` (download
`https://github.com/encounter/aurora/archive/<commit>.tar.gz` and hash it); compare the new commit's
`cmake/AuroraDependencyVersions.cmake` and `extern/CMakeLists.txt` with the old ones and update `PORT_PIN_*_VERSION` and the four
hashes (GitHub shows each release asset's sha256; or hash the file FetchContent downloaded into `_deps/<name>-subbuild`); configure a
fresh build folder (no warnings), rebuild, run the self test; then regenerate the notices (`gen_notices.py`, below) with the new versions.

## Making a release

1. Configure a fresh build folder `<build>` (a short path: MAX_PATH) without `PORT_AURORA_DIR`: `python port/tools/pcbuild.py --build-dir <build> configure`,
   then `python port/tools/pcbuild.py --build-dir <build> build yugioh_fk`. Configure must print no `port:` warning.
2. Self test of that build (`yugioh_fk.exe --selftest --windowed --mute --card-dir <scratch> --disc <image>`): 0 failures.
3. If a dependency changed: `python port/tools/gen_notices.py --deps <build>/_deps` rewrites `port/dist/THIRD_PARTY_NOTICES.txt`
   (texts from `_deps` and from upstream at the pinned commits; the versions are written in the script, keep them in step with the pin).
   Review the diff and commit it.
4. `python port/tools/package.py --build-dir <build> --out <folder> --disc <image> --zip [--pdb]`. It copies the exe, the DLLs it
   loads (from its import table, plus `dxcompiler.dll` and `dxil.dll`, which Dawn loads at run time), the notices and the players'
   readme (`port/dist/README.txt`) and nothing else, then fails on a DLL import that is neither shipped nor Windows or the Visual C++
   runtime, on a shipped DLL or a library of the exe's link line (`build.ninja`) without a notices entry, and on any game content the
   content scan (`dol-data.md`) finds; `--disc` also scans for the tables in host layout (written by `--dump-data` into a temporary folder
   that is deleted). The scan needs the disc's `main.dol` (`--dol`, default `orig/GYFEA4/sys/main.dol` of the checkout).
5. Run the packaged folder once (a copy, so the release folder stays as packaged) and its self test.

The release needs the Visual C++ Redistributable (x64) on the player's PC (`MSVCP140.dll`, `MSVCP140_ATOMIC_WAIT.dll`,
`VCRUNTIME140.dll`, `VCRUNTIME140_1.dll`; the readme says so) and is not signed. `yugioh_fk.pdb` (43 MB, 11 MB zipped) is optional:
with it next to the exe a crash report carries function names and source lines (`crash-reports.md`); without it only `module+offset`,
which the PDB of the same build (keep it) turns into names later.

## Targets (`port/CMakeLists.txt`)

| Target | Contents |
|---|---|
| `decomp_game` | `src/game/*.c` without `card_tables.c` (data only: read from the disc, `dol-data.md`), `src/sysdolphin/baselib/*.c`, generated `math.c`/`debug.c`/`battle.c`/`map.c`/`card_data.c` (`gen_pc_sources.py`; `card_data.c` without its mission tables) |
| `decomp_sound` | `src/sound/*.cpp`, each compiled through a generated wrapper that puts the file in `extern "C"` (CodeWarrior does not mangle variables; clang-cl does, and `sd_init.cpp` defines `sd_event_scripts`/`sd_str_header` outside its `extern "C"` blocks) |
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

Header shims added: `include/dolphin/ar.h` (pulls in Aurora's `arq.h`; `ARStartDMA` and `ARQPostRequest` become the
port's own functions with `uintptr_t` addresses and a deferred ARQ callback), `include/port_vi.h`, `include/port_audio.h`,
`include/port_snd_vpb.h`; the prelude now pre-includes the C++ standard headers for the sound driver
(its header wraps the SDK includes in `extern "C"` and `#define wchar_t`).

The decomp's `snprintf` conflict from the spike no longer exists (the units call the C library's), and
`HSD_JObjSetupMatrix`, `CARDFormatAsync`, `GXWaitDrawDone`, `GXInitFogAdjTable` and `VIPadFrameBufferWidth` were
already handled by `hsd_glue.c` and `include/dolphin/{card,gx,vi}.h`.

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
  macros (`include/dolphin/ar.h`), so those are fixed.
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
(`include/game/gdiv.h`; the effect library's `FX_DIV`/`FX_MOD` in `include/effect/lib/fxdiv.h` use the same helpers). They are the plain
operators on CodeWarrior and the console's results under `TARGET_PC`, so the port needs nothing special: no shim, no `-fsanitize` switch.
The list of sites with their verdicts (guarded in the original, proven non-zero, or wrapped) is `docs/game-engine.md` 7.1, "Division sites".
`port_selftest_div.c` checks the four macros and `FX_DIV`/`FX_MOD` against `divw`'s definition over a grid with 0, -1 and the extremes;
`port_selftest_snd.cpp` calls the sound driver's random range with a zero divisor. The SDK and MSL objects (48 `divw`/`divwu`) are not covered:
the port replaces the SDK layer with Aurora, and the MSL ones divide by constants from tables. New decomp code that divides by a variable
should use the macros (the compiled object shows a `divw` there: `build/cw/worker_tools/effect_modules/run12/divscan.py`).

## Not verified

The executable was never started. The link was verified with the two region A symbols defined by a scratch object
(and with the real `map.c` from main compiled by hand), not with the merged tree. Aurora's AR/ARQ
implementation, THP, the generated wrappers' behaviour under C++ exceptions, and every `TODO(port-runtime)` item
are untested.
