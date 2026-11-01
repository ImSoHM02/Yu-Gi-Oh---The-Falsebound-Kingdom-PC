# Early port spike report (2026-10-05)

Branch `worktree-agent-aa22e97e7a0517ab6`, base `24bba51`. Everything is under `port/`; no decomp file was edited. The run was cut short by the usage limit: parts marked **UNFINISHED** or **UNVERIFIED** below were not completed.

## 1. Summary of decisions (for approval)

| # | Question | Recommendation | Evidence |
|---|---|---|---|
| a | 32-bit exe or 64-bit | **64-bit.** Archive structs are rebuilt in host layout at load time by a type-description converter. Keep the 32-bit in-place mode working as a fallback, it uses the same descriptors. | Section 4: all 601 model archives convert and load through the unmodified HSD loaders on both widths. Dawn has no 32-bit Windows prebuilt, Aurora's 32-bit path is not turn-key. |
| b | Endianness | **Typed byte-swap at load time**, descriptors taken from the DAT_* annotations the HSD headers already carry. Blobs the GPU or a stream parser reads stay in the original buffer. Accessors rejected. | Section 4: 0 model mismatches over 601 archives. Aurora consumes big-endian textures, display lists and (flagged) vertex arrays itself; keyframe streams are byte-order independent. |
| c | REL effect modules | **Separate workstream, decide after sampling.** 233 modules, 4.17 MB of PPC code, 120 DOL imports (all direct calls). Static link of translated or decompiled C; an interpreter is the alternative. | Section 6. |
| d | Other boot blockers | Section 7: SDK gaps (threads, VI, AI/AX), implicit declarations, DOL data tables, main loop, GXSetArray size, `.data` tables, save format. | Sections 3 and 5. |

## 2. Toolchain (this machine)

* Windows 10 Pro. Visual Studio 2026 Community (MSVC 14.51 with x86, x64, ARM64 targets, bundled clang and clang-cl 20.1.8, Windows SDK 10.0.26100) and VS Build Tools 2019. CMake 3.30 and Ninja 1.12.1 on PATH (mingw64 distribution, its clang 18 targets mingw, not used). Git 2.52, Python 3.12. No Rust needed (Aurora downloads prebuilt Dawn, SDL3 and nod).
* **Nothing was installed system-wide.** `tools/vcenv.py` captures the MSVC environment from `vcvarsall.bat`, so builds run from a plain shell.
* Aurora (`encounter/aurora`, MIT; SDL3, Dawn/WebGPU, nod, kabufuda CARD, imgui). Builds on x64 with clang-cl in about 2 minutes (390 targets) after the downloads; `examples/simple.exe` starts and keeps its window open (GPU init worked; log output was not captured). The exe needs the DLLs next to it: call `aurora_copy_runtime_dlls(<target>)`.
* **Long paths:** the worktree path plus abseil/Dawn object names exceeds MAX_PATH (error `C1083: Cannot open compiler generated file`). Use a short build directory (`C:\Users\...\Temp\ps\p64` was used). The main checkout path is shorter but still long.
* Dawn prebuilt packages exist for windows amd64/arm64, linux, macOS, iOS, Android only. **32-bit Windows:** Aurora's auto resolver picks the amd64 packages and fails (`find_package(Dawn)` / `SDL3` "(64bit)"). With `-DAURORA_DAWN_PROVIDER=vendor -DAURORA_SDL3_PROVIDER=vendor` configure succeeds (about 6 minutes of downloads), and the Dawn build started (270 of 1637 targets compiled without error when stopped). **UNFINISHED:** whether Dawn, Aurora and the example link as 32-bit was not established. Melee's own CMake preset named `native` is "32-bit host build against aurora" with an i686 GCC toolchain (from the local Melee clone), so the combination is expected to work on Linux; it is a poor base for macOS (Metal needs 64-bit).

## 3. Compiling the decomp for PC

`CMakeLists.txt` builds `decomp_game` (all of `decomp/src/game/*.c`, 18 units, and `decomp/src/sysdolphin/baselib/*.c`, 40 units) with clang-cl, include order `port/include`, Aurora `include`, `src`, `include`. SDK, MSL, TRK and runtime units are not compiled (Aurora and the host C library replace them). Result: **all 58 units compile to objects for x64 and for x86**, after the shims below. `tools/compile_survey.py` produces the counts.

