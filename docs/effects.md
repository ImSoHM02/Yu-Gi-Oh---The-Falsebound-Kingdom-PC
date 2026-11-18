# Effect modules on PC

The attacks, spells and hit flashes of a battle are code in 233 relocatable modules (`effect/B_MODULE.MRG`, `Z_MODULE.MRG`). The decomp
rewrites them as C (`decomp/src/effect/<module>.c`, shared bodies in `decomp/src/effect/lib`, `decomp/docs/effect-lib.md`); the console
loads one of them into the arena with `OSLink` and calls `prolog`, the effect entry and `epilog` through offsets in its REL header. On the
PC the loader is `src/effect_module_host.c`, and every module runs its own decompiled C. A module without complete C (none today) keeps a
stub whose entry reports "finished" at once, so the battle applies the hit immediately without a picture and without the hit sounds
(`effect_slot_status` is what guards those, `audio.md`).

## Using it

| | |
|---|---|
| `--effects c\|stub`, `PORT_EFFECTS=c\|stub`, `--set effects.mode=stub`, Enhancements tab "Battle effects" | the decompiled modules (default) or the stub for every module. Applies to the next module load (a module is chosen when `effect_module_load` loads it) |
| `PORT_EFFECT_STUB=b032,z061` | those modules fall back to the stub (bisecting) |
| `PORT_TRACE_EFFECTS=1` (Developer tab "Effect modules"; `2` adds every tick) | one line per module load and unload, effect start (slot, module, `C` or `stub`, arguments, result, and the camera state the start saw) and end (entry calls), with the game frame: `[effects] f2582 start slot 3 b062 (b062) arg 0 b 0x2 c 0x400 -> 0 (camera slot 0, stack 0, model camera -1)`. A module that starts with another camera than the 3D one selected prints one `warning` line (see "Camera shake modules") |
| `PORT_FX_GALLERY=<dir>` | developer tool, `port_fx_gallery.c`: runs the modules one by one inside a battle (use the battle demo, `PORT_SEED=<n> PORT_TURBO=1 --frames 150000`), takes three shots each (12, 30 and 60 frames after the start) into `<dir>/<module>_<n>.png` and prints one `[fxgallery]` line per module. `PORT_FX_GALLERY_MODS=b012,z310`, `_FIRST=<n>`, `_ARGS=<b>,<c>` (hex target masks, bit `side * 8 + monster`, default `100,1`), `_ARG=<n>`, `_MAX=<frames>`, `_AFTER=<n>` (game frames the battle scene runs before the first start, default 240), `_HUDCAM=1` (start the module with the HUD camera selected: reproduces the "camera below the ground" of the camera-shake modules, "Camera shake modules"), `_SHOTS=12,30,60,90` (the shot frames after the start, at most 16; default 12,30,60). A shot taken while Aurora still compiles pipelines is flagged (`[fxgallery] b000_1: taken while 39 pipelines were compiling`), and so is each module that had such frames: those pictures miss whole draws, so run the gallery a second time ("Effect look suspects"). The first module waits until Aurora's pipeline queue is empty (the starter pipeline cache's warm-up, `pipeline-seed.md`; at most 300 s), so the flag means pipelines the module asked for; `PORT_FX_GALLERY_WARM=0` starts at exactly `_AFTER` |
| `PORT_FX_FORCE_B=<n>` | developer tool (`effect_module_host.c`): every monster's basic attack (kind 0) runs the code of module `b<n>`, started by the battle's own code in its own context (target masks, camera, timing). The way to look at one module in a natural battle: `PORT_SEED=5 PORT_FX_FORCE_B=111`, first attack at game frame 2300 |

## Design

**Which modules.** `tools/gen_effect_modules.py` runs at CMake configure time (so a module that becomes complete joins the build by itself
when CMake reconfigures; the sources are configure dependencies). A module is complete when every `@text` marker of its source has a definition
and `_prolog`, `_epilog` and `_unresolved` are defined (the same rule as `module_bodies.py --status`; it needs no disc). It writes into the build directory:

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
  rewritten by a script, handles for textures as now), or build the effect sources for a 32-bit-pointer data model. Nothing outside the port and the
  eight `FX_P32` declarations depends on it.

