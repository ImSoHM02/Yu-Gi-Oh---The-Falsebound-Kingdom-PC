# Effect modules on PC

The attacks, spells and hit flashes of a battle are code in 233 relocatable modules (`effect/B_MODULE.MRG`, `Z_MODULE.MRG`). The decomp
rewrites them as C (`src/effect/<module>.c`, shared bodies in `src/effect/lib`, `docs/effect-lib.md`); the console loads one of them into the arena
with `OSLink` and calls `prolog`, the effect entry and `epilog` through offsets in its REL header. On the PC the loader is
`port/src/effect_module_host.c`, and **every module whose C is complete runs its own decompiled code** (104 of the 233 on 2026-10-10, 111 after effect run 7 on
2026-10-11: the ones `tools/module_bodies.py --status` shows with `none 0`; the 7 new ones are b006, b013, b143, b162, b163, b181 and b182). The others keep the old stub: their entry reports "finished" at once, so the battle
applies the hit immediately without a picture and without the hit sounds (`fn_800A88F0` is what guards those, `audio.md`).

Verified (everything below with the effects on, muted, `PORT_WINDOW_POS=2080,100`, a scratch card): all 104 modules start, tick and end in a
real battle without a crash (the gallery); the battle demo over seeds 1 to 12; `playability_flows.py win` (mission 1 won through all its battles,
33,742 frames); a soak; and the hit sounds are back (29 sound voices against 2 in the same demo). Not compared with Dolphin (see "What is not
verified").

## Using it

| | |
|---|---|
| `--effects c\|stub`, `PORT_EFFECTS=c\|stub`, `--set effects.mode=stub`, Enhancements tab "Battle effects" | the decompiled modules (default) or the stub for every module. Applies to the next module load (a module is chosen when `fn_800A90AC` loads it) |
| `PORT_EFFECT_STUB=b032,z061` | those modules fall back to the stub (bisecting) |
| `PORT_TRACE_EFFECTS=1` (Developer tab "Effect modules"; `2` adds every tick) | one line per module load and unload, effect start (slot, module, `C` or `stub`, arguments, result, and the camera state the start saw) and end (entry calls), with the game frame: `[effects] f2582 start slot 3 b062 (b062) arg 0 b 0x2 c 0x400 -> 0 (camera slot 0, stack 0, model camera -1)`. A module that starts with another camera than the 3D one selected prints one `warning` line (see "Camera shake modules") |
| `PORT_FX_GALLERY=<dir>` | developer tool, `port_fx_gallery.c`: runs the modules one by one inside a battle (use the battle demo, `PORT_SEED=<n> PORT_TURBO=1 --frames 150000`), takes three shots each (12, 30 and 60 frames after the start) into `<dir>/<module>_<n>.png` and prints one `[fxgallery]` line per module. `PORT_FX_GALLERY_MODS=b012,z310`, `_FIRST=<n>`, `_ARGS=<b>,<c>` (hex target masks, bit `side * 8 + monster`, default `100,1`), `_ARG=<n>`, `_MAX=<frames>`, `_HUDCAM=1` (start the module with the HUD camera selected, the way the gallery did until 2026-10-14: reproduces the "camera below the ground" of the camera-shake modules) |
| `PORT_FX_FORCE_B=<n>` | developer tool (`effect_module_host.c`): every monster's basic attack (kind 0) runs the code of module `b<n>`, started by the battle's own code in its own context (target masks, camera, timing). The way to look at one module in a natural battle: `PORT_SEED=5 PORT_FX_FORCE_B=111`, first attack at game frame 2300 |

## Design

**Which modules.** `port/tools/gen_effect_modules.py` runs at CMake configure time (so a module that becomes complete joins the build by itself
when CMake reconfigures; the sources are configure dependencies). A module is complete when every `@text` marker of its source has a definition
and `_prolog`, `_epilog` and `_unresolved` are defined (the same rule as `module_bodies.py --status`, checked against it on 2026-10-10: 104 and 104;
it needs no disc). It writes into the build directory:

* `effect/<m>.c`: a wrapper per module that defines `_prolog`, `_epilog` and `_unresolved` as `fxmod_<m>_prolog` and so on and includes
  `src/effect/<m>.c` (the sources keep the retail names, `include/effect/effect.h`). The shared bodies are `static`; nothing else of the modules is
  global (`llvm-nm` on the library: only the 312 entry points and constants of the pools). No module has a writable static (every object of the
  library has an empty `.data` and `.bss`, checked with `llvm-readobj`), so the console's "a fresh image on every load" needs no copy: there is
  nothing to reset.
* `effect_modules_gen.c`: the table `{name, kind, id, prolog, epilog, entry, &work_size}` (`port/src/effect_modules.h`). The mapping is the one in
  `effect_module.c`: kind 0 is `B_MODULE.MRG` (names `b<id>`), kind 1 is `Z_MODULE.MRG` (`z<id>`), kind 2 would be `E_` (no such file on the disc), `id` is
  the slot number and the 3-digit part of the module name. `work_size` is `sizeof` of the struct that `_unresolved` takes.
* `effect_layout_asserts.c`: compile-time asserts of the layout rules below (21 pool types with their console sizes, 4-byte texture pointers).

**The loader** keeps `effect_module.c`'s whole state machine and API (it is a transcription: module entries FREE / LINKED / IDLE with eviction by priority,
four slots, `EFFECT_CMD_*`, the published arguments of `fn_800A8684` / `fn_800A86A4`, delay, pause, `on_end`) and changes what a module is: a
`PortEffectModule` from the table, or the stub. A module is "loaded" the moment it is requested (no `OSLink`, no read of the `.MRG`, no `.bss`
block). The prolog runs for the first effect of a module and the epilog (`_epilog` releases the effect's light slots) when its last effect ended,
as on the console. The work area of slot `j` is the console's `arena + 0x148000 + j * 0x8000` in size and alignment (32 bytes) but lives in the
low 4 GB (below). The game never looks at the area. A module whose work struct would not fit 0x8000 bytes is refused (stub) with a message;
the largest is b032 with 0x4128 bytes of 0x8000.

## Layout: the effect structs keep the console layout

**The problem (found with `port/tools/effect_views.py`).** The effect sources were laid out for 32-bit pointers. The work area of a module is seen
through several struct types at once: the top-level work struct, "host" and "scratch" views made of the few fields a body uses and `u8 padN[]` fillers whose
sizes are console offsets, and pool entries copied around. A pointer member (`GameTexBuf* tex`, about 750 of them) is 4 bytes there and 8 on x64,
so two views that do not have the same pointers before a field put that field at different offsets, and one view then reads what the other wrote
somewhere else. The tool lays the leaves of each cast pair over each other in the console layout (clang's record layouts for i686 and x86_64) and
checks that they alias at the same byte on x64: **227 of 638 struct views disagreed, in 25 modules** (the grid, chain, beam, funnel, scr and rib
families: b000, b001, b003, b008, b012, b032, b033, b034, b036, b038, b042, b043, b073, b092, b127, b133 to b135, b139, b146, b156, b170 to b173).

**The fix: no pointer member is 8 bytes.** Every pointer member of an effect struct is 32 bits wide on the PC, so every view has the console's layout
by construction (and so does every future module, and the literal offsets of the sources hold):

* Texture pointers (the 750): `port/include/port_effect_prelude.h` is force-included before every effect translation unit (not before the game's).
  After the game headers it does `typedef GameTexBuf __attribute__((address_space(271))) PortFxTexObj; #define GameTexBuf PortFxTexObj`, which is clang's
  `__ptr32 __uptr`: `GameTexBuf*` is 4 bytes everywhere in the effect sources (members, parameters, locals), stored truncated and loaded
  zero-extended. **The value is a handle, not an address**: a module gets a texture from `fn_8008FC84` (the asset's `TplDescriptor`) or `fn_8009786C` (a
  render texture), keeps it, compares it with NULL, copies it and hands it back to the game, never looking inside (checked: no `->` on a texture in
  `src/effect`). The prelude redirects those functions and the three that consume a texture (`fn_8009F914`, `fn_8009F7DC`, `fn_8009F260`) to
  inline wrappers that translate with `port_fx_tex_handle` / `port_fx_tex_real` (`effect_host.c`: a table of up to 8192 game pointers, handle =
  `0x100000 + 16 * index`, not an address that is mapped, so a module that did look inside would fault at once). A number that was never issued
  becomes NULL, is counted (`port_fx_tex_bad_count`) and printed (the first 8). No source edits.
* The other pointer members are `u8* table`, `FxHist* hist`, `FxTail2* tails` in `include/effect/lib/fxlib.h` (8 declarations, marked `FX_P32`:
  `__ptr32 __uptr` under `TARGET_PC`, empty otherwise). They only ever point into the module's own work area (`w->noise`, `w->hist`; `gen_effect_modules.py`
  checks at configure time that every store into such a member has the form `... = w->...` and fails the configure otherwise), so the work areas are in
  the low 4 GB.

**How "below 4 GB" is guaranteed, and what happens when it is not.**

* The only real addresses stored in 32-bit members are inside the work areas. They come from one block of 0x40000 bytes that `effect_host.c` reserves at
  a fixed address between 0x10000000 and 0x70000000 (`VirtualAlloc`, tried in 16 MB steps; the result is checked to end below 0x100000000). The block
  holds the four slot areas (32-byte aligned, 0x8000 apart) and the self test's private area. If no such address can be had the process prints
  `[effects] no memory below 4 GB: the decompiled effect modules are not used` and every module is the stub (it fails loudly and safely, it never
  runs with truncated pointers). `fn_800A8BA8` checks the area again at every effect start and refuses the start (`work area ... is above 4 GB`) if it were not.
* Texture buffers are not pointees at all: they are handles, so where the game allocates them does not matter (it is above 4 GB; Aurora's MEM1 is a
  `calloc`).
* What is not guarded: the compiler truncates a store into a `__ptr32` member without a diagnostic, so a new module that stores some other address
  into such a member (a stack variable, a table in `.rodata`) would be wrong silently. The configure-time check above catches the forms that exist
  (`= w->...` only); a new member type needs `FX_P32` and an entry in that check. `effect_layout_asserts.c` fails the build when a documented pool type
  changes size, and `effect_views.py` (below) when a view disagrees or an effect struct differs between the 32-bit and the 64-bit layout.
* Portability: `__ptr32` / `__uptr` and address space 271 are Microsoft extensions that clang accepts for x86 targets (here clang-cl) and GCC does not
  have. A Linux or macOS build with GCC, or macOS on arm64 (no memory below 4 GB: the first 4 GB of a macOS process are reserved), needs another
  route: either generate the declarations at build time (the member types as `u32` offsets from a base with accessors, about 750 + 8 declarations
  rewritten by a script, handles for textures as now), or build the effect sources for a 32-bit-pointer data model. Nothing outside `port/` and the
  eight `FX_P32` declarations depends on it.

## Decomp-side edits (all small; GameCube objects unchanged except where stated)

Checked by compiling every `src/effect/*.c` with the GameCube compiler (`mwcceppc` GC/1.3.2, the flags of `build.ninja`, the main checkout's tools read only,
`gc_check.sh` in the worker tools) and comparing with the main checkout's objects: **213 of 233 objects are byte-identical**; the 20 that differ are exactly
the modules that include the three bodies fixed below (none of them is a matched unit: a function that matches could not contain the bug). The decomp
gate was run in the worktree (with copies, not junctions, of `orig/`, `build/compilers`, `build/tools`, `build/binutils` and `build/GYFEA4` from the main checkout):
`rm -f build/GYFEA4/ok; python configure.py && ninja -j4` prints `233 files OK` and `build/GYFEA4/main.dol: OK`. The only tracked file it rewrote was
`docs/progress/progress.svg` (the fuzzy-match figures moved with the three fixed bodies); it was not committed, the orchestrator's routine regenerates it.

| File | Change | Why |
|---|---|---|
| `include/effect/lib/fxlib.h` | `FX_P32` macro (`__ptr32 __uptr` under `TARGET_PC`, empty otherwise) on 8 pointer members | 32-bit pointer members on the PC; same text for CodeWarrior |
| `src/effect/b119.c` | `void* tex[3]` is `GameTexBuf* tex[3]` with three casts at `fn_8008FC84` | b119's own struct held 8-byte texture pointers; same code on the console |
| `src/effect/lib/prim/fx_blur_step.inc` | `fn_8009786C(3); fn_8009F260(NULL, 0, 1);` is `fn_8009F260(fn_8009786C(3), 0, 1);` | **real bug**: the original passes the result of `fn_8009786C` (still in r3) on to `fn_8009F260`; the C passed NULL. It crashed the host in the first battle of mission 1 (b081), and `equiv_check` had not flagged it. Same asm as before for the console, one `li r3, 0` less |
| `src/effect/lib/funnel/fx_fn_update.inc` | `FxFnUpdScratch.pad10` 0x1000 -> 0x14D4 | the original frame has 0x14E4 bytes between the scratch (`addi r30, r1, 0x10c`) and the saved registers (`stwu r1, -0x1600`); the bodies it passes the scratch to write that far. A stack-cookie failure on the host (b000, b172, b173) |
| `src/effect/lib/funnel/fx_beam_step.inc` | `FxBeamScratch.rest` 0x6390 -> 0x63B0 | same, frame `stwu -0x65c0`, scratch at r1 + 0x200, saved registers at 0x65B0 (b008, b133 to b135, b156); the halo view is 0x6398 bytes |

`effect_views.py` lists, besides the views, every cast of a stack object to a bigger view (`OVERRUN RISK`); after the two fixes it reports only
`fx_fn_update` for `FxFnScratch` (0x2088 bytes, of which only the first 0x1088 are fields: its tail is `pad1088[0x1000]` padding), which is harmless.

## MSAA and depth copies (2026-10-11): why `graphics.msaa` 2x or more killed the battle demo, and what drops now

**Symptom.** With `graphics.msaa` at 2x, 4x or 8x the process died at game frame 2127 (the title's battle demo starting) with
`[FATAL: aurora::gfx;Depth tex copies from multisampled EFB targets are not supported]` (Aurora `lib/gfx/encoding.cpp`, `Log.fatal`, on the render worker
thread), then `abort`. MSAA off ran for hours.

**Who asks for the depth copy: not an effect module.** The caller chain (`port_gx_copy.c` logs it) is `fn_8009F260 <- fn_8009F518 <- fn_80098F84 <- fn_8009927C`, i.e. the
game's **model draw** (`model.c`): a model with a colour or blend effect (a fade, a transparency, a status colour: `blend_a != 0`, a colour other than 0x80808080, or a callback) is drawn
through the *capture pass*, which first copies the frame into the render textures of slot 1 (colour, format 4) and slot 2 (**depth, format 0x13 = `GX_TF_Z16`**: `fn_8009F5F4` creates the three
render textures 4, 0x13 and 5), draws the model, and composites. `fn_80098C28` later restores the depth from slot 2 by drawing a screen quad with `GXSetZTexture(GX_ZT_REPLACE, ...)`.
The effect modules copy only slot 3 (the colour screen copy, `fx_blur_step`, `fn_800A0848(3, ...)`); none of the 7 "black lower half" modules (b018, b047, b049, b050, b111, b112, b113) calls
any copy function except b111's colour copy (`fx_blur_step`), so **that black half is not a depth-copy problem** (the earlier gallery shots were taken with MSAA off). A new gallery run on
2026-10-11 (MSAA off, 4:3, battle demo seed 5 = arena 5, dusk, `PORT_FX_GALLERY_MODS=b018,b047,b049,b050,b111,b112,b113`, sheet `fbkfix_review/black_half_modules.png`) did **not** reproduce a black lower half
in b018, b047, b049, b050 or b113 (the ground is drawn under the effects). In b111 and b112 the lower half of the picture is a flat pale pink band under the cliff, with the cliff's pole standing in it:
the camera of those two effects is low, at or below the ground plane of that arena, and what shows is the sky-coloured far side, not black. So the "black band" of the first review may have been this
low camera in a darker arena (beach, forest). It is not the shadow-map edge strip of `lighting.md` cause 5 either (the gallery's framebuffer is an exact 1280x960). **Resolved 2026-10-14: that low camera was the gallery's own mistake, not the modules' ("Camera shake modules" below).**

**What the player loses by the fix: nothing visible today.** Aurora's `GXSetZTexture` is an empty stub (`lib/dolphin/gx/GXTev.cpp`, `// TODO`), so the saved depth is
read by nothing: the restore quad draws at the far plane whatever slot 2 holds, with MSAA off and on. The proof: with `PORT_SKIP_DEPTH_COPY=1` (drop the depth copies with MSAA off too) the
battle demo (seed 15, paced, frames 2160 to 2700 every 20th: 28 screenshots, 90 copies dropped, the first at game frame 2158) is pixel-identical to the same run without it (`pixcmp.py`). MSAA off against MSAA 8x with the copy dropped differs only by anti-aliasing (`fbkfix_review/msaa_off_vs_8x.png`). If Aurora ever implements Z textures, the depth copy matters and the multisampled
variant below is then needed.

**The port-side fix** (`port/src/port_gx_copy.c`): the shim `<dolphin/gx.h>` redirects `GXSetTexCopyDst` and `GXCopyTex` to `port_GXSetTexCopyDst` / `port_GXCopyTex`. A copy whose destination
format is a depth format (`GX_TF_Z8/Z16/Z24X8`, `GX_CTF_Z4/Z8M/Z8L/Z16L`, Aurora's own list) while `graphics.msaa` is above off (the value Aurora was started with) is **not forwarded**; the first
occurrence per caller is logged once (`[gx] depth-format EFB copy skipped (MSAA 2x; ...): dest ..., from fn_8009F260 <- ...`). Everything else, and every copy with MSAA off, goes through unchanged
(the self test checks the predicate and the counter). `PORT_SKIP_DEPTH_COPY=1` forces the drop at any MSAA (Developer tab, restart switches). Verified: the battle demo with MSAA 2x and 8x
runs past frame 2127 (seed 3 for 8,000 frames in turbo at 2x; 150 s paced with the user's settings at 8x, 4x internal resolution, wide, 144 fps), where the unfixed build aborted at once.

**Upstream suggestion** (not applied; the port carries no Aurora patch): `build/cw/worker_tools/fixup/msaa_crash_fog/aurora_msaa_depth_copy.diff` (30 lines against `lib/gfx/encoding.cpp`) replaces the
`Log.fatal` by a warning once and skips the copy, which is what the shim does. The real fix is a multisampled-depth variant of Aurora's depth conversion pipeline
(`tex_copy_conv.cpp`: `texture_depth_multisampled_2d`, `textureLoad(depth, coord, 0)` reading sample 0, bound when `msaaSamples > 1`, as `snapshot_depth` already does for the depth snapshot); it
only pays off together with an implementation of `GXSetZTexture`.

## Self tests (`--selftest`)

`port_selftest_effects.c` (all pass; the whole selftest: 0 failures, see the numbers below):

* the module table: not empty, z310 in it, a lookup of a module that is not in C finds nothing, names match `(kind, id)` and archive letter, every entry has
  its pointers, names and `(kind, id)` and entry points are unique, every work struct fits 0x8000 bytes on the host;
* texture handles (NULL is 0, distinct, stable, translate back, a number never issued is NULL) and the work areas (all four below 4 GB, 32-byte aligned, 0x8000 apart);
* a scripted effect through the loader (z310, the black fade): load, start in a slot, the create call clears `{phase, alpha}` in the slot's work area,
  alpha rises by 8 per tick up to 0x80, then phase 1 and result 1, a pause request is taken and the paused slot still gets its entry call, the console's arena
  area of the slot is untouched, stopping the slot runs `on_end` once, the module goes idle, linked again, idle, and is unloaded;
* every module: with the battle's effect textures loaded (`Texture/4_battle/battle_effect.tpl`; without them the chain modules return early from their create
  call and tick an unset area), a camera, and the prim buffer rewound like a frame start, each module is created, ticked 12 times (or until it ends) and stopped
  in a private canary-filled work area in the low 4 GB: no crash, nothing written past the 0x8000 bytes, nothing passed to the game that is not a handle
  it issued. 30 modules touch bytes after the end of their typed work struct (the sub-areas that follow it by design, for example the orb set after the
  chain top); the highest byte any module touched is 0x4126 (b032);
* the camera (2026-10-14, "Camera shake modules"): the nine camera-shake modules that are in C run to their end with the 3D camera selected (`fn_80094460(0)`, as the scene's update has it) and neither the 3D nor the
  HUD camera's eye and interest may differ afterwards; a negative check starts b111 with the HUD camera selected and ticks it in the 3D pass, which must put the HUD camera's pose on the 3D camera (4 checks).

The existing effect test (the stub) forces the stub for the module it uses, so it keeps its meaning when b005 gets C.

## Tools

* `port/tools/gen_effect_modules.py` (configure time; `--list` prints the complete modules).
* `port/tools/effect_views.py --build-dir <cmake build dir> [--modules b012 ...] [--jobs 8] [--out report.txt]`: the view check described above, the
  stack-overrun check, and a layout comparison of every effect struct between i686 and x86_64 (`0 ... differ` is the goal; 104 modules take about 4 minutes
  on 4 jobs). Run it after the decomp lane completes modules.
* `PORT_FX_GALLERY` (above) and, in the worker tools folder, `seeds.sh` (battle demo over a range of seeds), `sheets.py` (contact sheets of the gallery shots),
  `table.py` (the table below from the logs), `wavdiff.py` (two audio dumps second by second), `gc_check.sh` (the GameCube compile comparison).

## Results

| Test | Result |
|---|---|
| `--selftest` | 0 failures; the effect part is 36 checks (the whole selftest: 552 checks passed before this branch, 588 now, 0 failures, three runs in a row) |
| Gallery (`PORT_FX_GALLERY`, battle demo seed 3 and 5, 150,000 frames) | all 104 modules started in a real battle and ended by themselves after 72 to 280 frames (z310 is a fade that never ends: stopped at 400); no crash, no stack-cookie failure; 6 were interrupted when the demo battle ended and re-run |
| Battle demo seeds 1 to 12 (4,300 frames each, trace on) | no crash; 16 different C modules (b046, b167, b055, b067, b061, b050, b058, b103, b065, b076, b062, b056, b142, b113, b101, b098) and 8 stub modules started, 6 to 10 effect starts per run |
| `playability_flows.py win` | passes: mission 1 won through its 10 battles into the map of mission 2, 33,742 frames, 65 effect starts from 11 C modules (b038, b039, b054, b061, b064, b066, b073, b081, b103, b144) and 11 stub starts. Before the `fx_blur_step` fix it crashed in the first battle (b081) |
| Soak (`playability_flows.py soak --frames 40000 --chaos 0.3`, muted, unpaced) | 48,152 frames (29,179 in battles, 10,281 on the map), random input at chance 0.3: no crash, the game is still running; 75 effect starts, 58 of them from C modules (b144, b081, b038, b039, b103, b066, b054, b061, b064, b073) |
| Hit sounds | the battle demo with `PORT_SEED=1`, `--audio-wav`, C effects against `PORT_EFFECTS=stub`: 29 against 2 sound voices started (`PORT_TRACE_SND=1`); the two dumps are identical in 122 of 143 seconds and the other 21 seconds (seconds 86 to 88, 92 to 97, 113 to 115, 131 to 136, 139 to 141: the attacks) have sound in the C run (rms 1,400 to 8,600) and silence in the stub run. So `fn_800A88F0`'s event and the cues it guards work |

Screenshots: `%LOCALAPPDATA%/Temp/ps/reference/effects_review/` (game content, not committed): `gallery/<module>_<n>.png`, `sheets/sheet_NN.png` (6 modules
per sheet, three shots each), `c1/` and `s1/` (the demo with C effects and with the stub at the same frames: the C run shows the white impact flash and
the dust, the stub shows nothing).

## Status per module

"Gallery" is the number of game frames the module ran after its start in the battle gallery before it ended itself. "Play" is how often it started in the
battle demos, the win flow and the soak (counts of the runs of 2026-10-10; 24 of the 104 modules were seen in play, "not seen" means that only the gallery
has run it). "Picture" is by eye on the PC against what the module is meant to be (a contact sheet per six modules, no Dolphin): every module draws something
that looks like an attack effect; the notes list the ones that need another look.

| module | gallery: frames until it ended | seen in play (starts) | picture on PC | note |
|---|---|---|---|---|
| b000 | 181 | not seen | effect drawn |  |
| b001 | 153 | not seen | effect drawn |  |
| b003 | 233 | not seen | effect drawn |  |
| b008 | 161 | not seen | effect drawn |  |
| b012 | 177 | not seen | effect drawn |  |
| b014 | 120 | not seen | effect drawn |  |
| b018 | 166 | not seen | effect drawn | first shot: black band under the arena floor (camera at the floor's edge?) (2026-10-11: not a depth copy; see "MSAA and depth copies") |
| b020 | 119 | not seen | effect drawn |  |
| b021 | 159 | not seen | effect drawn |  |
| b024 | 124 | not seen | effect drawn |  |
| b029 | 178 | not seen | effect drawn |  |
| b030 | 139 | not seen | effect drawn |  |
| b032 | 191 | not seen | effect drawn |  |
| b033 | 193 | not seen | effect drawn |  |
| b034 | 171 | not seen | effect drawn |  |
| b036 | 174 | not seen | effect drawn |  |
| b037 | 144 | not seen | effect drawn |  |
| b038 | 146 | 16 | effect drawn |  |
| b039 | 73 | 14 | effect drawn |  |
| b041 | 150 | not seen | effect drawn |  |
| b042 | 280 | not seen | effect drawn |  |
| b043 | 226 | not seen | effect drawn |  |
| b044 | 98 | not seen | effect drawn |  |
| b046 | 133 | 9 | effect drawn |  |
| b047 | 80 | not seen | effect drawn | black ground band in the later shots (camera low over the sand, ground not drawn below the horizon?) (2026-10-11: not a depth copy; see "MSAA and depth copies") |
| b049 | 80 | not seen | effect drawn | black ground band, as b047 (2026-10-11: not a depth copy; see "MSAA and depth copies") |
| b050 | 80 | 6 | effect drawn | black ground band, as b047 (2026-10-11: not a depth copy; see "MSAA and depth copies") |
| b051 | 80 | not seen | effect drawn |  |
| b052 | 98 | not seen | effect drawn |  |
| b054 | 82 | 16 | effect drawn |  |
| b055 | 80 | 7 | effect drawn |  |
| b056 | 78 | 2 | effect drawn |  |
| b057 | 94 | not seen | effect drawn |  |
| b058 | 75 | 8 | effect drawn |  |
| b059 | 100 | not seen | effect drawn |  |
| b060 | 128 | not seen | effect drawn |  |
| b061 | 78 | 17 | effect drawn |  |
| b062 | 80 | 4 | effect drawn |  |
| b063 | 80 | not seen | effect drawn |  |
| b064 | 90 | 5 | effect drawn |  |
| b065 | 77 | 3 | effect drawn |  |
| b066 | 76 | 13 | effect drawn |  |
| b067 | 82 | 6 | effect drawn |  |
| b068 | 80 | not seen | effect drawn |  |
| b071 | 82 | not seen | effect drawn |  |
| b072 | 78 | not seen | effect drawn |  |
| b073 | 145 | 3 | effect drawn |  |
| b074 | 130 | not seen | effect drawn |  |
| b075 | 85 | not seen | effect drawn |  |
| b076 | 90 | 2 | effect drawn |  |
| b077 | 103 | not seen | effect drawn |  |
| b080 | 140 | not seen | effect drawn | no visible change in the three shots (a screen-copy blur: needs a closer look) |
| b081 | 110 | 15 | effect drawn | blur: the screen-copy path (it crashed on its first real run, fixed: fx_blur_step) |
| b083 | 78 | not seen | effect drawn |  |
| b086 | 92 | not seen | effect drawn |  |
| b087 | 148 | not seen | effect drawn |  |
| b089 | 118 | not seen | effect drawn |  |
| b090 | 140 | not seen | effect drawn |  |
| b092 | 211 | not seen | effect drawn |  |
| b094 | 110 | not seen | effect drawn |  |
| b095 | 90 | not seen | effect drawn |  |
| b098 | 154 | 1 | effect drawn |  |
| b101 | 147 | 1 | effect drawn |  |
| b103 | 81 | 13 | effect drawn |  |
| b104 | 140 | not seen | effect drawn |  |
| b108 | 102 | not seen | effect drawn |  |
| b109 | 76 | not seen | effect drawn |  |
| b111 | 78 | not seen | effect drawn | (2026-10-14: the black ground band and sky strip of the first gallery were the camera-shake harness mistake, "Camera shake modules"; started with the 3D camera selected it is the console's picture) |
| b112 | 72 | not seen | effect drawn | (2026-10-14: the band of the first gallery was the camera b111 left behind, "Camera shake modules"; b112 does not move the camera itself) |
| b113 | 75 | 1 | effect drawn | (2026-10-14: as b112, the camera of the module before it in the gallery) |
| b114 | 150 | not seen | effect drawn |  |
| b116 | 219 | not seen | effect drawn |  |
| b119 | 185 | not seen | effect drawn | hand-written NonMatching draft: ran (ticks 185), nothing visible in the three shots |
| b121 | 118 | not seen | effect drawn |  |
| b127 | 183 | not seen | effect drawn |  |
| b131 | 90 | not seen | effect drawn |  |
| b133 | 111 | not seen | effect drawn |  |
| b134 | 101 | not seen | effect drawn |  |
| b135 | 171 | not seen | effect drawn |  |
| b139 | 200 | not seen | effect drawn |  |
| b140 | 150 | not seen | effect drawn |  |
| b142 | 154 | 1 | effect drawn |  |
| b144 | 100 | 20 | effect drawn |  |
| b145 | 150 | not seen | effect drawn |  |
| b146 | 175 | not seen | effect drawn |  |
| b148 | 88 | not seen | effect drawn | (2026-10-14: the camera was the HUD camera's pose, "Camera shake modules"; fixed) |
| b153 | 171 | not seen | effect drawn |  |
| b154 | 78 | not seen | effect drawn |  |
| b155 | 100 | not seen | effect drawn |  |
| b156 | 141 | not seen | effect drawn |  |
| b158 | 136 | not seen | effect drawn |  |
| b165 | 111 | not seen | effect drawn | (2026-10-14: as b148, fixed) |
| b166 | 130 | not seen | effect drawn |  |
| b167 | 131 | 12 | effect drawn |  |
| b168 | 131 | not seen | effect drawn |  |
| b169 | 131 | not seen | effect drawn |  |
| b170 | 161 | not seen | effect drawn |  |
| b171 | 161 | not seen | effect drawn |  |
| b172 | 181 | not seen | effect drawn |  |
| b173 | 181 | not seen | effect drawn |  |
| b174 | 80 | not seen | effect drawn |  |
| b175 | 121 | not seen | effect drawn |  |
| b176 | 152 | not seen | effect drawn |  |
| z310 | never ends (fade) | not seen | effect drawn | the black fade never ends by itself (as designed); shown at 400 frames |

## What is not verified

* **Dolphin**: nothing was compared against the console's picture. The Dolphin run needed for it opened its render window and a first-run statistics dialog on
  the main monitor instead of monitor 2 (its `[Display]` position keys were ignored), so it was stopped after about 15 seconds and not tried again; the frames
  from the earlier lighting comparison (`reference/dolphin_frames`) show no effects. The picture of each module was judged by eye on the PC only.
* Timing of a hit against the animation (the effect's apply-at-once path is gone, so the hit now lands when the effect says; looked right in the shots, not measured).
* The 129 modules that are not complete still run as the stub.
* Modules with `arg` other than 0 (the gallery starts every module with variant 0 and the masks `0x100` / `0x1`); the battle demos and flows use the real ones.
* A real mouse or a human at the keyboard: not relevant here; the runs were scripted.

## Open problems for the decomp lane (module, function, symptom, suspected cause)

1. **b047, b049, b050, b111, b112, b113 (and the first shot of b018)**: in the later shots the lower half of the picture is black below a pale horizon line, with
   cloud puffs over it. Suspected: the effect moves the camera very low (a dash or charge) and the ground is back-face culled, which may be how it looks on the
   console too (the same `fx_*` sprite bodies, the camera calls in `_unresolved`); compare with Dolphin before touching the C. **Resolved (2026-10-14): not a module bug. The gallery started the modules with the HUD camera selected; the camera-shake modules saved its pose and put it on the 3D camera, and the modules after them in the gallery inherited that camera. Started inside the scene's update (as the battle does) every module keeps the camera above the ground, "Camera shake modules".**
2. **b080** (`fn_204_B78`, `fx_blur_step`, the screen-copy blur): no visible change in the three shots. The code path runs (it crashed before the fix). Check the draw with a
   closer shot at the middle of the effect. **Done (2026-10-14): it draws a glow like the console's, see "Console comparison".**
3. **b119** (hand-written draft): runs 185 frames, nothing visible in the three shots. **(2026-10-14: it draws a white-blue puff at tick 90 to 140 on both console and PC.)**
4. **b148, b165**: the third shot is an empty forest or beach (the camera left the monsters). **Resolved (2026-10-14): the same gallery mistake as item 1, "Camera shake modules".**
5. **Chain modules (b001, b003, b127)**: when `CH_INIT` fails because a texture is missing (the effect texture file is not loaded) the create call still
   returns 0 and the orb area stays unset, so the first ticks read an uninitialised area. The console has the same code path; it never happens in a battle because the
   file is loaded. Only the self test hit it.
6. **Done (effect run 7, 2026-10-11, `run7/scan_r3.py`):** a scan of 2,718 call pairs found one more case in `fx_blur_step` (the model slot of
   `fn_800AE52C` passed to `fn_80097990`, fixed); `docs/effect-lib.md`, "Findings of the seventh C run". Original text: **`equiv_check` does not see an argument that the original takes from a result left in r3** (the `fx_blur_step` NULL). Worth a pass over the module bodies for
   calls whose arguments are a literal NULL or 0 right after a call whose result is not used (the same grep found no other site in `src/effect` and `src/game`).
7. **Done (effect run 7, `run7/scan_frames.py`):** no other scratch smaller than a view passed to it; 158 bodies keep the known 16-64 byte stack holes. Original text: Stack frames of the shared bodies that pass a stack scratch to bigger typed views: `effect_views.py` reports the views, but only a frame size from the asm
   tells the real size (the two fixed above came from there). Any new body of that shape should be compared with its `stwu` and the `addi rN, r1, K` of the scratch.
8. The effect texture file is loaded by the battle scene; a module started outside a battle (the gallery needs one) gets NULL textures.

## Console comparison (2026-10-13/14)

Dolphin against the PC port on the title's battle demo, with the effect started on both sides at the same point. Evidence (game content, never committed) in
`%LOCALAPPDATA%/Temp/ps/fbkref_review/` (`dol_burst_all.png`, `dol_b111_b112_b138.png`, `dol_b111_m1b.png`, `dol_b080_rows2.png`, `b080_glow.png`,
`pc_burst_b097_b119.png`, `pc_b111_zoom.png`, `pc_b097_zoom.png`, `dol_a1s1_zoom.png`, `pc_a1_zoom.png`, `dol_a1_slots.png`); raw frames in `ps/fbkref_dol_out/` (console) and
`ps/fbkref_pc/` (PC). Tools (main checkout, gitignored): `build/cw/worker_tools/dolphin_ref/` (`mkpatch.py`, `dolrun.py`, `pcrun.py`, `seedscan.sh`, `rows.py`,
`medsheet.py`, `sharp.py`, `dpair.py`, `cmpdir.py`, `pcdiff.py`, `chain.sh`, `chain_slots.sh`).

### Steering the console (recipe that works)

`mkpatch.py` writes a Dolphin `GameSettings/GYFEA4.ini` of `[OnFrame]` RAM patches; `dolrun.py` puts it into a copy of the guarded launcher's `template/` (frame dumps on,
every 3rd 640x480 dump kept; one dump is one game frame, about 20 dumps per second of wall time, so a run that must reach dump 2700 needs 150 s or more).

* **Demo steering** (`fn_800CE854`, each `lwz rN, X(r1)` of the four `HSD_Rand` results replaced by `li rN, value`): `0x800CFA44` mission, `0x800CFAE0` army slot,
  `0x800CFB30` arena, `0x800CFB70` time of day. Two runs with the same patches are pixel-identical for the first 2,300 battle dumps; the battle starts at about dump 2200.
  PC `PORT_SEED=5` is arena 5, dusk, mission 1; PC seed 13 is arena 1, day, mission 0, army slot 1 (the console's slot 1 shows the same monsters; the port does not print the slot).
  `seedscan.sh FROM TO` lists seed, arena, mission and time of day of the PC demo (seed 13 = arena 1 day, 7 = arena 8 day, 3 = arena 1 night, 4 = arena 2 day).
* **Starting a module** (`--effect KIND:ID --effect-after N`, kind 0 = `bNNN`, 1 = `zNNN`): a code cave at `0x80001900` with its variables at `0x80002F00`, entered
  from `fn_800BA268`, a leaf `void` function the battle calls every tick (its first instruction, `lis r3, 0x801C`, is re-executed at the end of the cave). Two things made the
  first attempts fail and are the lessons. (1) The hook must be in code that has **never run before the patch is applied**: Dolphin's `[OnFrame]` patch is installed on the first frame, and a function
  that already ran (the empty `fn_8009D9A4` that `main` calls every frame) keeps its stale JIT block, so the cave never ran. (2) The console loads a module **asynchronously**
  (`fn_800A90AC` only queues the DVD read; the PC reads synchronously), so the create call (`fn_800A8D74`) must come a few ticks later, when `fn_800A9504(kind, id)` returns a module:
  phase A calls `fn_800A87E4(-1,-1)` (nothing running) and `fn_800A90AC(kind, id, 1, 0)`; phase B (6 ticks later, polling) calls `fn_800A8D74(kind, id, arg, 0x100, 1)`, the same masks as
  `port_fx_gallery.c`. `--effect-after 60` starts it 60 battle ticks in (dump 2373 on the arena-5 demo).
* While a module runs, the demo's script waits (the battle checks `fn_800A87E4`), so runs with an effect leave the control run's timeline at the start. Runs of **different modules
  share the same battle state**, so one run against the others (or a per-pixel median of several: `medsheet.py`) isolates the module's own drawing; this is how the
  module-specific bursts below were told from the battle's own orange hit cloud, which appears in every run.
* 14 Dolphin launches in this session, 4 guard moves (the render window appeared at 632,254 on monitor 1 for about 0.25 s and was moved to monitor 2 by the guard); no stop by the guard, no leftovers.

### Verdicts

1. **b080, b097, b119 draw on the console, and on PC too.** The earlier PC verdict "b097 and b119 show nothing" came from the gallery's shots at 12, 30 and 60 ticks: the visible
   part of these modules is at about tick 90 to 130.
   * **b080** (screen-copy glow): console and PC both show a faint glow around the attacker and a bluish haze on the floor from the first ticks on (mean brightness +2 to +3 on the console, +1.5 on PC;
     `b080_glow.png` shows the same rim light and floor haze on both, no change of sharpness on either), then a white starburst and an orange cloud at tick 93 to 130 (PC: a flash with a violet streak at tick 101). Same.
   * **b119** (hand-written draft): at tick 90 to 140 the console shows a puffy white-blue explosion at the target; the PC shows the same kind of picture at the same ticks (`pc_burst_b097_b119.png`).
     The draft draws what the console draws; exact shape and timing not measured.
   * **b097**: the console shows a large white flash (tick 99), then a white sphere with a ring (tick 105) and a flat expanding ring with an orange cloud (tick 117 to 130). On PC the frames at those ticks
     show the attacker's close-up from a camera below the ground (see 2); the flash and ring are not in view, so the module itself is probably drawn but hidden by the camera problem.
2. **b111 and b097 differ on the PC; b112 and b138 do not. (Resolved 2026-10-14: the PC gallery started the modules with the wrong camera selected, see "Camera shake modules" below; in a natural battle b111 matches this console picture.)** On the console all of b111, b112 and b138 draw a module-specific burst with a dust trail (b111 white burst, b112 gold burst, b138 a beam of sparks and a
   burst) and **the camera stays above the ground with the ground drawn** (`dol_b111_m1b.png`, mission 1 like PC seed 5: a low wide ground-level camera, olive terrain in the lower 60 percent
   of the picture). On PC, b111 (and b097) show a close-up of the attacker from tick 27 on and then a camera **below the ground plane**: pale sky in the lower half, a dark band for the horizon, a tree
   trunk seen from underneath, the ground back-face culled (`pc_b111_zoom.png`). b112 and b138 on PC look like the console (no black half).
   * **Correlation:** the modules that read and restore the camera with the shake helpers `fn_800943E8`/`fn_80094298` (save eye and interest at init) and `fn_8009436C`/`fn_8009421C` (write them back with a y
     offset at the end of a 10-tick shake) are b014, b047, b070, b097, b111, b127, b148, b165, b166 (`grep -l fn_800943E8 src/effect`), and they are the modules with the PC symptoms (b047 and b111 black half;
     b148 and b165 "camera left the monsters"; b097 here). b112 and b138 are not in the list. b049, b050, b113 (black half in earlier runs) are not in it either; they may have another camera path and were not run on the console.
   * **Suspected cause (confirmed 2026-10-14, but in the harness, not the module; see below):** the saved eye or interest is wrong or stale on PC (`fn_800944B4(-1)` picks the camera by `g_cam_stack_depth`, `g_cur_model_cam` and `g_cur_cam_slot`, and the effect step runs inside
     the draw pass from the end of `fn_8009C110`'s function, `fn_800A8D9C(-1, -1)`), so the write-back at the end of the shake puts the battle camera at a bad pose, and the battle keeps it until its next cut. Next step for the decomp lane: print
     `fn_800944B4(-1)`, the saved eye and the camera's eye on PC at init, at shake start and at shake end for b111, and compare with the console camera at the same moment.
3. **Arena 1 by day, long thin shadows: the game's own look, with one open detail.** The console draws thin long shadows of staffs and spears (lines several body lengths long: `dol_a1s1_zoom.png`, a
   thin line running left from the robot's shadow at dump 2403 and 2439) and compact shadows for bodies (dragon, mantis, robot). The PC shows the same (`pc_a1_zoom.png`: short body shadows at 2370, the same thin lines at 2490).
   The one PC shot with a long **wedge** (a black band about three body heights long from the purple mage towards the upper left at game frames 2490 and 2610, high wide camera, the mage far from the dragon and the mantis)
   has no console picture at the same camera; the console's high wide shot (dump 2439) has the monsters in a different spread and its shadows are shorter. Likely the shadow camera's rectangle growing with
   the monsters' spread (`frame-rate.md` "Shadows"), which is the game's own; not proven. The dusk long shadows (arena 5) match (earlier worker).
4. **Side findings.** The console's battle demo waits while any effect runs, so effect runs always look slower than the control. The orange hit cloud in every console run is the battle's own (the
   hit the demo plays when its script resumes), not a module. PC gallery runs are not repeatable at pixel level (3,000 to 4,000 pixels differ between two runs before the effect starts).

## What the comparison did not cover

Only b080, b097, b111, b112, b119, b138 on the console, one arena and time of day each; shapes and timings were compared by eye and by brightness and sharpness traces, not pixel by pixel (the two
sides have different clocks and the frames do not line up). The other modules of the black-half list (b047, b049, b050, b113) and b148 and b165 were not run on the console.

## Camera shake modules (2026-10-14): the "camera below the ground" was the gallery's mistake

**Cause.** Ten modules (b014, b047, b053, b070, b097, b111, b148, b160, b165, b166: `fn_800943E8(-1, &w->shake.eye)` in `src/effect`; b127 does the same through its chain init but with slot 0, so it is not exposed)
save the camera's eye and interest in their create call, shake the camera for a number of ticks from some frame on and write the saved pose back when the shake ends (`fn_8009436C`/`fn_8009421C` with slot -1). With slot -1
the game's helper `fn_800944B4(-1)` picks "the camera in use": the HSD current camera while a camera is pushed, else the model camera while one plays, else `g_cur_cam_slot`. The game starts an effect inside the scene's
update (`fn_8009C268`, inside main.c's `if (fn_80094460(0))`), where `g_cur_cam_slot` is 0, the 3D camera. The gallery (`port_fx_gallery.c`) started modules from the top of `port_run_game`'s frame, where the last frame's 2D
pass has left slot 1, the HUD camera, selected. So the camera-shake modules saved the HUD camera's pose (eye (0, 0, 0.1), interest (0, 0, 16384): the origin of the arena at ground level, looking along +z), and the write-back,
which runs in the 3D pass (slot 0 current), put that pose on the 3D camera, with the shake's y offsets in between. The battle keeps a camera until its next cut, so **every module run after one of these in the gallery inherited
the broken camera**: that explains the black or pale lower half of b049, b050, b112, b113, b138 (none of them is in the list), the first shot of b018, and the camera that "left the monsters" (b148, b165). The recovered C is
right: b097's asm calls `fn_800943E8` at 0x18C in the `cmd >= 0` branch exactly as the C does, and the saved pose (`FxCamShake`, two `Vec`) has no pointers, so no 64-bit layout problem is involved.

**Evidence** (trace lines from a temporary `PORT_TRACE_CAM` print in `camera.c`, not committed). Gallery, seed 5, before the fix, b111 at game frame 3278: `GET eye slot -1 cobj S1 ... (stack 0, model -1, sel 1) vec (0.00 0.00 0.10)`,
`GET interest ... vec (0.00 0.00 16384.00)`, then at the shake `SET eye slot -1 cobj S0 ... vec (0.00 -8.40 0.10)`. After the fix (3D camera selected at the start) the saved pose of the same modules is the battle camera's
(-52.6 38.9 149.2 / 0 15 0) and the last write-back equals it to 0.000 (b014, b047, b097, b111, b165, b166; the traces of b070 and b148 were checked by hand). Every effect start made by the game's own code (46 in one 30,000-frame gallery run
that sat in battles, and all 76 of the mission-1 win flow of `playability_flows.py win`, event scripts included) saw camera slot 0, stack depth 0 and no model camera.

**Natural check.** `PORT_FX_FORCE_B=<n>` (see "Using it") makes every monster's basic attack run module b`<n>` through the battle's own start path. Seed 5, 17 modules (b014, b018, b047, b049, b050, b053, b070, b097, b111,
b112, b113, b127, b138, b148, b160, b165, b166), game frames 2296 to 2488: the camera stays above the ground with the ground drawn, the effect is visible, and the battle's own camera move takes over afterwards. b111's picture
(white burst with purple rays, a dust trail at the target, sparks) is the console's of `dol_b111_m1b.png` (a different arena and time of day: the console run was a code-cave start in arena 5 at dusk, the PC run the natural
attack in arena 1). The before/after sheets of the gallery (`PORT_FX_GALLERY_HUDCAM=1` against the default) and the natural rows are in `%LOCALAPPDATA%/Temp/ps/fbkcam_run/` (`ba1.png`, `ba2.png`, `ba3.png`, `nat1.png`,
`nat2.png`; game content, not committed).

**What the modules do to the camera (code facts).** The saved pose is the camera's at the module's *start*. If the battle moves the camera during the effect (its own timed moves, `fn_800B9698` -> `fn_80093C50`), the end of
the shake puts the camera back at the start pose (seen with b097 while a natural attack overlapped it in the gallery: the eye jumped back from (-120.9, 78.0, 83.8) to (-52.6, 38.9, 149.2)). The console runs the same code;
the battle waits for the effect it started, so a natural attack does not move the camera meanwhile. Compared with the console only for b111.

**Fixes (port side only, no decomp file touched).** (1) The gallery selects the 3D camera for the start call (`fn_80094460(CAM_SLOT_3D)`, then puts the previous slot back). (2) `fn_800A8BA8` prints the camera state in the
`PORT_TRACE_EFFECTS` start line and warns once when an effect starts with another camera than the 3D one selected (not while a camera is pushed: the event script's draw pushes one). (3) Self test
(`port_selftest_effects.c`, `test_camera_restore`): the nine listed modules run to their end with the 3D camera selected and neither camera's pose may differ afterwards; a negative check starts b111 with the HUD camera
selected, ticks it in the 3D pass and requires that the 3D camera got the HUD camera's pose (so the check can fail). b160 is not in the run to the end: with no battle behind it `fx_cbolts_step`'s `(rand() >> 4) % n` has
`n == 0` (both ends of a bolt at the same point: `fn_800ACE40` finds no handle) and traps on the host, where the console's `divw` by zero does not trap. It does not happen with valid handles (the gallery ran b160 in a battle),
but it is a divide that would crash the PC build if a bolt's ends ever coincided.

## Immediate GX in the module self test (2026-10-14, effect run 12)

The flare modules (b035, b048, b096, b151: `fx_flare_draw`) grab the screen into texture slot 3 unconditionally (`fx_quad_texture` mode 4: `fn_8009F260`,
colour/alpha/Z state changes, `fn_8009FE20`'s full-screen prim, which `fn_800A0C3C` draws at once). Those are GX writes into Aurora's FIFO, not queued prims. In a
battle they run inside the frame; `test_every_module` runs the modules before the first frame, so the commands piled up and Aurora's FIFO thread died at the
first real frame (`Ignoring nested GX_CMD_CALL_DL`, `FATAL: unsupported primitive type 192`; found by skipping modules: every module with `fx_flare_draw` failed, b082 did
not). The test now calls `port_fifo_discard()` after each module (nothing is published before the first frame, so Aurora allows it). The module bodies are fine in a
real battle (gallery: b035, b048, b082, b096, b151 start and end, no crash).

`fn_80097990` (draw a model slot into a screen copy) returns the texture it drew into; `fx_flare_draw` stores it in a 32-bit `GameTexBuf*` member, so the prelude
redirects it (`port_fx_model_tex`) to hand out a texture handle like `fn_8008FC84` and `fn_8009786C` do. Without it the upper half of the pointer was lost.
