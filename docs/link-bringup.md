# Link bring-up (x64, clang-cl, Aurora)

State: `yugioh_fk.exe` links on x64 once region A's `.data` (`lbl_80181540`, `lbl_801821C0`) is defined in C by the
decomp. It has never been started; nothing past the link is verified. The runtime tasks (main loop, DVD/video/pad
host replacements, effect-loader stub, audio) come next.

## Build

From a plain shell at the repo root (nothing is installed; `tools/vcenv.py` captures the MSVC environment):

```
python port/tools/pcbuild.py --aurora <aurora checkout> --dol <orig/GYFEA4/sys/main.dol> configure
python port/tools/pcbuild.py build yugioh_fk
python port/tools/pcbuild.py census          # exit status 1 while something is missing
```

The build directory defaults to `%LOCALAPPDATA%/Temp/ps/fbk64` (short on purpose, see spike section 2); override with
`--build-dir` or `PORT_BUILD_DIR`. Aurora is used where it is (`build/port-eval/aurora`, 77997d4) and not modified.
`--dol` is only read by `tools/extract_dol_data.py` at build time (default `<repo>/orig/GYFEA4/sys/main.dol`, SHA-1
checked first). With a worktree that has no `orig/`, pass the main checkout's DOL.

## Targets (`port/CMakeLists.txt`)

| Target | Contents |
|---|---|
| `decomp_game` | `src/game/*.c`, `src/sysdolphin/baselib/*.c`, generated `math.c`/`debug.c` (`gen_pc_sources.py`) |
| `decomp_sound` | `src/sound/*.cpp`, each compiled through a generated wrapper that puts the file in `extern "C"` (CodeWarrior does not mangle variables; clang-cl does, and `unit_800E25F4.cpp` defines `lbl_8018E118`/`lbl_801D15A0` outside its `extern "C"` blocks) |
| `port_sdk` | `sdk_os.c`, `sdk_vi.c`, `sdk_gx.c`, `audio_stubs.c`: SDK symbols Aurora declares but does not define |
| `port_dol_data` | generated `dol_data_gen.c` (text bank, event scripts), `EXCLUDE_FROM_ALL`, pulled in by the exe |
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
| `audio_stubs.c` | `AIInit`, `AIRegisterDMACallback`, `AIInitDMA`, `AIStartDMA`, `AIGetDMAStartAddr`, `AISetStreamPlayState`, `AISetStreamVolLeft/Right` | silent (values kept, nothing plays) |
| | `ARGetBaseAddress` | real (0x4000) |
| | `ARStartDMA` | silent: its main-memory argument arrives truncated to 32 bits |
| | `AXInit`, `AXQuit`, `AXSetMode`, `AXRegisterCallback`, `AXRegisterAuxACallback`, `AXSetVoice{Priority,State,Mix,Ve,VeDelta,Loop,LoopAddr,EndAddr,AdpcmLoop}` | silent |
| | `AXAcquireVoice` | silent: always NULL (no voices) |
| | `AXFXReverbStdInit`, `AXFXReverbStdCallback` | silent |
| `hsd_glue.c` | `HSD_Synth_804D6018` | zero-initialised definition |

Header shims added: `include/dolphin/ar.h` (pulls in Aurora's `arq.h`, adapts the ARQ callback to Aurora's
`uintptr_t` form), `include/port_vi.h`; the prelude now pre-includes the C++ standard headers for the sound driver
(its header wraps the SDK includes in `extern "C"` and `#define wchar_t`).

The decomp's `snprintf` conflict from the spike no longer exists (the units call the C library's), and
`HSD_JObjSetupMatrix`, `CARDFormatAsync`, `GXWaitDrawDone`, `GXInitFogAdjTable` and `VIPadFrameBufferWidth` were
already handled by `hsd_glue.c` and `include/dolphin/{card,gx,vi}.h`.

## Game data from the DOL

`tools/extract_dol_data.py` + `tools/dol_data.toml` (table-driven: address and size from `symbols.txt`, element type
from the `extern` declaration it is checked against, one byte swap per element at build time). Output goes to the
build directory and is never committed. Currently: `lbl_800ECAA0` (u32), `lbl_800F157C` (u16), `lbl_80148EBC` (u8, the whole 0x10084-byte font TPL via the `size` key of `dol_data.toml`, converted at registration by `asset_host.c`, `tpl-textures.md`),
`lbl_8017AF80` (u16), `lbl_8017AFE8` (u8, the event script bytes the player reads one by one). Tests:
`python port/tools/test_extract_dol_data.py`.

## Things the runtime tasks must know

* **Pointers through 32-bit parameters** (rule 2) that the build accepts but that break at run time on x64:
  `thp.c` passes `(u32)p->dma[...]` to `AIInitDMA` and reads the buffer back as `AIGetDMAStartAddr() + 0x80000000`;
  `unit_800E25F4.cpp` passes `(u32)(lbl_801D1700 + 0x40040)` to `ARStartDMA`; `unit_800E16C0.cpp` (lines 240 and
  319) passes `(u32)(lbl_801D1700 + ...)` as the `source` of `ARQPostRequest`, whose parameter is `uintptr_t` in
  Aurora. The audio backend task has to change these call sites or replace the code around them.
* 12 implicit declarations remain in decomp code (`effect.c`: `fn_80092B08`, `fn_80092C84`, `fn_800D378C`,
  `fn_800C23A4`, `fn_800A4F18`; `unit_800060C8.c`: `fn_800D378C`, `fn_800D00D8`, `fn_800CFFBC`, `fn_800CFFE8`,
  `fn_800AED60`). All return at most 32 bits, so they are harmless on x64 today, but they break rule 1.
* The thread stubs never run the DVD loader; `dvd_host.c` (boot task, `boot-bringup.md`) serves its queue from the
  main loop instead. The movie decode thread (`thp.c`) and the effect loader are covered there too.
* Aurora is configured with `AURORA_ENABLE_THP=ON` now (`thp.c` calls `THPInit`, `THPVideoDecode`,
  `THPAudioDecode`).

## Not verified

The executable was never started. The link was verified with the two region A symbols defined by a scratch object
(and with the real `unit_800060C8.c` from main compiled by hand), not with the merged tree. Aurora's AR/ARQ
implementation, THP, the generated wrappers' behaviour under C++ exceptions, and every `TODO(port-runtime)` item
are untested.