## Decomp-side edits (all small; GameCube objects unchanged except where stated)

The three bodies fixed below change the GameCube objects of the modules that include them (none is a matched unit: a function that
matches could not contain the bug); the decomp's gates stay clean.

| File | Change | Why |
|---|---|---|
| `decomp/include/effect/lib/fxlib.h` | `FX_P32` macro (`__ptr32 __uptr` under `TARGET_PC`, empty otherwise) on 8 pointer members | 32-bit pointer members on the PC; same text for CodeWarrior |
| `decomp/src/effect/b119.c` | `void* tex[3]` is `GameTexBuf* tex[3]` with three casts at `asset_get_image` | b119's own struct held 8-byte texture pointers; same code on the console |
| `decomp/src/effect/lib/prim/fx_blur_step.inc` | `fx_tex_slot_get(3); efb_tex_capture(NULL, 0, 1);` is `efb_tex_capture(fx_tex_slot_get(3), 0, 1);` | **real bug of the C**: the original passes the result of `fx_tex_slot_get` (still in r3) on to `efb_tex_capture`; the C passed NULL, which crashes the host (b081 in mission 1's first battle). `equiv_check` does not see an argument taken from a result left in r3 |
| `decomp/src/effect/lib/funnel/fx_fn_update.inc` | `FxFnUpdScratch.pad10` 0x1000 -> 0x14D4 | the original frame has 0x14E4 bytes between the scratch (`addi r30, r1, 0x10c`) and the saved registers (`stwu r1, -0x1600`); the bodies it passes the scratch to write that far. A stack-cookie failure on the host (b000, b172, b173) |
| `decomp/src/effect/lib/funnel/fx_beam_step.inc` | `FxBeamScratch.rest` 0x6390 -> 0x63B0 | same, frame `stwu -0x65c0`, scratch at r1 + 0x200, saved registers at 0x65B0 (b008, b133 to b135, b156); the halo view is 0x6398 bytes |

`effect_views.py` lists, besides the views, every cast of a stack object to a bigger view (`OVERRUN RISK`); it reports only
`fx_fn_update` for `FxFnScratch` (0x2088 bytes, of which only the first 0x1088 are fields: its tail is `pad1088[0x1000]` padding), which is harmless.
Only a frame size from the asm tells a scratch's real size: a new body that passes a stack scratch to bigger typed views should be compared
with its `stwu` and the `addi rN, r1, K` of the scratch.

## MSAA and depth copies

The game's **model draw** (`model.c`), not an effect module, asks for a depth copy: a model with a colour or blend effect (a fade, a
transparency, a status colour: `blend_a != 0`, a colour other than 0x80808080, or a callback) is drawn through the *capture pass*
(`efb_tex_capture <- tex_slot_capture <- model_pass_capture <- model_draw`), which first copies the frame into the render textures of
slot 1 (colour, format 4) and slot 2 (**depth, format 0x13 = `GX_TF_Z16`**: `tex_slots_init_scratch` creates the three render textures
4, 0x13 and 5), draws the model, and composites. `model_pass_clear_quad` later restores the depth from slot 2 by drawing a screen quad
with `GXSetZTexture(GX_ZT_REPLACE, ...)`. The effect modules copy only slot 3 (the colour screen copy, `fx_blur_step`,
`gfx_queue_tex_capture(3, ...)`). Aurora aborts on a depth copy from a multisampled EFB (`Depth tex copies from multisampled EFB targets
are not supported`, `lib/gfx/encoding.cpp`), so with `graphics.msaa` at 2x or more the battle demo would end the process.