Without any shim (decomp headers as they are, clang, `-fsyntax-only`): 33 of 58 units compile on x64, 40 of 58 on x86. Against Aurora's headers the first run failed on 43 units, mostly one missing type (`Vec3`: 924 errors).

| Category | Count and examples | Handled by (port side) | What a guarded decomp fix would need |
|---|---|---|---|
| Struct size/offset asserts fail on 64-bit | `GAME_STATIC_ASSERT` in `model.h` (ModelSlot, ModelDrawReq, CamSlot), `map_types.h` (MapUnit), `marshal.h` (ArmySlot, ArmySlotMonster), `save.h` (GameData, PlayerData, OpponentData, SaveCtx), `hub.h` (HubScript, HubScene): about 120 failing assertions in 5 headers. HSD (with `MUST_MATCH` and `LINT`): `HSD_JObj` 0x88, `HSD_CObjDesc` 0x40, `HSD_Archive` 0x44, `_HSD_ObjAllocData` 0x2C. **All of them hold on x86 (clang-cl i686 layout equals the PowerPC layout).** | Prelude defines `GAME_STATIC_ASSERT` empty on 64-bit (the macro is `#ifndef`-guarded in `card.h`). | Nothing for the build. Layout asserts become meaningful only for pointer-free structs. |
| Pointer to integer casts | 226 `pointer-to-int` plus 19 `void*-to-int`, 17 `int-to-void*`, 13 `int-to-pointer` warnings, 111 unique file:line (headers `model.h`, `save.h`, `gxstate.h`, `card.h`, `map_types.h` count heavily through offset macros; sources `save.c`, `asset_path.c`, `model.c`, `main.c`, `unit_8009C110.c`). `GAME_OFFSETOF` is `(u32)&((T*)0)->m`. | Builds as is (truncation only matters where a value is stored and dereferenced). | Use `uintptr_t` where a pointer is kept in an integer; `asset_path.c` TPL relocation and `model_parse_archive` file handling are the real ones. |
| Implicit function declarations (CodeWarrior C allows them) | 12 under decomp headers: `save.c` calls `save_ctx_init` before its definition (3), `unit_800A2BA8.c` `HSD_JObjSetSPtclCallback`, `model.c` `HSD_JObjSetupMatrix` (CW non-static inline, in the original a real function), `fog.c` `GXInitFogAdjTable`, `video.c` `VIPadFrameBufferWidth`, `GXWaitDrawDone`, `CARDFormatAsync`. On 64-bit an implicit `int` return truncates pointers. | CMake passes `-Wno-implicit-function-declaration`. | Declare every function (header or file-local prototype). **Rule for workers.** |
| Inline assembly | `math.c` `math_prim_to_view` (2 paired-single blocks), `debug.c` `HSD_DebugSaveContext` (whole function). | `tools/gen_pc_sources.py` writes patched copies (exact-anchor rules; C fallback for the matrix transform, no-op for the context save). | `#ifdef TARGET_PC` around the 3 blocks, same bodies. |
| MSL internals | `debug.c` `__io_proc`, `__file_handle`, `stdout->write_proc` (log redirection). | Same generator (no-op). | `#ifndef TARGET_PC`. |
| C99 `inline` | About 100 `inline` functions in HSD headers; without `static` clang emits no body, so an un-inlined call fails at link (`HSD_JObjSetupMatrix`). `util.h` redefines `fabsf` (UCRT already does). `math.c` has `extern inline sqrtf`. | Prelude `#define inline static __inline`, renames the UCRT `fabsf` while parsing `<math.h>`; generator renames the `extern inline sqrtf`. | `util.h`: guard the `fabsf` block. |
| Prototype conflicts | `unit_8009C110.c` declares `snprintf(char*, u32, ...)`; `ssize_t` missing (UCRT); `ATTRIBUTE_ALIGN` placement (`__declspec` vs after-declarator); `Vec2`, `Vec3`, `S8Vec`, `S32Vec` missing from Aurora; `GXTevClampMode` missing. | `port/include`: `sys/types.h`, `dolphin/mtx.h`, `dolphin/types.h`, `dolphin/gx/GXEnum.h`, prelude `snprintf` rename, `src/compat.c`. | none |
| SDK API differences | Aurora's `GXSetArray(attr, base, size, stride, le)` needs a size and an endianness flag (HSD has neither, see section 7); `CARDInit(game, maker)`. | `port_GXSetArray` (stub, passes 0x10000 bytes, little-endian: **UNVERIFIED**), `port_CARDInit`. | none |
| Entry point | `main.c` is `void main(void)` with the frame loop inside. | Compiled with `-Dmain=game_main_original`; the port needs its own loop (tick accumulator, Aurora events) calling the same functions in the order documented in `decomp/docs/game-structs.md` section 2. | none |
| `#pragma` | only `video.c` `push` / `dont_inline on` (ignored by clang). | none | none |
| Intrinsics | `__fabsf`, `__fabs`, `__frsqrte` (declared by hand in `math.c`), `__assert`. | Prelude macros, `compat.c` (`1/sqrt`, not the PowerPC estimate). | none |
| Bitfields | MWCC fills from the most significant bit; clang from the least significant. Fine for in-memory structs accessed by name, **wrong for any bitfield struct that is persisted or overlaid on file data** (`MonsterRoster`, `MarshalRec` in the save payload, `ModelSlot` flags are memory only). | Not handled. | Save and file I/O must go through explicit (de)serialisers. |
| Floating point | CW `-fp_contract on` fuses multiply-add; the host build does not. `sqrtf` in `math.c` is a `frsqrte` + Newton routine. | none | Bit-exact float results are not reproducible; logic is integer based except movement, so expect small drift, not desyncs. Unverified. |

