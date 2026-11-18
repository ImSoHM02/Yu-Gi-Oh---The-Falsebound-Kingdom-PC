# Effect modules on PC

The attacks, spells and hit flashes of a battle are code in 233 relocatable modules (`effect/B_MODULE.MRG`, `Z_MODULE.MRG`). The decomp
rewrites them as C (`decomp/src/effect/<module>.c`, shared bodies in `decomp/src/effect/lib`, `decomp/docs/effect-lib.md`); the console loads one of them into the arena
with `OSLink` and calls `prolog`, the effect entry and `epilog` through offsets in its REL header. On the PC the loader is
`src/effect_module_host.c`, and **every module whose C is complete runs its own decompiled code** (104 of the 233 on 2026-10-10, 111 after effect run 7 on
2026-10-11: the ones `decomp/tools/module_bodies.py --status` shows with `none 0`; the 7 new ones are b006, b013, b143, b162, b163, b181 and b182). The others keep the old stub: their entry reports "finished" at once, so the battle
applies the hit immediately without a picture and without the hit sounds (`effect_slot_status` is what guards those, `audio.md`).

**State on 2026-10-29:** all 233 modules have their decompiled C and run it on PC (the generator prints "233 complete modules, 0 not");
no module keeps the stub. The counts of 104 and 111 below, and "the 129 modules that are not complete" in "What is not verified", are of their dates.

Verified (everything below with the effects on, muted, `PORT_WINDOW_POS=2080,100`, a scratch card): all 104 modules start, tick and end in a
real battle without a crash (the gallery); the battle demo over seeds 1 to 12; `playability_flows.py win` (mission 1 won through all its battles,
33,742 frames); a soak; and the hit sounds are back (29 sound voices against 2 in the same demo). Not compared with Dolphin (see "What is not
verified").

## Using it

| | |
|---|---|
| `--effects c\|stub`, `PORT_EFFECTS=c\|stub`, `--set effects.mode=stub`, Enhancements tab "Battle effects" | the decompiled modules (default) or the stub for every module. Applies to the next module load (a module is chosen when `effect_module_load` loads it) |
| `PORT_EFFECT_STUB=b032,z061` | those modules fall back to the stub (bisecting) |
| `PORT_TRACE_EFFECTS=1` (Developer tab "Effect modules"; `2` adds every tick) | one line per module load and unload, effect start (slot, module, `C` or `stub`, arguments, result, and the camera state the start saw) and end (entry calls), with the game frame: `[effects] f2582 start slot 3 b062 (b062) arg 0 b 0x2 c 0x400 -> 0 (camera slot 0, stack 0, model camera -1)`. A module that starts with another camera than the 3D one selected prints one `warning` line (see "Camera shake modules") |
| `PORT_FX_GALLERY=<dir>` | developer tool, `port_fx_gallery.c`: runs the modules one by one inside a battle (use the battle demo, `PORT_SEED=<n> PORT_TURBO=1 --frames 150000`), takes three shots each (12, 30 and 60 frames after the start) into `<dir>/<module>_<n>.png` and prints one `[fxgallery]` line per module. `PORT_FX_GALLERY_MODS=b012,z310`, `_FIRST=<n>`, `_ARGS=<b>,<c>` (hex target masks, bit `side * 8 + monster`, default `100,1`), `_ARG=<n>`, `_MAX=<frames>`, `_AFTER=<n>` (game frames the battle scene runs before the first start, default 240), `_HUDCAM=1` (start the module with the HUD camera selected, the way the gallery did until 2026-10-14: reproduces the "camera below the ground" of the camera-shake modules), `_SHOTS=12,30,60,90` (the shot frames after the start, at most 16; default 12,30,60). A shot taken while Aurora still compiles pipelines is flagged (`[fxgallery] b000_1: taken while 39 pipelines were compiling`), and so is each module that had such frames: those pictures miss whole draws, so run the gallery a second time ("Effect look suspects"). Since 2026-10-30 the first module waits until Aurora's pipeline queue is empty (the starter pipeline cache's warm-up, `pipeline-seed.md`; at most 300 s), so the flag means pipelines the module asked for; `PORT_FX_GALLERY_WARM=0` starts at exactly `_AFTER` as before |
| `PORT_FX_FORCE_B=<n>` | developer tool (`effect_module_host.c`): every monster's basic attack (kind 0) runs the code of module `b<n>`, started by the battle's own code in its own context (target masks, camera, timing). The way to look at one module in a natural battle: `PORT_SEED=5 PORT_FX_FORCE_B=111`, first attack at game frame 2300 |

## Design

**Which modules.** `tools/gen_effect_modules.py` runs at CMake configure time (so a module that becomes complete joins the build by itself
when CMake reconfigures; the sources are configure dependencies). A module is complete when every `@text` marker of its source has a definition
and `_prolog`, `_epilog` and `_unresolved` are defined (the same rule as `module_bodies.py --status`, checked against it on 2026-10-10: 104 and 104;
it needs no disc). It writes into the build directory:

* `effect/<m>.c`: a wrapper per module that defines `_prolog`, `_epilog` and `_unresolved` as `fxmod_<m>_prolog` and so on and includes
  `decomp/src/effect/<m>.c` (the sources keep the retail names, `decomp/include/effect/effect.h`). The shared bodies are `static`; nothing else of the modules is
  global (`llvm-nm` on the library: only the 312 entry points and constants of the pools). No module has a writable static (every object of the
  library has an empty `.data` and `.bss`, checked with `llvm-readobj`), so the console's "a fresh image on every load" needs no copy: there is
  nothing to reset.
* `effect_modules_gen.c`: the table `{name, kind, id, prolog, epilog, entry, &work_size}` (`src/effect_modules.h`). The mapping is the one in
  `effect_module.c`: kind 0 is `B_MODULE.MRG` (names `b<id>`), kind 1 is `Z_MODULE.MRG` (`z<id>`), kind 2 would be `E_` (no such file on the disc), `id` is
  the slot number and the 3-digit part of the module name. `work_size` is `sizeof` of the struct that `_unresolved` takes.
* `effect_layout_asserts.c`: compile-time asserts of the layout rules below (21 pool types with their console sizes, 4-byte texture pointers).