**The port-side handling** (`src/port_gx_copy.c`): the shim `<dolphin/gx.h>` redirects `GXSetTexCopyDst` and `GXCopyTex` to
`port_GXSetTexCopyDst` / `port_GXCopyTex`. A copy whose destination format is a depth format (`GX_TF_Z8/Z16/Z24X8`,
`GX_CTF_Z4/Z8M/Z8L/Z16L`, Aurora's own list) while `graphics.msaa` is above off (the value Aurora was started with) is **not
forwarded**; the first occurrence per caller is logged once (`[gx] depth-format EFB copy skipped (MSAA 2x; ...): dest ..., from
efb_tex_capture <- ...`). Everything else, and every copy with MSAA off, goes through unchanged (the self test checks the predicate and
the counter). `PORT_SKIP_DEPTH_COPY=1` forces the drop at any MSAA (Developer tab, restart switches).

**What the player loses: nothing visible today.** Aurora's `GXSetZTexture` is an empty stub (`lib/dolphin/gx/GXTev.cpp`, `// TODO`), so
the saved depth is read by nothing: the restore quad draws at the far plane whatever slot 2 holds, with MSAA off and on (a battle with
`PORT_SKIP_DEPTH_COPY=1` and MSAA off is pixel-identical to one without it). If Aurora ever implements Z textures, the depth copy matters
and a multisampled-depth variant of Aurora's depth conversion pipeline is needed (`tex_copy_conv.cpp`: `texture_depth_multisampled_2d`,
`textureLoad(depth, coord, 0)` reading sample 0, bound when `msaaSamples > 1`, as `snapshot_depth` already does for the depth snapshot).
Until then the upstream fix is to replace the `Log.fatal` by a warning and skip the copy, which is what the shim does.

## Self tests (`--selftest`)

`port_selftest_effects.c`:

* the module table: not empty, z310 in it, a lookup of a module that is not in C finds nothing, names match `(kind, id)` and archive letter, every entry has
  its pointers, names and `(kind, id)` and entry points are unique, every work struct fits 0x8000 bytes on the host;
* texture handles (NULL is 0, distinct, stable, translate back, a number never issued is NULL) and the work areas (all four below 4 GB, 32-byte aligned, 0x8000 apart);
* a scripted effect through the loader (z310, the black fade): load, start in a slot, the create call clears `{phase, alpha}` in the slot's work area,
  alpha rises by 8 per tick up to 0x80, then phase 1 and result 1, a pause request is taken and the paused slot still gets its entry call, the console's arena
  area of the slot is untouched, stopping the slot runs `on_end` once, the module goes idle, linked again, idle, and is unloaded;
* every module: with the battle's effect textures loaded (`Texture/4_battle/battle_effect.tpl`; without them the chain modules return early from their create
  call and tick an unset area), a camera, and the prim buffer rewound like a frame start, each module is created, ticked 12 times (or until it ends) and stopped
  in a private canary-filled work area in the low 4 GB: no crash, nothing written past the 0x8000 bytes, nothing passed to the game that is not a handle
  it issued. Some modules touch bytes after the end of their typed work struct by design (the sub-areas that follow it, for example the
  orb set after the chain top);