### Link census (`tools/link_census.py`, x64, Aurora with DVD)

* 143 undefined `fn_*` functions and 3 data labels (`text_msg_index`, `text_bank`, `font_image`): units not decompiled yet, they shrink as matching proceeds. Worst: `unit_8009C110.c` 76, `hub.c` 52, `sound_if.c` 20.
* 173 SDK symbols are provided by Aurora (GX, MTX, CARD including all `*Async` calls, PAD, OS heap, VI init, DVD with nod).
* **27 SDK symbols are not**: OS threads (`OSCreateThread`, `OSCancelThread`, `OSSuspendThread`, `OSResumeThread`, `OSGetCurrentThread`), interrupts (`OSDisableInterrupts`, `OSEnableInterrupts`, `OSRestoreInterrupts`), `OSGetResetSwitchState`, `OSResetSystem`, `OSReport`, `OSPanic` (Aurora expects the game to define these two); VI (`VIGetRetraceCount`, `VIWaitForRetrace`, `VISetPre/PostRetraceCallback`, `VISetNextFrameBuffer`, `VISetBlack`, `VIGetNextField`, `VIPadFrameBufferWidth`); GX (`GXInitFogAdjTable` dead code, `GXSetCopyClamp`, `GXSetMisc`, `GXWaitDrawDone`); AI (`AISetStreamPlayState`, `AISetStreamVolLeft/Right`). **Aurora has no AX at all** (no `ax.h`, `axfx.h`, `syn.h`), so the sound driver (region F, not decompiled) cannot run on it unchanged.

## 4. HSD archive loading experiment (`src/archive_test.c`, goal 3)

All HSD archives on the disc are big-endian, 32-bit-offset, one public symbol `scene_data`, no externs: `Model/MONSTER.MRG` has 187 records of 0x80000 bytes (717,872 relocations, about 3,800 per model); `SCENE.MRG`, `BATTLE00-18.MRG`, `LOCAL00-26.MRG` contain 414 more, found by header scan (the game cuts them with offset tables in the DOL).

**Part A, the decomp's own `HSD_ArchiveParse` on a raw record (unmodified `archive.c`, both widths):**
1. As `model_parse_archive` calls it: `*(u32*)file` reads 0x6B620600 instead of 418411, the size check fails, "byte-order mismatch", returns -1.
2. With the header and relocation table swapped by hand: `Locate()` adds the base to slots that still hold big-endian offsets, so every pointer is garbage (0x94C204A0 instead of the real address); on x64 the slot is 4 bytes and the pointer 8, so even a correct add cannot be stored. No variant of the stock loader works.