**The loader** keeps `effect_module.c`'s whole state machine and API (it is a transcription: module entries FREE / LINKED / IDLE with eviction by priority,
four slots, `EFFECT_CMD_*`, the published arguments of `effect_get_arg_c` / `effect_get_arg_b`, delay, pause, `on_end`) and changes what a module is: a
`PortEffectModule` from the table, or the stub. A module is "loaded" the moment it is requested (no `OSLink`, no read of the `.MRG`, no `.bss`
block). The prolog runs for the first effect of a module and the epilog (`_epilog` releases the effect's light slots) when its last effect ended,
as on the console. The work area of slot `j` is the console's `arena + 0x148000 + j * 0x8000` in size and alignment (32 bytes) but lives in the
low 4 GB (below). The game never looks at the area. A module whose work struct would not fit 0x8000 bytes is refused (stub) with a message;
the largest is b032 with 0x4128 bytes of 0x8000.

## Layout: the effect structs keep the console layout

**The problem (found with `tools/effect_views.py`).** The effect sources were laid out for 32-bit pointers. The work area of a module is seen
through several struct types at once: the top-level work struct, "host" and "scratch" views made of the few fields a body uses and `u8 padN[]` fillers whose
sizes are console offsets, and pool entries copied around. A pointer member (`GameTexBuf* tex`, about 750 of them) is 4 bytes there and 8 on x64,
so two views that do not have the same pointers before a field put that field at different offsets, and one view then reads what the other wrote
somewhere else. The tool lays the leaves of each cast pair over each other in the console layout (clang's record layouts for i686 and x86_64) and
checks that they alias at the same byte on x64: **227 of 638 struct views disagreed, in 25 modules** (the grid, chain, beam, funnel, scr and rib
families: b000, b001, b003, b008, b012, b032, b033, b034, b036, b038, b042, b043, b073, b092, b127, b133 to b135, b139, b146, b156, b170 to b173).

**The fix: no pointer member is 8 bytes.** Every pointer member of an effect struct is 32 bits wide on the PC, so every view has the console's layout
by construction (and so does every future module, and the literal offsets of the sources hold):

* Texture pointers (the 750): `include/port_effect_prelude.h` is force-included before every effect translation unit (not before the game's).
  After the game headers it does `typedef GameTexBuf __attribute__((address_space(271))) PortFxTexObj; #define GameTexBuf PortFxTexObj`, which is clang's
  `__ptr32 __uptr`: `GameTexBuf*` is 4 bytes everywhere in the effect sources (members, parameters, locals), stored truncated and loaded
  zero-extended. **The value is a handle, not an address**: a module gets a texture from `asset_get_image` (the asset's `TplDescriptor`) or `fx_tex_slot_get` (a
  render texture), keeps it, compares it with NULL, copies it and hands it back to the game, never looking inside (checked: no `->` on a texture in
  `decomp/src/effect`). The prelude redirects those functions and the three that consume a texture (`prim_set_tex_keep_mode`, `prim_set_tex`, `efb_tex_capture`) to
  inline wrappers that translate with `port_fx_tex_handle` / `port_fx_tex_real` (`effect_host.c`: a table of up to 8192 game pointers, handle =
  `0x100000 + 16 * index`, not an address that is mapped, so a module that did look inside would fault at once). A number that was never issued
  becomes NULL, is counted (`port_fx_tex_bad_count`) and printed (the first 8). No source edits.
* The other pointer members are `u8* table`, `FxHist* hist`, `FxTail2* tails` in `decomp/include/effect/lib/fxlib.h` (8 declarations, marked `FX_P32`:
  `__ptr32 __uptr` under `TARGET_PC`, empty otherwise). They only ever point into the module's own work area (`w->noise`, `w->hist`; `gen_effect_modules.py`
  checks at configure time that every store into such a member has the form `... = w->...` and fails the configure otherwise), so the work areas are in
  the low 4 GB.

**How "below 4 GB" is guaranteed, and what happens when it is not.**

* The only real addresses stored in 32-bit members are inside the work areas. They come from one block of 0x40000 bytes that `effect_host.c` reserves at
  a fixed address between 0x10000000 and 0x70000000 (`VirtualAlloc`, tried in 16 MB steps; the result is checked to end below 0x100000000). The block
  holds the four slot areas (32-byte aligned, 0x8000 apart) and the self test's private area. If no such address can be had the process prints
  `[effects] no memory below 4 GB: the decompiled effect modules are not used` and every module is the stub (it fails loudly and safely, it never
  runs with truncated pointers). `effect_start` checks the area again at every effect start and refuses the start (`work area ... is above 4 GB`) if it were not.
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

Checked by compiling every `decomp/src/effect/*.c` with the GameCube compiler (`mwcceppc` GC/1.3.2, the flags of `build.ninja`, the main checkout's tools read only,
`gc_check.sh` in the worker tools) and comparing with the main checkout's objects: **213 of 233 objects are byte-identical**; the 20 that differ are exactly
the modules that include the three bodies fixed below (none of them is a matched unit: a function that matches could not contain the bug). The decomp
gate was run in the worktree (with copies, not junctions, of `decomp/orig/`, `build/compilers`, `build/tools`, `build/binutils` and `build/GYFEA4` from the main checkout):
`rm -f build/GYFEA4/ok; python decomp/configure.py && ninja -j4` prints `233 files OK` and `build/GYFEA4/main.dol: OK`. The only tracked file it rewrote was
`decomp/docs/progress/progress.svg` (the fuzzy-match figures moved with the three fixed bodies); it was not committed, the orchestrator's routine regenerates it.

| File | Change | Why |
|---|---|---|
| `decomp/include/effect/lib/fxlib.h` | `FX_P32` macro (`__ptr32 __uptr` under `TARGET_PC`, empty otherwise) on 8 pointer members | 32-bit pointer members on the PC; same text for CodeWarrior |
| `decomp/src/effect/b119.c` | `void* tex[3]` is `GameTexBuf* tex[3]` with three casts at `asset_get_image` | b119's own struct held 8-byte texture pointers; same code on the console |
| `decomp/src/effect/lib/prim/fx_blur_step.inc` | `fx_tex_slot_get(3); efb_tex_capture(NULL, 0, 1);` is `efb_tex_capture(fx_tex_slot_get(3), 0, 1);` | **real bug**: the original passes the result of `fx_tex_slot_get` (still in r3) on to `efb_tex_capture`; the C passed NULL. It crashed the host in the first battle of mission 1 (b081), and `equiv_check` had not flagged it. Same asm as before for the console, one `li r3, 0` less |
| `decomp/src/effect/lib/funnel/fx_fn_update.inc` | `FxFnUpdScratch.pad10` 0x1000 -> 0x14D4 | the original frame has 0x14E4 bytes between the scratch (`addi r30, r1, 0x10c`) and the saved registers (`stwu r1, -0x1600`); the bodies it passes the scratch to write that far. A stack-cookie failure on the host (b000, b172, b173) |
| `decomp/src/effect/lib/funnel/fx_beam_step.inc` | `FxBeamScratch.rest` 0x6390 -> 0x63B0 | same, frame `stwu -0x65c0`, scratch at r1 + 0x200, saved registers at 0x65B0 (b008, b133 to b135, b156); the halo view is 0x6398 bytes |

`effect_views.py` lists, besides the views, every cast of a stack object to a bigger view (`OVERRUN RISK`); after the two fixes it reports only
`fx_fn_update` for `FxFnScratch` (0x2088 bytes, of which only the first 0x1088 are fields: its tail is `pad1088[0x1000]` padding), which is harmless.

## MSAA and depth copies (2026-10-11): why `graphics.msaa` 2x or more killed the battle demo, and what drops now

**Symptom.** With `graphics.msaa` at 2x, 4x or 8x the process died at game frame 2127 (the title's battle demo starting) with
`[FATAL: aurora::gfx;Depth tex copies from multisampled EFB targets are not supported]` (Aurora `lib/gfx/encoding.cpp`, `Log.fatal`, on the render worker
thread), then `abort`. MSAA off ran for hours.

**Who asks for the depth copy: not an effect module.** The caller chain (`port_gx_copy.c` logs it) is `efb_tex_capture <- tex_slot_capture <- model_pass_capture <- model_draw`, i.e. the
game's **model draw** (`model.c`): a model with a colour or blend effect (a fade, a transparency, a status colour: `blend_a != 0`, a colour other than 0x80808080, or a callback) is drawn
through the *capture pass*, which first copies the frame into the render textures of slot 1 (colour, format 4) and slot 2 (**depth, format 0x13 = `GX_TF_Z16`**: `tex_slots_init_scratch` creates the three
render textures 4, 0x13 and 5), draws the model, and composites. `model_pass_clear_quad` later restores the depth from slot 2 by drawing a screen quad with `GXSetZTexture(GX_ZT_REPLACE, ...)`.
The effect modules copy only slot 3 (the colour screen copy, `fx_blur_step`, `gfx_queue_tex_capture(3, ...)`); none of the 7 "black lower half" modules (b018, b047, b049, b050, b111, b112, b113) calls
any copy function except b111's colour copy (`fx_blur_step`), so **that black half is not a depth-copy problem** (the earlier gallery shots were taken with MSAA off). A new gallery run on
2026-10-11 (MSAA off, 4:3, battle demo seed 5 = arena 5, dusk, `PORT_FX_GALLERY_MODS=b018,b047,b049,b050,b111,b112,b113`, sheet `fbkfix_review/black_half_modules.png`) did **not** reproduce a black lower half
in b018, b047, b049, b050 or b113 (the ground is drawn under the effects). In b111 and b112 the lower half of the picture is a flat pale pink band under the cliff, with the cliff's pole standing in it:
the camera of those two effects is low, at or below the ground plane of that arena, and what shows is the sky-coloured far side, not black. So the "black band" of the first review may have been this
low camera in a darker arena (beach, forest). It is not the shadow-map edge strip of `lighting.md` cause 5 either (the gallery's framebuffer is an exact 1280x960). **Resolved 2026-10-14: that low camera was the gallery's own mistake, not the modules' ("Camera shake modules" below).**

**What the player loses by the fix: nothing visible today.** Aurora's `GXSetZTexture` is an empty stub (`lib/dolphin/gx/GXTev.cpp`, `// TODO`), so the saved depth is
read by nothing: the restore quad draws at the far plane whatever slot 2 holds, with MSAA off and on. The proof: with `PORT_SKIP_DEPTH_COPY=1` (drop the depth copies with MSAA off too) the
battle demo (seed 15, paced, frames 2160 to 2700 every 20th: 28 screenshots, 90 copies dropped, the first at game frame 2158) is pixel-identical to the same run without it (`pixcmp.py`). MSAA off against MSAA 8x with the copy dropped differs only by anti-aliasing (`fbkfix_review/msaa_off_vs_8x.png`). If Aurora ever implements Z textures, the depth copy matters and the multisampled
variant below is then needed.

**The port-side fix** (`src/port_gx_copy.c`): the shim `<dolphin/gx.h>` redirects `GXSetTexCopyDst` and `GXCopyTex` to `port_GXSetTexCopyDst` / `port_GXCopyTex`. A copy whose destination
format is a depth format (`GX_TF_Z8/Z16/Z24X8`, `GX_CTF_Z4/Z8M/Z8L/Z16L`, Aurora's own list) while `graphics.msaa` is above off (the value Aurora was started with) is **not forwarded**; the first
occurrence per caller is logged once (`[gx] depth-format EFB copy skipped (MSAA 2x; ...): dest ..., from efb_tex_capture <- ...`). Everything else, and every copy with MSAA off, goes through unchanged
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
* the camera (2026-10-14, "Camera shake modules"): the nine camera-shake modules that are in C run to their end with the 3D camera selected (`cam_select(0)`, as the scene's update has it) and neither the 3D nor the
  HUD camera's eye and interest may differ afterwards; a negative check starts b111 with the HUD camera selected and ticks it in the 3D pass, which must put the HUD camera's pose on the 3D camera (4 checks).

The existing effect test (the stub) forces the stub for the module it uses, so it keeps its meaning when b005 gets C.

## Tools

* `tools/gen_effect_modules.py` (configure time; `--list` prints the complete modules).
* `tools/effect_views.py --build-dir <cmake build dir> [--modules b012 ...] [--jobs 8] [--out report.txt]`: the view check described above, the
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
| Hit sounds | the battle demo with `PORT_SEED=1`, `--audio-wav`, C effects against `PORT_EFFECTS=stub`: 29 against 2 sound voices started (`PORT_TRACE_SND=1`); the two dumps are identical in 122 of 143 seconds and the other 21 seconds (seconds 86 to 88, 92 to 97, 113 to 115, 131 to 136, 139 to 141: the attacks) have sound in the C run (rms 1,400 to 8,600) and silence in the stub run. So `effect_slot_status`'s event and the cues it guards work |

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
| b000 | 181 | not seen | white-blue spark gathers at the attacker, a blue beam into a white-blue burst on the target, glassy blue shells (screen-copy distortion) round it, then crackling lightning and a fading smoke cloud | 2026-10-30: right in a real battle with Blue-Eyes; EFXLOOK's black ground was draws skipped while their pipelines compiled (cold shader cache in turbo; "Effect look suspects") |
| b001 | 153 | not seen | nothing for about 3 s, then an orange fire burst on the target |  |
| b003 | 233 | not seen | white sparkle at the attacker, a thin orange fire beam, then a fire explosion with blue puffs on the target |  |
| b008 | 161 | not seen | a blue lightning storm: crackling blue bolts and glowing orbs arc from the attacker to the target inside a pale ring |  |
| b012 | 177 | not seen | a long orange flame jet from the attacker that ends in a fire blast on the target |  |
| b014 | 120 | not seen | camera cut to a close view of the attacker ("GUARD"), then a white-yellow starburst flash on the target |  |
| b018 | 166 | not seen | white star flashes on the target, then blue light trails with glowing heads curve out from the attacker inside pale rings | first shot: black band under the arena floor (camera at the floor's edge?) (2026-10-11: not a depth copy; see "MSAA and depth copies") |
| b020 | 119 | not seen | violet sparks gather, then violet bubbles and a big violet-white flash on the target |  |
| b021 | 159 | not seen | green sparks, then a green bubble with curling green light trails and rings around the target |  |
| b024 | 124 | not seen | violet starbursts with small rings, then a big golden-orange starburst on the target |  |
| b029 | 178 | not seen | a violet orb at the attacker, then a white starburst in pink rings, violet sparks and a green starburst |  |
| b030 | 139 | not seen | a pink bubble at the attacker, then pink glowing spheres and rings swell over the target (floor tinted pink) |  |
| b032 | 191 | not seen | pink-white sparkles at the attacker, then a yellow-green starburst inside a glassy green sphere on the target |  |
| b033 | 193 | not seen | pink mist at the attacker, a pink beam, then pink-white puffs on the target |  |
| b034 | 171 | not seen | white-pink sparkles at the attacker fly across, then white starbursts in a grey glassy shell and an orange starburst |  |
| b036 | 174 | not seen | white-blue frost mist, a thin icy beam, frost clouds on the target, then a fire jet |  |
| b037 | 144 | not seen | a blue-white ice beam into a frosty burst on the target |  |
| b038 | 146 | 16 | a magenta beam, then a large magenta glow and haze around the target |  |
| b039 | 73 | 14 | a white flash fills the screen, then orange embers rise on the target (short, about 80 frames) |  |
| b041 | 150 | not seen | camera swings round, a row of pale rings flies to the target, a white-pink starburst on it |  |
| b042 | 280 | not seen | violet sparks at the attacker, then a long violet mist beam to the target |  |
| b043 | 226 | not seen | a broad white-yellow flame blast that billows over the target, a green spark at the end |  |
| b044 | 98 | not seen | a white flash on the target, a small pink starburst, grey dust (short, about 90 frames) |  |
| b046 | 133 | 9 | green sparks on the attacker, then a huge green ray burst that floods the screen |  |
| b047 | 80 | not seen | a white-pink star blast with blue and orange rays on the target (short, about 70 frames) | black ground band in the later shots (camera low over the sand, ground not drawn below the horizon?) (2026-10-11: not a depth copy; see "MSAA and depth copies") |
| b049 | 80 | not seen | a dark violet-blue energy ball with a white core bursts on the target (short) | black ground band, as b047 (2026-10-11: not a depth copy; see "MSAA and depth copies") |
| b050 | 80 | 6 | a white flash at the attacker, then a fiery yellow-orange explosion on the target (short) | black ground band, as b047 (2026-10-11: not a depth copy; see "MSAA and depth copies") |
| b051 | 80 | not seen | a puff of grey dust and flying debris on the target (short: a physical hit) |  |
| b052 | 98 | not seen | a white starburst on the target (short: a physical hit) |  |
| b054 | 82 | 16 | a white-blue starburst with light streaks at the attacker, a thin spark rising on the target (short) |  |
| b055 | 80 | 7 | a big white glowing sun flash, then falling red sparks on the target (short) |  |
| b056 | 78 | 2 | only a few small orange sparks on the target (short physical hit; hardly visible at these times) |  |
| b057 | 94 | not seen | a small white flash and sparks on the target (short physical hit) |  |
| b058 | 75 | 8 | a spray of orange sparks on the target (short physical hit) |  |
| b059 | 100 | not seen | an orange-white spark burst with streaks on the target (short physical hit) |  |
| b060 | 128 | not seen | a small white spark, then a grey dust puff on the target (physical hit) |  |
| b061 | 78 | 17 | a scatter of orange sparks on the target (short physical hit) |  |
| b062 | 80 | 4 | a grey dust cloud with debris and an orange spark (short physical hit) |  |
| b063 | 80 | not seen | a bright white-yellow flash, then falling orange sparks (short physical hit) |  |
| b064 | 90 | 5 | white dust and sparks burst on both monsters (short physical hit) |  |
| b065 | 77 | 3 | a white spark, then a ring of orange sparks scattering round the target (short) |  |
| b066 | 76 | 13 | camera cut, then a stream of golden sparks on the target (short physical hit) |  |
| b067 | 82 | 6 | a pink-white spark flash and a grey dust cloud with debris (short physical hit) |  |
| b068 | 80 | not seen | a trail of golden sparks rising on the target (short physical hit) |  |
| b071 | 82 | not seen | blue-white sparkles at the attacker, a white starburst on the target (short) |  |
| b072 | 78 | not seen | a small flash on the target, then a pink smoke puff (short) |  |
| b073 | 145 | 3 | blue sparkles at the attacker, then a faint blue wire-like net of ribbon rings and sparkles over the target |  |
| b074 | 130 | not seen | a white starburst with a pink streak falling on the target, dust after |  |
| b075 | 85 | not seen | a scatter of orange sparks on the target (short physical hit) |  |
| b076 | 90 | 2 | a white-gold starburst, then a spray of red-pink streaks from the target (short) |  |
| b077 | 103 | not seen | a white starburst, then red motes scattering round the target (short) |  |
| b080 | 140 | not seen | a blue-white glow on the attacker, then a pink arcing trail and blue sparkles on the target from about frame 90 | no visible change in the three shots (a screen-copy blur: needs a closer look) |
| b081 | 110 | 15 | a white glow on the attacker, a white starburst on the target, green sparkles after | blur: the screen-copy path (it crashed on its first real run, fixed: fx_blur_step) |
| b083 | 78 | not seen | a big white flash, then orange sparks fly up (short) |  |
| b086 | 92 | not seen | a pink streak on the target, then a white-yellow flash |  |
| b087 | 148 | not seen | a blue spark, then a broad blue ray burst with blue rings shooting from the attacker into a white flash on the target |  |
| b089 | 118 | not seen | yellow-green sparks, then bright green starbursts in a pale ring on the target |  |
| b090 | 140 | not seen | hardly anything: a faint red haze on the target late in the effect (camera moves) |  |
| b092 | 211 | not seen | a blue orb flies across, then a blue starburst inside a glassy green-blue shell on the target |  |
| b094 | 110 | not seen | hardly anything: a short spark rising on the target (short) |  |
| b095 | 90 | not seen | a white glowing orb, then a spray of pink-red spikes on the target (short) |  |
| b098 | 154 | 1 | sparks, then orange glowing orbs on curving trails swirl into a golden ringed burst on the target |  |
| b101 | 147 | 1 | cyan sparks, a green starburst in a ring, then green light trails curve into green bubbles on the target |  |
| b103 | 81 | 13 | a dust puff at the attacker, a column of orange flame bits on the target (short) |  |
| b104 | 140 | not seen | white starbursts with flying white blades slashing across the target |  |
| b108 | 102 | not seen | a white flash on the target, grey dust at the attacker (short physical hit) |  |
| b109 | 76 | not seen | a white flash on the target, golden sparks after (short) |  |
| b111 | 78 | not seen | a white-blue star flash on the target, golden sparks (short) | (2026-10-14: the black ground band and sky strip of the first gallery were the camera-shake harness mistake, "Camera shake modules"; started with the 3D camera selected it is the console's picture) |
| b112 | 72 | not seen | a white flash and a pale shell over the target, red sparks (short) | (2026-10-14: the band of the first gallery was the camera b111 left behind, "Camera shake modules"; b112 does not move the camera itself) |
| b113 | 75 | 1 | a small white spark and a rising spark trail on the target (short) | (2026-10-14: as b112, the camera of the module before it in the gallery) |
| b114 | 150 | not seen | a pink streak and pink sparks, then an icy cyan beam with a frosty burst at the attacker's end |  |
| b116 | 219 | not seen | green sparks and a green starburst in a ring, then huge green ray bursts fill the screen |  |
| b119 | 185 | not seen | from about frame 90: a white-blue puff, then a frosty white-blue cloud on the target with cyan streaks | hand-written NonMatching draft: ran (ticks 185), nothing visible in the three shots |
| b121 | 118 | not seen | a blue-violet spark star, then a broad blue ray beam with rings from the attacker into a white flash on the target |  |
| b127 | 183 | not seen | sparks at the attacker, a fire bolt, then a fire explosion on the target |  |
| b131 | 90 | not seen | a row of pale rings flies across, then a spray of pink-white sparks on the target |  |
| b133 | 111 | not seen | a blue orb grows into a white-blue starburst in a ring, then blue lightning streams and blue orbs reach the target |  |
| b134 | 101 | not seen | a blue starburst at the attacker, blue lightning streams and blue orbs fly to the target |  |
| b135 | 171 | not seen | (starts late) a blue starburst with lightning streams, then blue orbs on the target |  |
| b139 | 200 | not seen | white sparks, then a broad green mist beam across that billows on the target |  |
| b140 | 150 | not seen | an icy cyan crystal burst at the attacker, then a cyan frost beam |  |
| b142 | 154 | 1 | a cyan frost beam from the attacker opens into a big icy crystal cloud |  |
| b144 | 100 | 20 | a spray of pink streaks and a white-pink flash on the target (short) |  |
| b145 | 150 | not seen | golden sparks at the attacker, a golden spark star on the target |  |
| b146 | 175 | not seen | a white streak, then violet ribbon rings and violet motes swirl up round the target |  |
| b148 | 88 | not seen | a dust trail, then an orange flame-winged burst on the target (short) | (2026-10-14: the camera was the HUD camera's pose, "Camera shake modules"; fixed) |
| b153 | 171 | not seen | a blue starburst on the target, then blue light trails loop round both inside big blue bubbles |  |
| b154 | 78 | not seen | a pale water ring on the ground, then blue sparkles rise on the target (short) |  |
| b155 | 100 | not seen | a water ring, then a blue-white lightning burst on the target (short) |  |
| b156 | 141 | not seen | a pink starburst in a pale ring, then pink-white lightning and pink orbs on the target |  |
| b158 | 136 | not seen | a violet starburst with violet light trails curving to the target into violet ringed bubbles, green trails after |  |
| b165 | 111 | not seen | a white-orange spark flash on the target (short physical hit) | (2026-10-14: as b148, fixed) |
| b166 | 130 | not seen | a white starburst at the attacker, then golden flame columns on the target |  |
| b167 | 131 | 12 | a white spark, then a white flash with pink streaks on the target (short) |  |
| b168 | 131 | not seen | a small spark, then a white-yellow spark burst on the target |  |
| b169 | 131 | not seen | a fiery orange explosion with rays on the target, then a white-blue sparkle burst |  |
| b170 | 161 | not seen | an orange spark, then golden starbursts inside an orange glassy shell on the target |  |
| b171 | 161 | not seen | a cyan glow at the attacker, then a cyan starburst inside a glassy green shell on the target, orange sparks after |  |
| b172 | 181 | not seen | white-blue sparkles gather at the attacker, a blue beam, then blue light balls inside glassy shells on the target |  |
| b173 | 181 | not seen | the same as b172 (white-blue sparkles, beam, blue balls in glassy shells), ending in an orange fire flash |  |
| b174 | 80 | not seen | orange sparks scatter on the target (short physical hit) |  |
| b175 | 121 | not seen | pink petals, a pink orb, then huge pink and golden ray bursts and a golden comet to the target |  |
| b176 | 152 | not seen | a white flash on the target with a pale splash, then pink-white streaks (ends at about frame 150) |  |
| z310 | never ends (fade) | not seen | the screen fades to black and stays black | the black fade never ends by itself (as designed); shown at 400 frames |

**Looks of all 233 modules (2026-10-30, lane EFXLOOK).** The "picture on PC" column above now holds each module's look from a new gallery
run; the table of all 233 (the 129 modules that are not in this table included) is in the handbook, 3.7 "What each module shows". The run:
the merged build of `eb048f0c` with a local, uncommitted change of `port_fx_gallery.c`'s shot list to 12, 30, 60, 90, 120, 160 frames
(so b080/b097/b119-style late parts show), battle demo seeds 3 and 5 (5 and 7 for the 11 modules whose battle ended while they ran),
default masks; z008, z020, z168 and z171 with the recipe of "Split-screen openings in the gallery" below (scratch start-unit mods: the
Battleguards 51/62 with mask `100,7`, Dark Magician 24 and Dark Magician Girl 34 with `100,3`, the Gemini Elves 170/171 with `100,3`,
the Harpie Ladies 167-169 with `100,7`; seed 5). All four then show their monsters in the opening; in z168 only the first of the three
panes shows its Harpie Lady, the other two stay streaked (the demo's battle may not have fielded all three; resolved 2026-10-30:
the panes fill one after another, see "Effect look suspects"). Shots and
labelled contact sheets (6 shots per module, 8 modules per sheet): `<scratch>/work/efxlook/best/<module>_<n>.png`, `sheets/sheet_NN.png`,
`sheetsK/` for the four split-screen runs (scratch, game content, not committed); scripts in the main checkout's
`build/cw/worker_tools/efxlook/`. Pictures that may be PC bugs (none checked against Dolphin; verdicts of 2026-10-30 in "Effect look
suspects" below: none is a PC rendering bug; b000 and b011 were a cold shader cache, b136, b161 and z168 are the game's own look):
* b000: frames 12 to 120 (`b000_1` to `_5`), everything below the horizon is black while the funnel runs (the camera stays in place;
  b018's black band of 2026-10-11 looked similar).
* b011: frames 12 and 30 (`b011_1`, `_2`), the lower half dark blue (it clears by frame 60).
* b136: frames 90 to 160 (`b136_4` to `_6`), the smoke stream is flat opaque black with hard edges.
* b161: frame 120 (`b161_5`), thin black hair-like lines inside the full-screen white flash.
Nearly empty at every shot: b056, b090, b094 (short physical hits that draw only a few sparks; likely as designed).

## What is not verified

* **Dolphin**: nothing was compared against the console's picture. The Dolphin run needed for it opened its render window and a first-run statistics dialog on
  the main monitor instead of monitor 2 (its `[Display]` position keys were ignored), so it was stopped after about 15 seconds and not tried again; the frames
  from the earlier lighting comparison (`reference/dolphin_frames`) show no effects. The picture of each module was judged by eye on the PC only.
* Timing of a hit against the animation (the effect's apply-at-once path is gone, so the hit now lands when the effect says; looked right in the shots, not measured).
* The 129 modules that are not complete still run as the stub.
* Modules with `arg` other than 0 (the gallery starts every module with variant 0 and the masks `0x100` / `0x1`); the battle demos and flows use the real ones.
* A real mouse or a human at the keyboard: not relevant here; the runs were scripted.

## Original slips the PC build pins down (decomp `TARGET_PC` blocks)

Some module bodies read a register or stack value the original never sets, or write one element past a local array; the console's
result then depends on what was left there (each slip is described in handbook section 3.7, or 4.4 for z171). The decomp's `TARGET_PC`
blocks give them a fixed value:

| Module (file) | The original | PC |
|---|---|---|
| b164 and the other users of the orb draws (`lib/orb/fx_orbs100_draw*.inc`) | the orb draws add an angle base that is never set | `base = 0` |
| b177 (`b177.c`) | the slow sparks of ticks 0x104-0x149 take their start delay from a loop counter only tick 0x120 sets | the counter starts at 0 |
| b022 (`b022.c`) | the helix place only ever clears a helix's draw flag | the flag is set before the test |
| z171 (`z171.c`), z020 (`z020.c`) | a picture slot holding neither expected model (z020: a model id outside its three cases) leaves the picture camera unset | the first case's values |
| `fx_loops_step`, `fx_twists_step` (`lib/ring/`) | `Vec c[3]` written up to `c[3]` (lands on a dead matrix in the frame) | `Vec c[4]` |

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
   `battle_mon_model_slot` passed to `model_capture_simple`, fixed); `decomp/docs/effect-lib.md`, "Findings of the seventh C run". Original text: **`equiv_check` does not see an argument that the original takes from a result left in r3** (the `fx_blur_step` NULL). Worth a pass over the module bodies for
   calls whose arguments are a literal NULL or 0 right after a call whose result is not used (the same grep found no other site in `decomp/src/effect` and `decomp/src/game`).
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

* **Demo steering** (`title_update`, each `lwz rN, X(r1)` of the four `HSD_Rand` results replaced by `li rN, value`): `0x800CFA44` mission, `0x800CFAE0` army slot,
  `0x800CFB30` arena, `0x800CFB70` time of day. Two runs with the same patches are pixel-identical for the first 2,300 battle dumps; the battle starts at about dump 2200.
  PC `PORT_SEED=5` is arena 5, dusk, mission 1; PC seed 13 is arena 1, day, mission 0, army slot 1 (the console's slot 1 shows the same monsters; the port does not print the slot).
  `seedscan.sh FROM TO` lists seed, arena, mission and time of day of the PC demo (seed 13 = arena 1 day, 7 = arena 8 day, 3 = arena 1 night, 4 = arena 2 day).
* **Starting a module** (`--effect KIND:ID --effect-after N`, kind 0 = `bNNN`, 1 = `zNNN`): a code cave at `0x80001900` with its variables at `0x80002F00`, entered
  from `battle_score_display_update`, a leaf `void` function the battle calls every tick (its first instruction, `lis r3, 0x801C`, is re-executed at the end of the cave). Two things made the
  first attempts fail and are the lessons. (1) The hook must be in code that has **never run before the patch is applied**: Dolphin's `[OnFrame]` patch is installed on the first frame, and a function
  that already ran (the empty `dbg_nop3` that `main` calls every frame) keeps its stale JIT block, so the cave never ran. (2) The console loads a module **asynchronously**
  (`effect_module_load` only queues the DVD read; the PC reads synchronously), so the create call (`effect_start_simple`) must come a few ticks later, when `effect_module_find(kind, id)` returns a module:
  phase A calls `effect_slots_status(-1,-1)` (nothing running) and `effect_module_load(kind, id, 1, 0)`; phase B (6 ticks later, polling) calls `effect_start_simple(kind, id, arg, 0x100, 1)`, the same masks as
  `port_fx_gallery.c`. `--effect-after 60` starts it 60 battle ticks in (dump 2373 on the arena-5 demo).
* While a module runs, the demo's script waits (the battle checks `effect_slots_status`), so runs with an effect leave the control run's timeline at the start. Runs of **different modules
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
   * **Correlation:** the modules that read and restore the camera with the shake helpers `cam_get_eye`/`cam_get_interest` (save eye and interest at init) and `cam_set_eye`/`cam_set_interest` (write them back with a y
     offset at the end of a 10-tick shake) are b014, b047, b070, b097, b111, b127, b148, b165, b166 (`grep -l cam_get_eye decomp/src/effect`), and they are the modules with the PC symptoms (b047 and b111 black half;
     b148 and b165 "camera left the monsters"; b097 here). b112 and b138 are not in the list. b049, b050, b113 (black half in earlier runs) are not in it either; they may have another camera path and were not run on the console.
   * **Suspected cause (confirmed 2026-10-14, but in the harness, not the module; see below):** the saved eye or interest is wrong or stale on PC (`cam_get_cobj(-1)` picks the camera by `g_cam_stack_depth`, `g_cur_model_cam` and `g_cur_cam_slot`, and the effect step runs inside
     the draw pass from the end of `sys_scene_get`'s function, `effect_update(-1, -1)`), so the write-back at the end of the shake puts the battle camera at a bad pose, and the battle keeps it until its next cut. Next step for the decomp lane: print
     `cam_get_cobj(-1)`, the saved eye and the camera's eye on PC at init, at shake start and at shake end for b111, and compare with the console camera at the same moment.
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

**Cause.** Ten modules (b014, b047, b053, b070, b097, b111, b148, b160, b165, b166: `cam_get_eye(-1, &w->shake.eye)` in `decomp/src/effect`; b127 does the same through its chain init but with slot 0, so it is not exposed)
save the camera's eye and interest in their create call, shake the camera for a number of ticks from some frame on and write the saved pose back when the shake ends (`cam_set_eye`/`cam_set_interest` with slot -1). With slot -1
the game's helper `cam_get_cobj(-1)` picks "the camera in use": the HSD current camera while a camera is pushed, else the model camera while one plays, else `g_cur_cam_slot`. The game starts an effect inside the scene's
update (`scene_update`, inside main.c's `if (cam_select(0))`), where `g_cur_cam_slot` is 0, the 3D camera. The gallery (`port_fx_gallery.c`) started modules from the top of `port_run_game`'s frame, where the last frame's 2D
pass has left slot 1, the HUD camera, selected. So the camera-shake modules saved the HUD camera's pose (eye (0, 0, 0.1), interest (0, 0, 16384): the origin of the arena at ground level, looking along +z), and the write-back,
which runs in the 3D pass (slot 0 current), put that pose on the 3D camera, with the shake's y offsets in between. The battle keeps a camera until its next cut, so **every module run after one of these in the gallery inherited
the broken camera**: that explains the black or pale lower half of b049, b050, b112, b113, b138 (none of them is in the list), the first shot of b018, and the camera that "left the monsters" (b148, b165). The recovered C is
right: b097's asm calls `cam_get_eye` at 0x18C in the `cmd >= 0` branch exactly as the C does, and the saved pose (`FxCamShake`, two `Vec`) has no pointers, so no 64-bit layout problem is involved.

**Evidence** (trace lines from a temporary `PORT_TRACE_CAM` print in `camera.c`, not committed). Gallery, seed 5, before the fix, b111 at game frame 3278: `GET eye slot -1 cobj S1 ... (stack 0, model -1, sel 1) vec (0.00 0.00 0.10)`,
`GET interest ... vec (0.00 0.00 16384.00)`, then at the shake `SET eye slot -1 cobj S0 ... vec (0.00 -8.40 0.10)`. After the fix (3D camera selected at the start) the saved pose of the same modules is the battle camera's
(-52.6 38.9 149.2 / 0 15 0) and the last write-back equals it to 0.000 (b014, b047, b097, b111, b165, b166; the traces of b070 and b148 were checked by hand). Every effect start made by the game's own code (46 in one 30,000-frame gallery run
that sat in battles, and all 76 of the mission-1 win flow of `playability_flows.py win`, event scripts included) saw camera slot 0, stack depth 0 and no model camera.

**Natural check.** `PORT_FX_FORCE_B=<n>` (see "Using it") makes every monster's basic attack run module b`<n>` through the battle's own start path. Seed 5, 17 modules (b014, b018, b047, b049, b050, b053, b070, b097, b111,
b112, b113, b127, b138, b148, b160, b165, b166), game frames 2296 to 2488: the camera stays above the ground with the ground drawn, the effect is visible, and the battle's own camera move takes over afterwards. b111's picture
(white burst with purple rays, a dust trail at the target, sparks) is the console's of `dol_b111_m1b.png` (a different arena and time of day: the console run was a code-cave start in arena 5 at dusk, the PC run the natural
attack in arena 1). The before/after sheets of the gallery (`PORT_FX_GALLERY_HUDCAM=1` against the default) and the natural rows are in `%LOCALAPPDATA%/Temp/ps/fbkcam_run/` (`ba1.png`, `ba2.png`, `ba3.png`, `nat1.png`,
`nat2.png`; game content, not committed).

**What the modules do to the camera (code facts).** The saved pose is the camera's at the module's *start*. If the battle moves the camera during the effect (its own timed moves, `battle_cam_place` -> `cam_fx_start`), the end of
the shake puts the camera back at the start pose (seen with b097 while a natural attack overlapped it in the gallery: the eye jumped back from (-120.9, 78.0, 83.8) to (-52.6, 38.9, 149.2)). The console runs the same code;
the battle waits for the effect it started, so a natural attack does not move the camera meanwhile. Compared with the console only for b111.

**Fixes (port side only, no decomp file touched).** (1) The gallery selects the 3D camera for the start call (`cam_select(CAM_SLOT_3D)`, then puts the previous slot back). (2) `effect_start` prints the camera state in the
`PORT_TRACE_EFFECTS` start line and warns once when an effect starts with another camera than the 3D one selected (not while a camera is pushed: the event script's draw pushes one). (3) Self test
(`port_selftest_effects.c`, `test_camera_restore`): the nine listed modules run to their end with the 3D camera selected and neither camera's pose may differ afterwards; a negative check starts b111 with the HUD camera
selected, ticks it in the 3D pass and requires that the 3D camera got the HUD camera's pose (so the check can fail). b160 is not in the run to the end: with no battle behind it `fx_cbolts_step`'s `(rand() >> 4) % n` has
`n == 0` (both ends of a bolt at the same point: `battle_model_attach_pos` finds no handle) and traps on the host, where the console's `divw` by zero does not trap. It does not happen with valid handles (the gallery ran b160 in a battle),
but it is a divide that would crash the PC build if a bolt's ends ever coincided.

## Split-screen openings in the gallery (2026-10-30, lane K2): run them from their own monsters

z008, z020, z168 and z171 open with a picture of their own monsters (handbook, the "split screen" opening). z020 and z171 take their
models from the attacker mask (`c`) by model id, and the first frame draws just those into slot 3 (z008 and z168 draw by model id too;
their starts were not read for this). Started from any other
monster, as the gallery does with its default mask `c` = 1, the picture is empty and only the module's overlay shows (z020 and z171:
cyan and violet vertical streaks; `known-issues.md`, entry of 2026-10-18). To see the real picture, give the demo's player side those
monsters with a scratch data mod (`[start_unit.0.0]`..`[start_unit.0.4]`, the units the battle demo picks from; levels above the
special's `fx.req_level` if the demo should also use the special by itself) and name every one in the mask:

    PORT_FX_GALLERY=<dir> PORT_FX_GALLERY_MODS=z020 PORT_FX_GALLERY_ARGS=100,3 PORT_SEED=5 PORT_TURBO=1         yugioh_fk --mods-dir <scratch mods> --card-dir <scratch> --windowed --mute --frames 8000

with monsters 24 and 34 (Dark Magician and Dark Magician Girl) for z020, 170 and 171 for z171 (mask 3: monsters 0 and 1 of side 0),
the two Battleguards for z008 and the three Harpie Ladies for z168 (mask 7). Both z020 and z171 then show their two monsters, the same
as in a battle where the monsters use the special themselves; the scripts and mods of the check are in the main checkout's
`build/cw/worker_tools/k2/` (`gal.sh`, `k2_demo.py`: the battle demo with shots N frames after a special starts). z008 and z168 were
not run this way.

## Effect look suspects (2026-10-30, lane EFXBUG): a cold shader cache, and three looks of the game's own

EFXLOOK's survey flagged b000, b011, b136, b161 and z168. Each was played in a real battle with its own monster (the K2 recipe: a
scratch start-unit mod that fields the monster in all five of the demo's player units, autoplay shots N frames after the attack starts,
battle phase 0x1A for a basic attack and 0x2B for a special; script `fx_demo.py` in the main checkout's `build/cw/worker_tools/efxbug/`,
a copy of K2's `k2_demo.py` with `--phases`, `--acting` and `--trace`) and in the gallery with seed 3, the arena of EFXLOOK's shots.
None is a PC rendering bug.

* **b000 (Blue-Eyes) and b011 (Meteor Dragon): draws skipped while their pipelines compiled.** In a real battle, and in the gallery
  run a second time, b000 shows its beam, the burst and the glassy shells, and b011 its fire ring and explosion over a normally lit
  arena. EFXLOOK's black ground (b000, frames 12 to 120) and dark lower half (b011, frames 12 and 30) come back whenever the run starts
  with a cold shader cache: `PORT_CACHE_DIR=<empty dir>` on D3D12, or the first run on Vulkan or D3D11 (each API has its own
  cache). Aurora compiles a pipeline it has not seen in the background and skips every draw that needs it until it is ready
  (`pipeline_cache.cpp`, `PipelinePriority::Normal`, "async skip draw"). An effect's own point light gives the ground and the
  monsters new lighting pipelines, so they vanish, and the beam (b000), the HUD (D3D11) and the smoke (b136) go too. In turbo the game
  runs many frames while the compile takes its real time: b000 had pipelines compiling in 180 of its 181 frames (30 to 39 waiting at
  each shot). Paced at 30 fps with a cold cache the same start had none and looked right, so a player sees at most a frame or two the
  first time an effect plays on a new machine or API; after that the cache (`pipeline_cache.db`) holds them and warms them at the next
  start. The gallery now flags shots taken while pipelines compile (`port_fx_gallery.c`); `known-issues.md` has the entry. Since
  2026-10-30 the build ships a starter pipeline cache (`pipeline-seed.md`): on a cold cache b000 and b011 unpaced skip 0 draws on
  D3D12 (265,541 before).
* **b136 (Fiend Kraken): subtractive smoke, as the game asks.** The smoke stream is 128 sprites and a 24-row grid of a 32 x 32 CMPR
  texture with blend mode 2 (`s_blend_modes[2]` = `GX_BM_SUBTRACT`, one, one: the frame minus the source), TEV colour 2 x texture x
  material colour 0x10 (scale 2), alpha compare greater than 0. Each sprite takes up to 0x20 per channel off the frame, so a few layers
  reach black, and the alpha compare cuts the sprites at the texture's 1-bit alpha edge: a flat black cloud with hard edges. Aurora's
  subtract is the GX one (`ReverseSubtract`, one, one, `lib/gx/gx.cpp`); the real battle looks the same.
* **b161 (Obelisk): the black lines are the blur's black layer.** `fx_blur_step` copies the screen into slot 3 and draws it back over
  the flash in colour `c_blur` = (0, 0, 0, 0x80) with blend mode 0: TEV colour 2 x texture x 0 = black, alpha 2 x texture alpha x 0x80, so
  it paints black wherever the copy's alpha is high. That is where the models are and, most likely, the thin rays (they blend additively,
  and the blend raises the EFB alpha too; not traced per draw): the monsters show as black silhouettes in the flash, and the rays as black hair lines round them. It is the same in a real
  battle and at 1x and window resolution. What the console may show differently is only the amount: its EFB alpha has 6 bits (pixel format
  `GX_PF_RGBA6_Z24`, `HSD_SetPixelFmt(1, 0)`) and the RGB5A3 copy keeps 3 bits of alpha below 0xE0, while Aurora keeps 8 bits in both, so
  faint alpha that the console rounds to 0 stays slightly black on PC. To check on Dolphin: an Obelisk basic attack, about 120 frames
  after the start: whether the near monsters turn into black silhouettes and thin black lines cross the white flash.
  Checked 2026-10-30 (CONSOLEFX, next section): the console shows them too, and the alpha precision makes no measurable difference.
* **z168 (Harpie Ladies): the panes fill one after another.** With all three Harpie Ladies fielded (167 to 169), the real battle shows
  pane 1's Harpie by frame 12, pane 2's from about frame 18 to 21 and pane 3's from about 25 to 27, then the white flash at frame 29.
  EFXLOOK's shots at 12 and 30 just missed panes 2 and 3.

Shots for the owner (not committed): `<scratch>/review/files/efxbug/`. Scripts: `build/cw/worker_tools/efxbug/` (`fx_demo.py`, `run1.sh`,
`gal.sh`, `galseeds.sh`, `sheet.py`).

## Rocket sparks and b161's blur against the console (2026-10-30, lane CONSOLEFX)

**How.** The title's battle demo on both sides with the module started the way the gallery does (masks `b=0x100 c=1`, variant 0):
PC `PORT_FX_GALLERY` at 640x480 4:3, MSAA off, 30 fps, `_AFTER=60`, shots at chosen ticks; console through the effect cave of
`build/cw/worker_tools/dolphin_ref/` (`mkpatch.py --effect`, `--effect-after 60`), every frame dumped over the module's run. The two
demos do not show the same monsters or camera (PC seed 5 is arena 5 at dusk; the console steered to `--mission 1 --slot 0 --arena 5
--tod 1` fields other monsters; PC seed 13 and the console's `--mission 0 --slot 1 --arena 1 --tod 0` share arena 1 by day, not the
battle), so the comparison is of the effect's own look, not pixel for pixel. A console control run without a module shows the yellow
trails and orange fire at dumps 2460-2530 of the arena-5 demo: they are the demo battle's own attack, not b120's. Scripts and their README:
`build/cw/worker_tools/consolefx/`; crops for the owner: `<scratch>/review/files/consolefx/`.

* **Rocket sparks (b120, z175; Aurora patch 0001, release checklist D6): the console's after the patch.** On the console the sparks
  (`fx_rkt_sparks_step`'s textured wide line strips) are short solid orange-yellow dashes with a bright head. With 0001 the PC's are the
  same; before it b120's were nearly invisible (crop `02`), and z175's short sparks at about tick 100 were missing too, while its long
  rays at ticks 72-90 (another draw) looked the same before and after (crop `01`). Width of the added bright streaks (`sparkw.py`:
  pixels at least 60 brighter than a frame before the sparks, streaks of 12 pixels or more and 3 times longer than wide, width = 4
  sigma across): z175 console 2.28 px (331 streaks), PC with 0001 2.29 (111), before 2.42 (107); b120 console 2.42 (279), PC with
  0001 2.56 (87), before 3.37 (32: only the few visible ones). The "solid parallelograms" of the AURLINES gallery shot are the same
  dashes seen from a close camera.
* **b161's blur in the flash: the console shows the same black.** In Dolphin the target turns into a black silhouette inside the white
  flash with thin black lines radiating from it, as on the PC (crops `03`, `04`). The amount of black follows the target's size on
  screen (PC seed 13: 3.3 % of the picture near black, the target close to the camera; console 1.1 %, a far target), not the alpha
  precision: a test patch that converts RGB5A3 copies at the format's precision (alpha 0xE0 and more opaque with 5-bit colour,
  otherwise 3-bit alpha with 4-bit colour, the console encoder's rule) gave 3.38 % against 3.34 % without it, within run-to-run
  noise, and the same picture. A marker variant of it (every copy pixel opaque) turned 82 % of the frame black, so the conversion
  did run on b161's copy: the copied alpha is in practice 0 or at least 0xE0. The patch was not kept (no visible gain, and it would
  change every RGB5A3 copy); it is in `build/cw/worker_tools/consolefx/0002-rgb5a3-copy.patch.unused`. Seen but not followed: in
  the flash the console's background goes fully white (mean luma 243) where the PC's leaves the far forest pale (226); the two
  demos frame different scenes, so this is not a measured difference.

## Immediate GX in the module self test (2026-10-14, effect run 12)

The flare modules (b035, b048, b096, b151: `fx_flare_draw`) grab the screen into texture slot 3 unconditionally (`fx_quad_texture` mode 4: `efb_tex_capture`,
colour/alpha/Z state changes, `gfx_fill_backdrop`'s full-screen prim, which `gfx_draw_prim` draws at once). Those are GX writes into Aurora's FIFO, not queued prims. In a
battle they run inside the frame; `test_every_module` runs the modules before the first frame, so the commands piled up and Aurora's FIFO thread died at the
first real frame (`Ignoring nested GX_CMD_CALL_DL`, `FATAL: unsupported primitive type 192`; found by skipping modules: every module with `fx_flare_draw` failed, b082 did
not). The test now calls `port_fifo_discard()` after each module (nothing is published before the first frame, so Aurora allows it). The module bodies are fine in a
real battle (gallery: b035, b048, b082, b096, b151 start and end, no crash).

`model_capture_simple` (draw a model slot into a screen copy) returns the texture it drew into; `fx_flare_draw` stores it in a 32-bit `GameTexBuf*` member, so the prelude
redirects it (`port_fx_model_tex`) to hand out a texture handle like `asset_get_image` and `fx_tex_slot_get` do. Without it the upper half of the pointer was lost.

## The aim of the effects (2026-10-14): `fx_sqrtf` returned infinity (user report: Blue-Eyes White Dragon's beam)

**Report.** Blue-Eyes White Dragon's beam attack was split in two: the main beam in the middle aimed at the target, but the effect around the beam went off in a straight line. Blue-Eyes White Dragon is monsters 0, 172 and 173
(text 183 + id: "Blue-Eyes White Dragon (Azrael)", "(Ibris)", "(Djibril)"; base 3000/2500); their basic attack is the funnel modules **b000, b172 and b173** (one source, `decomp/src/effect/lib/funnel/`, the three differ in nothing but the name:
`fx_fn_update` and `fx_fn_update2`).

**What the funnel is.** `fx_fn_update` builds the effect's aim from the two attachment points (`pitch rx = atan2(sqrt(dx*dx + dz*dz), dy)`, `heading ry = atan2(dx, dz)`, `decomp/docs/game-engine.md` 3.7 "Aim") and keeps the matrix of the effect, which is
used by the mesh band (`fx_fnband_draw`) and the two ring fans (`fx_rings2_draw`); the guide line (`fx_funnel_line` / `fx_fnline_draw`: the purple beam), the helices and the lattice are world-space points. So the beam went to the target
while the mesh around it, drawn through the aim matrix, did not.

**Cause.** `fx_sqrtf` (`decomp/include/effect/lib/fxlib.h`, the refined `sqrtf` of the original) calls the CodeWarrior intrinsic `__frsqrte`, which the effect library never declared (`decomp/src/game/math.c` declares it for itself). The effect build
ignores implicit declarations (`decomp_env`, `/clang:-Wno-implicit-function-declaration`), so clang assumed `int __frsqrte()`: the argument went in a register the callee does not read as a double argument and the result was taken from eax. `fx_sqrtf` returned
infinity (`-inf` in a later build: it is whatever the register holds), `len` was infinite, and `atan2(len, dy)` gave exactly +-pi/2: **the pitch of every aim was +-90 degrees, whatever the height difference of the two monsters** (the heading is
independent of the root and was right). The splines that normalise by a length (`fx_spline3`) got `inf / inf = NaN`. The error is there at 30 fps and at 144 with frame generation, in 4:3 and in wide: it is the effect's own numbers (checked: `PORT_FX_FORCE_B=0`
at `--aspect wide --fps 120` shows the same thing in the in-between frames, sheet 06).

**How it was found.** A temporary trace in `fx_fn_update` (not kept) printed `d (1.069 -5.668 -121.025) len inf at2 1.57080` for a real b000 start. The original asm (`build/GYFEA4/b000/asm/effect/b000.s` 0x2334: `frsqrte`, three Newton steps, then `bl atan2`) shows the console
does take the pitch. With a debug hook that raised the target by 60 units the symptom was exact: the beam line went diagonally to the target and the mesh band stayed level next to it (sheet 01, rows "all_before" and "all_after"; sheet 05 shows each part alone).
In the demo's own geometry (joint 0 of each monster, near the ground: the pitch is 0.6 to 6.5 degrees off level over ten target pairs of arena 1) the difference is small (sheets 02 to 04); it grows with the height difference of the two joints, which a big or flying monster has.

**Fix** (commit `03970188` and the next). (1) `fxlib.h`: `extern f64 __frsqrte(f64 x);` (the GameCube objects are byte-identical: all 486 `.o` files of `ninja`, the 233 modules included, compared with a build without the line; `233 files OK`, `main.dol: OK`,
objdiff report unchanged). (2) The module wrappers compile with `-Werror=implicit-function-declaration` (`CMakeLists.txt`, a source-file option that comes after `decomp_env`'s `-Wno-...`), so a body that calls a function without a prototype fails to build instead of
returning garbage: a scan of all 126 modules with that warning found `__frsqrte` (in `fxlib.h`) and nothing else; `decomp/src/game` and `decomp/src/sysdolphin` have no implicit declaration either (`compile_survey.py --warn implicit-function-declaration`).
`effect_layout_asserts.c` is excluded (it includes `fxlib.h` without the game declarations and never emits the inline bodies). (3) Self test (`port_selftest_effects.c`, `test_library_sqrt_and_aim`, 2 checks) on a generated probe unit
(`effect_probe_gen.c`, `gen_effect_modules.py`: `port_fx_probe_sqrtf`, `port_fx_probe_aim`, compiled with the effect flags): `fx_sqrtf` of 25, 2, 1e6, 0 and -4, and `fx_beam_aim` for six lines (level, pitched down, pitched up, steep, straight up, diagonal) against
`atan2` in double. **It fails on the build without the fix** (`fx_sqrtf(25) = -inf`, `rx = -16384` for every line) and passes with it. Self test: 1,298 PASS (1,296 before).

**Modules affected.** 109 of the 126 modules in C instantiate `fx_sqrtf` (their objects reference `__frsqrte`; `llvm-nm`): b000 b008 b014 b018 b020 b021 b024 b029 b030 b032 b034 b036 b037 b039 b041 b044 b046 b047 b049 b050 b051 b052 b053 b054 b055 b056 b057 b058 b059 b060
b061 b062 b063 b064 b065 b066 b067 b068 b069 b070 b071 b072 b073 b074 b075 b076 b077 b080 b081 b083 b086 b087 b089 b090 b092 b094 b095 b097 b098 b099 b100 b101 b103 b104 b108 b109 b111 b112 b113 b114 b116 b118 b121 b131 b133 b134 b135 b138 b140 b142 b143 b144 b145 b146 b148 b153
b154 b155 b156 b158 b160 b162 b163 b165 b166 b167 b168 b169 b170 b171 b172 b173 b174 b175 b176 b181 b182 z098 z162. By body: the funnel (`fx_fn_update`: b000 b162 b163 b172 b173 b181 b182), `fx_beam_step` (b008 b133-b135 b156), `fx_wave_update` (b018 b020 b021 b024 b029 b030 b098 b101 b153 b158),
`fx_swirl_update`, `fx_scrmesh_step`, `fx_streams_update`, `fx_rib_step`, `fx_rite_update` (aim through `fx_beam_aim`); `fx_beams_step`/`fx_beams2_step` (about 60 modules: the pitch of each beam), `fx_tails_step`, `fx_tails2_step`, `fx_tailgen_step` (the pitch of every tail segment), `fx_motes256_step`, `fx_tubes_step`,
`fx_prisms_step`, `fx_cones_step`; `fx_spline3` (NaN: the trails and bolts that use a spline were not drawn or drawn at garbage points: b074 and b086 in sheet `gal_ba_3` show streaks that were missing before); and the module bodies
with their own `fx_sqrtf` call (b041 b053 b059 b076 b090 b103 b104 b108 b109 b112 b131 b138 b144 b145 b148 b167-b169 b176 z098). The other 17 modules in C never take a root.

**Verification.** All on the monitor-2 setup (`PORT_WINDOW_POS=2080,100`, windowed, muted, a scratch card and settings, own build dir): the funnel before and after at seeds 4 and 13 and for ten target pairs; the 21-module family gallery before and after (`gal_ba_1` to `_5`); the whole table
(126 modules, 378 shots) before and after plus a second run of the fixed build as the noise floor: **the gallery cannot tell the difference by pixels** (two runs of one build differ in 2,000 to 150,000 pixels per shot, the effects use `rand` and the battle's timing moves), so the family sheets
are by eye; the self test above is the exact check. Not compared with Dolphin where it matters: see below.

**Console.** One Dolphin run (`dolphin_userdir/launch.ps1`, the code cave of `build/cw/worker_tools/dolphin_ref/` started b000 at the battle's tick 60 in arena 1, mission 0, slot 1; no guard move, no leftover) shows the funnel's model shells around the attacker and the starburst of the helices at the target
(sheets 07 and 08), the same parts the PC draws. The camera of that run looks along the beam from behind the attacker and the two monsters stand at the same height, so the console picture cannot show a pitch error, and the demo's camera and team order differ from the PC's for the same steering,
so no frame pairs up. What fixes the console's behaviour is its asm: `frsqrte` then `atan2(len, dy)`. A same-geometry console shot of a pitched beam would need a RAM patch of the module's `p2`, which was not tried.

**Tools** (main checkout, gitignored: `build/cw/worker_tools/beam/`): `camrun.py` / `camrun2.py` (a demo run with the gallery or `PORT_FX_FORCE_B`, aspect and frame rate), `grid.py`, `pair.py`, `gal_pairs.py` (sheets), `gal_diff.py` (pixel noise floor), `impl_scan.py` (implicit declarations in every module),
`uses_frsqrte.py` (modules that reference `__frsqrte`), `sqrt_users.py`, `cmp_objs.py` (GameCube objects of two build trees), `selftest.py`. New: `PORT_FX_GALLERY_AFTER=<n>` (when the gallery starts its first module; 66 is the console cave's tick 60).
Review sheets: `%LOCALAPPDATA%/Temp/ps/fbkbeam_review/` (game content, not committed).

## Effect skins and what a module asks of the models (2026-10-16, mods stage 3b)

Mods can now choose a monster's basic-attack module (`basic_effect`) and give its attack effects a skin (textures of the battle effect
set replaced, colours tinted): `docs/mods.md`, "Mods, stage 3b". The pieces on this side:

* `effect_start` asks `port_fx_skin_effect_start` which battle monster the effect is for (the acting monster whose basic-attack or
  special-attack module is the one starting) and makes the slot's skin current around the start call and every tick
  (`port_fx_skin_enter`/`_leave`); `effect_slot_free` forgets it. The `PORT_TRACE_EFFECTS` start line names the monster and the skin.
* The prelude's texture lookup (`port_fx_tex_lookup`) passes the game's descriptor through `port_fx_skin_texture`, which answers the
  skin's picture (a host-layout `TplDescriptor` over a GX RGBA8 image) for a replaced image; the handle table treats it like any other
  texture. Outside a skinned effect it returns the game's descriptor, so nothing changes.
* `gxstate_host.c` tints the copy of every prim the module submits (`gfx_submit`, `gfx_submit_at`) and draws an immediate prim
  (`gfx_draw_prim`) from a tinted copy, while a tinted skin is current.
* The prelude also wraps `battle_model_attach_pos` (read an attachment point), `battle_model_set_attach_joint` and `model_set_attach_joint` (give a point a joint) and
  `battle_model_afterimage` (a target model's afterimage, whose two colours a skin tints). The first three only note what happened: with
  `PORT_TRACE_EFFECTS=1`, or whenever the module runs on a model it was not made for (a `basic_effect` choice, a new monster), one line per
  module, point and joint: `b067 sets attachment point 0 to joint 86 of monster 67`, `b172 asks for attachment point 0 (joint 1) and gets
  none: ...`. The game's own functions already refuse a joint the model lacks (`model_get_joint` checks `joint_count`; the point stays
  missing), so a module on a foreign model cannot crash through them. With the trace on, every module also lists the battle effect
  textures it uses (`b172 uses battle effect texture 45`).

Self test: `port_selftest_fxskin.c` (pictures, the format and its refusals, install, keying, remap, tint through `gfx_submit`).