* the camera ("Camera shake modules"): the nine camera-shake modules that are in C run to their end with the 3D camera selected (`cam_select(0)`, as the scene's update has it) and neither the 3D nor the
  HUD camera's eye and interest may differ afterwards; a negative check starts b111 with the HUD camera selected and ticks it in the 3D pass, which must put the HUD camera's pose on the 3D camera (4 checks).

* the library's square root and aim ("The aim of the effects"); immediate GX in the module test ("Immediate GX in the module self test").

The stub's own test forces the stub for the module it uses.

## Tools

* `tools/gen_effect_modules.py` (configure time; `--list` prints the complete modules).
* `tools/effect_views.py --build-dir <cmake build dir> [--modules b012 ...] [--jobs 8] [--out report.txt]`: the view check described above, the
  stack-overrun check, and a layout comparison of every effect struct between i686 and x86_64 (`0 ... differ` is the goal; it takes a few
  minutes per hundred modules on 4 jobs). Run it after the decomp completes or changes modules.
* `PORT_FX_GALLERY` and `PORT_FX_FORCE_B` (above).

To check the modules after a change: the gallery over a battle demo (every module must start and end by itself, no crash), the battle
demo over a range of seeds, `playability_flows.py win` and `soak`, and the hit sounds (a WAV dump of the battle demo with C effects against
`PORT_EFFECTS=stub`: the attacks have sound only in the C run).

## What is not verified

* Most modules against the console: only those in "Console comparison", "Rocket sparks and b161's blur against the console" and the
  funnel ("The aim of the effects") were compared with Dolphin. The others were judged by eye on the PC.
* Timing of a hit against the animation (the hit lands when the effect says; looked right, not measured).
* Modules with `arg` other than 0 in the gallery (it starts every module with variant 0 and the masks `0x100` / `0x1`); the battle demos
  and flows use the real ones.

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

## Open problems

1. **Chain modules (b001, b003, b127)**: when `CH_INIT` fails because a texture is missing (the effect texture file is not loaded) the
   create call still returns 0 and the orb area stays unset, so the first ticks read an uninitialised area. The console has the same code
   path; it never happens in a battle because the file is loaded.
2. The effect texture file is loaded by the battle scene; a module started outside a battle (the gallery needs one) gets NULL textures.
3. **b160** (`fx_cbolts_step`): `(rand() >> 4) % n` has `n == 0` when both ends of a bolt are at the same point (`battle_model_attach_pos`
   finds no handle), which traps on the host where the console's `divw` by zero does not. It does not happen with valid handles, but it
   is a divide that would crash the PC build if a bolt's ends ever coincided.

## Console comparison

Dolphin against the PC on the title's battle demo, with an effect started on both sides at the same point. The comparison is of the
effect's own look (shapes and timings by eye and by brightness and sharpness traces), not pixel by pixel: the two sides have different
clocks and the frames do not line up.

### Steering the console

Dolphin `[OnFrame]` RAM patches in a `GameSettings/GYFEA4.ini` of a scratch user directory, with frame dumps on (one dump is one game frame):

* **Demo steering** (`title_update`, each `lwz rN, X(r1)` of the four `HSD_Rand` results replaced by `li rN, value`): `0x800CFA44`
  mission, `0x800CFAE0` army slot, `0x800CFB30` arena, `0x800CFB70` time of day. Two runs with the same patches are pixel-identical for
  the first 2,300 battle dumps; the battle starts at about dump 2200. On the PC, `PORT_SEED=5` is arena 5, dusk, mission 1; seed 13 is
  arena 1, day, mission 0, army slot 1 (seed 7 = arena 8 day, 3 = arena 1 night, 4 = arena 2 day).
* **Starting a module**: a code cave (code at `0x80001900`, variables at `0x80002F00`) entered from `battle_score_display_update`, a
  leaf `void` function the battle calls every tick (its first instruction, `lis r3, 0x801C`, is re-executed at the end of the cave). The
  hook must be in code that has **never run before the patch is applied**: Dolphin installs `[OnFrame]` patches on the first frame, and a
  function that already ran keeps its stale JIT block. The console loads a module **asynchronously** (`effect_module_load` only queues
  the DVD read; the PC reads synchronously), so the create call must come a few ticks later, when `effect_module_find(kind, id)` returns
  a module: phase A calls `effect_slots_status(-1,-1)` (nothing running) and `effect_module_load(kind, id, 1, 0)`; phase B (polling)
  calls `effect_start_simple(kind, id, arg, 0x100, 1)`, the same masks as `port_fx_gallery.c`.
* While a module runs, the demo's script waits (the battle checks `effect_slots_status`), so runs with an effect leave the control run's
  timeline at the start. Runs of **different modules share the same battle state**, so one run against the others (or a per-pixel median
  of several) isolates the module's own drawing. The orange hit cloud in every console run is the battle's own (the hit the demo plays
  when its script resumes), not a module.

### Verdicts

1. **b080, b097, b119** draw on the console and on the PC alike; their visible part is at about tick 90 to 130. b080 (screen-copy
   glow): a faint glow around the attacker and a bluish haze on the floor from the first ticks, then a white starburst and an orange
   cloud. b119 (a hand-written draft): a puffy white-blue explosion at the target at tick 90 to 140 on both. b097: a large white flash,
   then a white sphere with a ring and a flat expanding ring with an orange cloud.
2. **b111, b112, b138** draw a module-specific burst with a dust trail (b111 white burst with purple rays, b112 gold burst, b138 a beam of
   sparks and a burst) with the camera above the ground; b111 in a natural battle on the PC matches.
3. **Arena 1 by day, long thin shadows** of staffs and spears and compact body shadows: the same on both (`lighting.md`, "Results").
4. **The funnel (b000)**: the console draws the model shells around the attacker and the starburst of the helices at the target, the
   same parts the PC draws ("The aim of the effects").

## Camera shake modules

Ten modules (b014, b047, b053, b070, b097, b111, b148, b160, b165, b166: `cam_get_eye(-1, &w->shake.eye)` in `decomp/src/effect`; b127
does the same through its chain init but with slot 0) save the camera's eye and interest in their create call, shake the camera for a
number of ticks and write the saved pose back when the shake ends (`cam_set_eye`/`cam_set_interest` with slot -1). With slot -1 the
game's helper `cam_get_cobj(-1)` picks "the camera in use": the HSD current camera while a camera is pushed, else the model camera while
one plays, else `g_cur_cam_slot`. The game starts an effect inside the scene's update (`scene_update`, inside main.c's
`if (cam_select(0))`), where `g_cur_cam_slot` is 0, the 3D camera. A module started with the HUD camera selected (slot 1) saves the HUD
camera's pose (eye (0, 0, 0.1), interest (0, 0, 16384): the arena's origin at ground level), and the write-back, which runs in the 3D
pass, puts that pose on the 3D camera: a camera below the ground, which the battle keeps until its next cut, so every effect after it
looks wrong too. So a harness that starts modules must select the 3D camera for the start call, as the gallery does
(`cam_select(CAM_SLOT_3D)`, then the previous slot back; `PORT_FX_GALLERY_HUDCAM=1` reproduces the mistake). `effect_start` prints the
camera state in the `PORT_TRACE_EFFECTS` start line and warns once when an effect starts with another camera than the 3D one selected (not
while a camera is pushed: the event script's draw pushes one). Every effect start made by the game's own code sees camera slot 0, stack
depth 0 and no model camera.

**What the modules do to the camera.** The saved pose is the camera's at the module's *start*. If the battle moved the camera during the
effect (its own timed moves, `battle_cam_place` -> `cam_fx_start`), the end of the shake would put the camera back at the start pose; the
battle waits for the effect it started, so a natural attack does not move the camera meanwhile.

## Split-screen openings in the gallery: run them from their own monsters

z008, z020, z168 and z171 open with a picture of their own monsters (handbook, the "split screen" opening). z020 and z171 take their
models from the attacker mask (`c`) by model id, and the first frame draws just those into slot 3 (z008 and z168 draw by model id too;
their starts were not read for this). Started from any other
monster, as the gallery does with its default mask `c` = 1, the picture is empty and only the module's overlay shows (z020 and z171:
cyan and violet vertical streaks). To see the real picture, give the demo's player side those
monsters with a scratch data mod (`[start_unit.0.0]`..`[start_unit.0.4]`, the units the battle demo picks from; levels above the
special's `fx.req_level` if the demo should also use the special by itself) and name every one in the mask:

    PORT_FX_GALLERY=<dir> PORT_FX_GALLERY_MODS=z020 PORT_FX_GALLERY_ARGS=100,3 PORT_SEED=5 PORT_TURBO=1         yugioh_fk --mods-dir <scratch mods> --card-dir <scratch> --windowed --mute --frames 8000

with monsters 24 and 34 (Dark Magician and Dark Magician Girl) for z020, 170 and 171 for z171 (mask 3: monsters 0 and 1 of side 0),
the two Battleguards for z008 and the three Harpie Ladies for z168 (mask 7). Both z020 and z171 then show their two monsters, the same
as in a battle where the monsters use the special themselves. z008 and z168 were not run this way.

## Effect look suspects

Pictures of b000, b011, b136, b161 and z168 that looked wrong in gallery shots are not PC rendering bugs. Each was checked in a real
battle with its own monster: a scratch start-unit mod that fields the monster in all five of the demo's player units, autoplay shots N
frames after the attack starts (battle phase 0x1A for a basic attack, 0x2B for a special).

* **b000 (Blue-Eyes) and b011 (Meteor Dragon): draws skipped while their pipelines compile.** Aurora compiles a pipeline it has not seen
  in the background and skips every draw that needs it until it is ready (`pipeline_cache.cpp`, `PipelinePriority::Normal`, "async skip
  draw"). An effect's own point light gives the ground and the monsters new lighting pipelines, so on a cold shader cache
  (`PORT_CACHE_DIR=<empty dir>`, or the first run of an API) they vanish (a black ground, a dark lower half), and the beam, the HUD
  (D3D11) and the smoke can go too; in turbo the game runs many frames while a compile takes its real time. The starter pipeline cache
  (`pipeline-seed.md`) covers these; the gallery flags shots taken while pipelines compile (`port_fx_gallery.c`), and
  `known-issues.md` lists what is left.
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
  faint alpha that the console rounds to 0 could stay slightly black on PC; the console shows the same black, and the alpha precision
  makes no measurable difference (next section).
* **z168 (Harpie Ladies): the panes fill one after another.** With all three Harpie Ladies fielded (167 to 169), the real battle shows
  pane 1's Harpie by frame 12, pane 2's from about frame 18 to 21 and pane 3's from about 25 to 27, then the white flash at frame 29.
  EFXLOOK's shots at 12 and 30 just missed panes 2 and 3.

## Rocket sparks and b161's blur against the console

The title's battle demo on both sides with the module started the way the gallery does (masks `b=0x100 c=1`, variant 0): on the PC
`PORT_FX_GALLERY` at 640x480 4:3, MSAA off, 30 fps; on the console the effect cave of "Console comparison". The two demos do not show the
same monsters or camera, so the comparison is of the effect's own look.

* **Rocket sparks (b120, z175; Aurora patch 0001, release checklist D6).** On the console the sparks (`fx_rkt_sparks_step`'s textured
  wide line strips) are short solid orange-yellow dashes with a bright head, about 2.3 to 2.4 pixels wide. With patch 0001 the PC's are
  the same width and look; without it b120's were nearly invisible and z175's short sparks missing (`lighting.md`, "Mission 1 against
  the console", item 3).
* **b161's blur in the flash: the console shows the same black.** In Dolphin the target turns into a black silhouette inside the white
  flash with thin black lines radiating from it, as on the PC. The amount of black follows the target's size on screen, not the alpha
  precision: converting RGB5A3 copies at the format's precision (alpha 0xE0 and more opaque with 5-bit colour, otherwise 3-bit alpha with
  4-bit colour, the console encoder's rule) changes nothing measurable, because the copied alpha is in practice 0 or at least 0xE0, so the
  port keeps 8 bits. Seen but not followed: in the flash the console's background goes fully white where the PC's leaves the far forest
  pale; the two demos frame different scenes, so this is not a measured difference.

## Immediate GX in the module self test

The flare modules (b035, b048, b096, b151: `fx_flare_draw`) grab the screen into texture slot 3 unconditionally (`fx_quad_texture` mode 4: `efb_tex_capture`,
colour/alpha/Z state changes, `gfx_fill_backdrop`'s full-screen prim, which `gfx_draw_prim` draws at once). Those are GX writes into Aurora's FIFO, not queued prims. In a
battle they run inside the frame; `test_every_module` runs the modules before the first frame, where such commands would pile up and kill
Aurora's FIFO thread at the first real frame (`Ignoring nested GX_CMD_CALL_DL`, `FATAL: unsupported primitive type 192`). The test calls
`port_fifo_discard()` after each module (nothing is published before the first frame, so Aurora allows it).

`model_capture_simple` (draw a model slot into a screen copy) returns the texture it drew into; `fx_flare_draw` stores it in a 32-bit `GameTexBuf*` member, so the prelude
redirects it (`port_fx_model_tex`) to hand out a texture handle like `asset_get_image` and `fx_tex_slot_get` do; otherwise the upper half of the pointer is lost.

## The aim of the effects

`fx_sqrtf` (`decomp/include/effect/lib/fxlib.h`, the refined `sqrtf` of the original) calls the CodeWarrior intrinsic `__frsqrte`.
Without a prototype clang assumes `int __frsqrte()`, takes the result from the wrong register, and `fx_sqrtf` returns garbage (infinity):
then `atan2(len, dy)` gives exactly +-pi/2 and **the pitch of every aim is +-90 degrees whatever the height difference of the two monsters**
(the heading is independent of the root), and the splines that normalise by a length (`fx_spline3`) get NaN. The visible case is
Blue-Eyes White Dragon's beam (monsters 0, 172 and 173; the funnel modules b000, b172 and b173, `decomp/src/effect/lib/funnel/`):
`fx_fn_update` builds the effect's aim from the two attachment points (`pitch rx = atan2(sqrt(dx*dx + dz*dz), dy)`, `heading ry =
atan2(dx, dz)`, `decomp/docs/game-engine.md` 3.7 "Aim") and keeps the matrix the mesh band (`fx_fnband_draw`) and the two ring fans
(`fx_rings2_draw`) are drawn through, while the guide line (the purple beam), the helices and the lattice are world-space points, so with a
wrong pitch the beam goes to the target and the mesh around it does not. The console's asm (`frsqrte`, three Newton steps, then
`bl atan2`) takes the real pitch.

The guards:
1. `fxlib.h` declares `extern f64 __frsqrte(f64 x);` (the GameCube objects are byte-identical).
2. The module wrappers compile with `-Werror=implicit-function-declaration` (`CMakeLists.txt`, a source-file option that comes after
   `decomp_env`'s `-Wno-...`), so a body that calls a function without a prototype fails to build instead of returning garbage.
   `effect_layout_asserts.c` is excluded (it includes `fxlib.h` without the game declarations and never emits the inline bodies).
3. The self test (`port_selftest_effects.c`, `test_library_sqrt_and_aim`) runs a generated probe unit (`effect_probe_gen.c`,
   `gen_effect_modules.py`: `port_fx_probe_sqrtf`, `port_fx_probe_aim`, compiled with the effect flags): `fx_sqrtf` of 25, 2, 1e6, 0 and
   -4, and `fx_beam_aim` for six lines (level, pitched down, pitched up, steep, straight up, diagonal) against `atan2` in double.

Users of the root, by body: the funnel (`fx_fn_update`), `fx_beam_step`, `fx_wave_update`, `fx_swirl_update`, `fx_scrmesh_step`,
`fx_streams_update`, `fx_rib_step`, `fx_rite_update` (aim through `fx_beam_aim`); `fx_beams_step`/`fx_beams2_step` (the pitch of each
beam), `fx_tails_step`, `fx_tails2_step`, `fx_tailgen_step` (the pitch of every tail segment), `fx_motes256_step`, `fx_tubes_step`,
`fx_prisms_step`, `fx_cones_step`; `fx_spline3`; and module bodies with their own `fx_sqrtf` call. The difference grows with the height
difference of the two attachment points, which a big or flying monster has. `PORT_FX_GALLERY_AFTER=<n>` sets when the gallery starts its
first module (66 is the console cave's tick 60).

## Effect skins and what a module asks of the models

Mods can choose a monster's basic-attack module (`basic_effect`) and give its attack effects a skin (textures of the battle effect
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