**Part B, `src/dat_convert.{h,c}` plus `dat_hsd_types.c`:** a descriptor-driven converter. A type lists fields as (GameCube offset, host `offsetof`, kind, pointer mode, count/terminator/condition callbacks). Pointers become host pointers to converted targets, scalars are swapped, blobs (display lists, vertex arrays, texels, palettes, keyframe streams, bytecode) stay where they are. Modes: single object, object array (counted, terminated, or extent to the next pointer target), pointer array, array of arrays (envelopes), blob, string, and an "ID" mode for `obj_id` and rvalue joints (host address of whatever was converted at that offset, the keys `HSD_IDInsertToTable` uses). 43 types: scene_data, joint/DObj/MObj/PObj/TObj/image/palette, vertex lists, envelopes, shape sets, animation (joint, material/texture, shape, camera), constraints (RObj, expressions, bytecode), splines, camera. Shared array tails and prefixes are aliased (HSD shares vertex lists that way; reading a sentinel out of data already converted in place fails).

Results (identical on x64 copy mode and x86 in-place mode):

| | MONSTER.MRG | SCENE, BATTLE, LOCAL |
|---|---|---|
| archives converted | 187 of 187 | 414 of 414 |
| relocations / explained by the typed walk | 717,872 / 73.5% | 180,314 / 81.5% |
| fields that contradict the model (unrelocated pointer, relocated scalar, untyped pointer, two types at one offset) | 0 | 0 |
| `HSD_JObjLoadJoint` (decomp code) on the converted data | 187 of 187 (18,395 JObjs) | 414 of 414 (4,503 JObjs) |
| animation set 0 attached and stepped 12 frames | 180 moved, 7 static | 48 moved (297 have no set 0) |
| time for everything | 0.3 s | 0.1 s |
| host memory for converted structs | 19.9% of the archive data (14.4 MB for all 187) | n/a |

* `dat_selfcheck` passes on x86: the hand-written file offsets equal `offsetof` for all 43 types, which also confirms that the i686 layout is the GameCube layout.
* The decomp's HSD headers already carry DAT_COUNT, DAT_TERMINATED, DAT_IF and DAT_BLOB annotations (`decomp/include/dat_macros.h`, from Melee). With `-DDAT_ANNOTATIONS` clang's text AST dump prints them (`"dat:count(n_display << 5)"`), and `-fdump-record-layouts-simple` gives sizes and offsets, so the descriptors can be **generated from the headers** (UNVERIFIED as a tool; the probe worked, the generator was not written). The game's own archive types need the same annotations (`SceneData`, `ModelSetDesc`, `SceneCamera`, TPL).
* Unexplained 26.5% (MONSTER) and 18.5% (stage containers): in record 0 these are 700 empty 12-byte joint-shaped nodes that nothing references (`ModelSetDesc.matanim` is NULL) plus a second root table (lights and fog) that the game's 2-field `SceneData` does not read. **UNVERIFIED for the other 600 archives**; the real loaders did not fail on any, and records 47 (RObj bytecode) and SCENE record 3 (splines) crashed the loader until their types were added, which is how the gaps showed up. The 2 "entry points" the reachability check reports for record 0 are the `scene_data` slots themselves.
* Findings from the run: (1) In-place conversion is fragile where array extents are inexact (a sentinel scan over already swapped data produced 8,964 vertex descriptors and corrupted memory); copy mode has no such failure. (2) HSD code relies on `(void*)` holding a float's bits (`bytecode.c`); this works on little-endian 64-bit by luck of layout. (3) A runtime tree walk must not follow `JOBJ_INSTANCE` children (shared subtrees).

## 5. Other formats and data the port has to handle (not implemented)

* **Texture TPLs** (`Texture/*.MRG`): `asset_path.c` relocates 3 small structs in place (`TplDescriptor`, `TplImage`, palette), 32-bit slots; needs a 3-type conversion like Section 4, texels stay big-endian for Aurora.
* **DOL data**: game `.rodata` 170,816 bytes, `.data` 12,064 bytes, of which `card_data.c` 131,424 (monster/marshal/skill tables, missions), message table (`text_msg_index`, `text_bank`), 25 KB in `title`. The decomp keeps these in dtk splits (assembly); the PC build needs a build-time or first-run **extractor reading the user's `main.dol`** and writing host-endian tables (layouts are in `decomp/include/game/*.h`). About 183 KB, bounded.
* Mission scripts (`*.lsc`, 0x4130 bytes of big-endian fields), map files, `SECTL.MRG` cue tables, save data: explicit readers; the memory card checksum is computed over big-endian halfwords. Aurora's CARD layer writes Dolphin `.gci`/raw files, so GameCube saves can stay compatible if `save.c` keeps its byte layout (the payload `GameData[0..0x1160)` has no pointers; bitfield structs inside it need serialisers, see section 3).
* Arena: `fn_8008F88C` reserves 0xD38000 bytes and addresses sub-regions by offset, with `u32` arithmetic in `save_get_ctx` (`SaveCtx`, `MissionScript`); needs `uintptr_t` or indices.

## 6. REL effect modules (decision c)

`tools/data_census.py` over `effect/B_MODULE.MRG` and `Z_MODULE.MRG`: **233 REL v2 modules** (183 plus 50) in 0x8000-byte slots, **4,166,108 bytes of PowerPC `.text`** (17.5 KB average, one 28 KB maximum), about 83% unique at 128-byte granularity (compresses to 39 to 47%, so no cheap sharing). That is about 2.7 times the whole DOL. They import **120 DOL symbols with 45,175 references, every one a direct call** (`R_PPC_REL24`): 74 game functions (mostly the 2D prim layer in `gxstate.c`: `math_sin` sin, `prim_set_mtx`, `gfx_submit`, `prim_set_blend_mode`, `asset_get_image`, `math_world_to_view`), 45 SDK/MSL (`rand`, `sin`, `cos`, `PSVECAdd`, `PSMTXConcat`, `__cvt_fp2unsigned`), no data references. Instruction mix: 2.2% paired-single, 25% scalar floating point.

Options: (1) decompile all (very large, they are about 1.04 million instructions); (2) a PowerPC-to-C translator for modules only (small import surface, one text section each, no external data, paired-single is rare), compiled into the exe, `effect_module_load` replaced by a table; (3) a PowerPC interpreter with an address-mapped heap (needs 32-bit addresses for the arguments, awkward on 64-bit). Recommendation: do (2) as a throwaway-quality generator, first on 3 to 5 sampled modules, since matching them is not required. Needs: the module slot index and export table (`prolog`, `epilog`, `unresolved` at +0, +4, +0x30 in the samples), the 120-symbol import list above mapped by name.

## 7. Everything else that blocks booting

1. **Threads and interrupts**: `dvd_file.c` runs a loader thread (`OSThread` in `DvdLoader`) and `OSDisableInterrupts` guards the allocators. Aurora has neither. Replace the unit (it is self-contained, about 25 functions, `decomp/include/game/dvd_file.h`) with a host implementation, or give the port minimal single-threaded `OS*` shims.
2. **VI and frame pacing**: `VIGetRetraceCount`, callbacks, `HSD_VI*` XFB flip. Provide a virtual 60 Hz retrace driven by the port's tick accumulator (the RNG advance in `vi_retrace_callback` runs on it); `video.c` XFB code needs an override because Aurora presents in `aurora_end_frame`.
3. **Audio**: no AX in Aurora; sound driver is undecompiled C++ on AX/AR/ARQ. Plan from `decomp/docs/game-structs.md` 4.14 (replace the `fn_800CA***` API with a host backend) stands; unaffected by this spike.
4. **GXSetArray size**: HSD's `HSD_VtxDescList` has no array length. Options: scan the display list for the highest index (Aurora ships a big-endian display-list parser, `include/aurora/dl.hpp`), or use the archive's pointer-target extent (`dat_convert` already computes it), or upload to the end of the archive (wasteful). Vertex arrays stay big-endian: pass `le=false`.
5. **Rendering**: Aurora supports offscreen render targets (`GXCreateFrameBuffer`, `GXRestoreFrameBuffer`, `GXCopyTex`), full 4x4 projection (`GXSetProjectionFull`), viewport policy fit/stretch/native (`AuroraSetViewportPolicy`), render-size scaling, Dolphin texture packs, imgui and RmlUi. That covers the shadow pre-pass and EFB captures in principle and the widescreen/resolution goals; none was run.
6. **Input**: Aurora's PAD layer is SDL gamepad based with a layered router, keyboard and mouse sources (`lib/input`, `lib/dolphin/ms`). The game reads pad port 0 through `game_pad_query` and `HSD_PadRenewStatus`; the new input layer should feed `PADRead` below it, not fake pad data above it. Unverified.
7. **TARGET_PC in the decomp**: Melee's imported headers already have TARGET_PC branches (`GXVert.h`, `os.h`, `hw_regs.h`, `types.h`), but `decomp/include/dolphin/gx/GXVert.h` writes the hardware FIFO at `0xCC008000` (an int-to-pointer constant). The port must put Aurora's headers first (done); the decomp's `static inline GXPosition3f32` must never be compiled for PC.

## 8. Rules for decomp workers from now on

1. Declare every function with a prototype before use; no implicit declarations (on 64-bit an implicit `int` truncates pointers).
2. Never store a pointer in a `u32`/`s32` that is later used as a pointer; use `uintptr_t`. `(u32)ptr` is fine for hashing or printing.
3. Do not overlay structs on file or memory-card bytes by cast when the struct contains pointers, bitfields or multi-byte fields; keep the on-disc layout as a separate struct (or offsets) and convert. Say in a comment when a struct is a file image.
4. Annotate archive-resident structs with the DAT_* macros (`DAT_COUNT`, `DAT_TERMINATED`, `DAT_IF`, `DAT_BLOB`, `DAT_TYPE`) as the types are recovered; they cost nothing in the CW build and are the descriptor source.
5. Keep `GAME_STATIC_ASSERT(sizeof == ...)` for pointer-free structs only; pointer-containing structs may differ on 64-bit (the prelude disables the macro there).
6. Do not rely on CodeWarrior `inline` linkage, `extern inline`, or definition order for calls.
7. Put platform side effects (threads, VI, DVD) in the existing small units, not scattered through game code.

## 9. Proposed next steps

1. Write the descriptor generator (clang text AST + record layouts, annotations as the tag source) and add TPL and `SceneData` annotations; extend coverage to the unexplained relocations (lights, fog) and add a GXSetArray extent source. **Done (2026-10-07): `dat-generator.md`.**
2. Replace `dvd_file.c`, `video.c` XFB, `pad.c` backends with host versions (small, all units are matched, so write them as `port/src` overrides selected in CMake).
3. Build the main loop in `port/` (`game_init`, then tick/render split per `decomp/docs/game-structs.md` section 2) once enough units link; link census says 143 functions are still missing.
4. DOL data extractor. **Done (2026-10-07): `link-bringup.md`**, which also covers the SDK shims and the link itself (the census numbers of section 3 are superseded there).
5. Decide the REL approach after a translator trial on 3 to 5 modules.
6. Finish the 32-bit Aurora experiment only if a 32-bit fallback is wanted.

## 10. What is in `port/`

* `CMakeLists.txt`: Aurora as a subdirectory (`-DPORT_AURORA_DIR=<checkout>`), `decomp_game`, `port_dat`, `port_glue`, `archive_test`.
* `decomp/include/`: shims (`port_prelude.h`, `dolphin/{types,mtx,gx,card,vi}.h`, `dolphin/gx/GXEnum.h`, `sys/types.h`) and `port_scene.h` (the `scene_data` object in full).
* `decomp/src/`: `compat.c`, `hsd_glue.c`, `dat_convert.{h,c}`, `dat_helpers.c`, `dat_gen_support.h`, `archive_test.c` (the descriptor tables are generated, see `dat-generator.md`; the hand-written `dat_hsd_types.{h,c}` of the spike are gone).
* `decomp/tools/`: `vcenv.py`, `compile_survey.py`, `gen_pc_sources.py`, `link_census.py`, `data_census.py`, `gen_dat_types.py` (+ `dat_types.toml`, `test_gen_dat_types.py`).

Build and run (from a plain shell, short build directory):
```
cmake -S port -B C:/t/p64 -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl -DPORT_AURORA_DIR=<aurora>   (inside vcvars64)
cmake --build C:/t/p64 --target archive_test
archive_test --files <decomp/orig/GYFEA4/files> --record 0 --all --scan-models
```
Use `-DCMAKE_C_FLAGS=-m32 -DPORT_ENABLE_AURORA=OFF` inside vcvars32 for the 32-bit in-place run.

## 11. Not verified

The game was never linked or run (143 undefined game functions). Nothing was rendered; Aurora ran only its own blue-screen example (window stayed open). `port_GXSetArray`, `__frsqrte` and `port_CARDInit` are stubs. The 32-bit Aurora build was stopped early. The descriptor generator, TPL/DOL/save converters and any REL translator were not written. The decomp build was re-run only at the start of the task (see the final message for the last check).
