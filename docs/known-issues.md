# Known issues (PC port)

Problems found by playing, with what is known and what a fix needs. Newest first. Move an entry to the doc of the
area that fixes it once it is fixed.

## 2026-11-03: online versus, the guest's arena black at a battle's start; frame generation frozen after a long present - FIXED (2026-11-03, lane FLASH144)

**What happened (owner's report).** "I did the versus match and one monitor is 144hz, and the background arena flashed black at the
start." Both programs ran on one PC, `graphics.fps = 144` with frame generation, MSAA 8x, 4x, `versus.mirror = on`.

**Cause 1, the one seen: the guest's turned view** (not the frame rate, not the pipelines). For about three seconds after a battle's
fade-in, while the monsters come in, the game copies the picture into a texture, clears it and draws the copy back with its
screen-space prim matrix; the guest's turned view turned that matrix too, so the copy was drawn off the screen: the arena stayed
black under the HUD and the entering monsters, right on every 16th tick only (a flicker). The host's view and `versus.mirror = off`
were fine; 30, 60 and 144 fps, frame generation on or off, all the same. Fixed in `port_vs_view.c`
([versus-online.md](versus-online.md), "The screen-space prims are not turned"): 177 of 248 frames after the fade-in over half black
on the guest before, 0 after (flight recordings of an online pair on 127.0.0.1 with the owner's settings).

**Cause 2, found on the way: frame generation could stop presenting for good.** One present longer than a tick (Aurora's pipeline
wait at a battle's start on a cold shader cache) left every later present out: the picture froze on the battle's black fade while
the game ran on. Probably not what the owner saw (the owner's caches were warm, and a freeze is not a flash), but the same moment. Fixed in `port_framegen.c`
([frame-rate.md](frame-rate.md), "Pacing", the two limits); `tools/framegen_stall_test.py`.

**Ruled out** (measured, warm and cold caches): skipped draws. With a copy of the owner's caches no pipeline is compiled at a
battle's start and no draw is skipped (`PORT_FRAMEGEN_TRACE=1` prints Aurora's counters per tick); cold and shared by two programs,
21 and 10 draws are skipped in the first two battle ticks, inside the black fade. Frame generation's in-between frames, MSAA 8x and the
4x targets showed no black frame on the host at 144 fps.

**Check on your screen.** An online match, both windows: the guest's arena stays up while the monsters come in.

## 2026-11-01: many copies of a heavy prop ended the game and the toolkit's 3D view - FIXED (2026-11-01, lane HEAVYPROPS)

Found by lane TKSTAGEPROPS: about 24 copies of arena 1's tree ring (`battle:1:3`, 175 KB of display lists) closed the toolkit's 3D view
right after a frame. The game did the same: 20 copies on arena 1 (debug menu PREVIEW or BATTLE) and 60 on stage 3 (y04's map) ended it
with `abort()` in Aurora's `push` (recording.cpp:285) from `draw_prim`'s merge path (command_processor.cpp:524), on the GX worker
thread. Cause: a frame's vertex (5 MiB), index (2 MiB), uniform (24 MiB) and storage (8 MiB) buffers are ranges of a mapped staging
buffer of fixed size, and a push past the end of one aborts; the index buffer filled first (2.2 MB with 20 tree rings: each copy adds
170 KB of vertices and 84 KB of indices every frame it is drawn). Some of the runs before the fix showed no crash report and a hung
window instead (the abort on the GX thread; not looked into further). Fixed by Aurora patch 0004 (the buffers grow between frames, a
draw that does not fit is left out whole for that frame only), a display-list budget for props (8 MB per place, a Mods-tab line per prop
past it) and a reservation of buffer room at install, so in-budget props never lose a frame ([props.md](props.md), "The budget";
[link-bringup.md](link-bringup.md), "Aurora pin").

## 2026-11-01: a cold first start drew the first frames of a duel or a map with pieces missing - FIXED (2026-11-01, lane HEAVYPROPS)

Seen by the map test lane (the camp's fort, Team Make Up's HP bars) and the props lane (a duel's first command-menu frame: the floor black,
the player's monster missing). Cause: on the very first start the starter cache's warm-up compiles 749 pipelines in the background for
about 47 s (D3D12); a scene reached before it is through needs pipelines still in that queue; Aurora moves them to the front, but skips
their draws until each is compiled. Paced, cold, straight into a duel from the debug menu 7 s after start: 665 draws skipped in 45 frames
(16 to 22 in each of the duel's first 40 frames, 43 in the four frames the command menu opens); y04's map: 60 in six frames. Fixed by
Aurora patch 0005 and the port's use of it: before a render pass is handed over for drawing, a frame waits up to 500 ms in all for the
pipelines its draws asked for (`PORT_PIPELINE_WAIT_MS`, 0 = off). The same duel: 11 draws skipped in the first two frames (the first
frame needs more than 500 ms of compiles, behind the scene's fade), longer frames instead (533, 270, 264, 150 and 204 ms, the warm-up's
first minute only); the map: none skipped, one 125 ms frame ([pipeline-seed.md](pipeline-seed.md), "Waiting for a frame's pipelines").
A warm start waits for nothing (ordinary duel and map runs: the same frames as before).

## 2026-10-31: a battle across a wall two cells thick crashed (arena 0x63) - FIXED (2026-10-31, lane WALLFIGHT)

Found by lane NEWMAPTEST on a toolkit stage whose compound wall is two cells thick: an enemy team pressed against the inside of the wall, a player team came at it from outside, both stopped at the two faces and still touched (the touch test uses the teams' radii, not the wall). Both teams were moving, so the battle point is their midpoint (`map_unit_check_contact`), here a wall cell: the map handed arena 0x63 to the battle and `battle_build_arena` read through `arena_def_get`'s NULL (access violation at frame 6020). The original does the same: the retail corridor maps 016 and 017 have wall cells with open ground on both sides at every corner (handbook 7.1; not seen in play). Since lane WALLFIGHT a midpoint on a cell no battle can use takes the nearest usable cell on the line between the teams, and `battle_enter` fights an arena with no `ArenaDef` in arena 0 with a log line ([new-maps.md](new-maps.md), "Walls and the battle's arena"). The repro now fights in arena 16 (the field outside the wall) and the battle ends; with a one-cell wall nothing changes.

## 2026-10-31: a GameCube controller through an adapter had a wider dead zone than the console - FIXED (2026-10-31, lane PADCARD)

The general stick deadzone (0.2441, Aurora's) zeroed a GameCube stick up to a raw ~24 of travel where the console's `PADClamp` takes
15, so a slight push did nothing and the first value past it was 10. Pads SDL reports as GameCube controllers, and the Switch Online GameCube controller (057E:2073), now take their own pair,
`input.deadzone_gc` / `input.deadzone_gc_c`, default 0.15 (Controls tab). Tested with a virtual pad SDL classifies as one, not with a
real adapter (release checklist H7). Values and design: [input.md](input.md), "A GameCube controller through an adapter".

## 2026-10-31: saves become 37 blocks (save version 3, 16-bit monster ids); an older build cannot read them - BY DESIGN (lane MONLIMIT)

With room for 9,809 new monsters ([monster-limit.md](monster-limit.md)) the save holds a roster record and a key for every id: the file
grows from 3 to 37 blocks (303,168 bytes of Aurora's 2,043-block card). An older save (version 1 or 2) is converted when the game starts,
before the card mounts; the original is kept in `Card A/_backup/` (never overwritten) and a notice says so once. A damaged older save is
left as it is. A build from before 2026-10-31 shows the game's damaged-save message (0x651) for a version 3 save and changes nothing
unless the player saves over it; the next start of a newer build converts that file again. Not verified with a real version 1 file
(synthetic ones in the self test only). The card-menu grid has 3,329 rows with every new monster installed; the main stick pages 4 rows
per repeat (a jump layer is a later lane).

## 2026-10-31: one malformed file made the whole memory card "damaged" - FIXED (2026-10-31, lane GCIQUAR)

A GCI file Aurora cannot take (a cut-off or padded save, another game's broken file, an empty file, another file under the save's name)
made Aurora refuse the whole card folder: 0x63C "THE MEMORY CARD IN SLOT A IS DAMAGED AND CANNOT BE USED." on every save and load,
without naming the file, and Format erases nothing on PC. Since lane GCIQUAR such a file is moved into `Card A/_unreadable/` before Aurora
mounts the card, with a notice naming it and its new place ([playability.md](playability.md), "Unreadable card files"). Left as before,
with a notice: more than 127 files and a folder that cannot be listed (whole-card causes: since lane PADCARD the notice names the folder,
and the count or the reason; nothing is moved, which files go is the player's choice; the game still offers Format, which does nothing
on PC), a file another program holds open, and a move that fails (the notice says the card cannot be used until the file is removed).

## 2026-10-30: the debug menu's PREVIEW (and BATTLE) of arena 19 hangs - NOT A PC BUG: the console hangs too

Found by lane PIPESEED (`prev19.py`), explained by lane CONSOLEFX. The main thread spins in `battle_cam_cursor_step` (battle.c, called from
`battle_cam_setup` in `battle_enter`): arena 19's `ArenaDef` has every camera cursor mask zero (read from the disc's `main.dol`, the PC's
table decode is right), so the cursor search never ends unless both random step counts are 0 (1 entry in 30). Dolphin with the debug
menu boot patch, `debug_var[0]` held at 19 and A pressed: the game stops at the scene hand-over, frame 630; with arena 18 it runs on
(handbook 1.5.1, "Arena 19 hangs the game"). Not fixed on purpose (the game's own behaviour in a developer menu). Mods can reach the
same loop, or a crash, through an arena's cursor masks, a terrain cell id of 19 or more, a script's arena byte or a debug duel's arena;
since lane ARENACHECK (2026-10-31) the mod loader refuses each of those where it differs from the disc's value, and the toolkit checks
them before it writes a mod ([mods.md](mods.md), "Arena values the mod loader refuses"). Since lane NEWARENA (2026-10-31) a mod can
take arena 19 over (`[new_arena.19]`: scenery, lights, fog and a camera); with such a mod installed the debug menu's PREVIEW and BATTLE
of arena 19 work, and the mod may name arena 19 in its own files ([new-arenas.md](new-arenas.md)). Without one the hang stays.

## 2026-10-30: draws missing while new pipelines compile (cold shader cache): black ground in effect gallery shots - FIXED for players (2026-10-30, starter pipeline cache); D3D11 unpaced runs still lose some

**What happened.** The effect look survey (EFXLOOK) showed b000 with everything below the horizon black for frames 12 to 120 and b011
with a dark lower half for frames 12 and 30. Neither shows in a real battle or in a second gallery run.

**Cause** (`effects.md`, "Effect look suspects"). Aurora compiles a pipeline it has not seen yet in the background and skips every
draw that needs it until it is ready. An effect's point light gives the ground and the monsters new lighting pipelines, so on a cold
cache they vanish for as long as the compile takes. In turbo (the gallery, autoplay) that is up to the whole effect: b000 had
pipelines compiling in 180 of its 181 frames. It happens with `PORT_CACHE_DIR=<empty dir>` and on the first run of each graphics API
(the configurations are shared, but each API compiles its own shaders into `dawn_cache.db`).

**Fix (lane PIPESEED, `pipeline-seed.md`).** The build ships a starter pipeline cache, `initial_pipeline_cache.db` next to
`yugioh_fk.exe` (749 GX pipeline configurations from the title, both effect galleries, the debug menu's arena previews and the three
stories; GX state only). Aurora merges it at every start and compiles it in the background, the title's pipelines first. Measured on a
cold cache, paced as a player plays (title and battle demo, 134 s): skipped draws 4,364 to 0 on D3D12, 3,257 to 0 on Vulkan, 40,711 to
0 on D3D11; warm-up 48 s, 25 s and 127 s; start-up a tenth of a second or so longer. Unpaced, b000 and b011 on D3D12: 265,541 skipped
draws to 0.

**Left.** On D3D11 one compile takes about 170 ms, so an unpaced run (or a player who reaches a new effect within the first two minutes
of the very first D3D11 start) can still miss draws: b000 and b011 unpaced 477,450 to 217,997. A mission, menu or effect variant no
generator run reached is compiled on first use as before. The gallery now waits for Aurora's queue to empty before its first module, so
its "pipelines were compiling" flag again means pipelines the module asked for. Since 2026-10-31 (lane SHADERMSG) the player sees "Preparing shaders N /
M" with a progress bar in the bottom right corner whenever compiling lasts over half a second (`pipeline-seed.md`, "The shader
message"; setting `graphics.shader_message`).

## 2026-10-22: no special attack could ever be used on PC (battle flag bytes in the wrong bit order) - FIXED (2026-10-22)

Found by the story runs' battle player (playability.md, "Story runs, part 2"): the command menu never enabled Z (special attack) for
any monster, at any level, also for monsters whose special unlocks at their level (Joey's army after Seto's story: 67 monster entries
have one). `BattleMonster` (`decomp/include/game/battle_types.h`) has four flag bytes that `battle.c` reads both through bit-fields
(`sb.active = 1` when the special is unlocked) and as numbers (`status_b & 1` in `battle_special_ready`). MWCC puts the first bit-field of a
byte in its top bit, clang in its bottom bit, so on PC `active` was bit 7 while the test read bit 0. Effects on PC until the fix:

- no special attack for the player, and none for the computer player either (`battle_ai_revive`, `battle_ai_heal`, `battle_ai_special` ask
  `battle_special_ready` too): its revive and heal specials and its 1-in-3 special attacks never happened;
- `(flags29 >> 3) & 1` (guarding) read the high bit of `link_b`, which is 1 for every monster without a linked ally, so every target
  counted as guarding there: the chances of `battle_special_attack_lands` and `battle_special_lands` used `unk3 * 20` instead of `unk3 * 5`, and the damage of
  attack skill cards (`battle_fx_damage`) was always halved;
- `(status_b >> 2) & 1` (status 6 blocks specials and items), `(status_b >> 1) & 1` (status 7 raises the hit chance) and the status
  tint of `battle_mon_fade` (both bytes) read other bits.

Fix: the bit-fields of the four bytes are declared in reverse under `TARGET_PC` (the console's members and order unchanged:
`233 files OK`, `main.dol: OK`), so every bit is where the console has it. Check: `port_selftest_battle_bits.c` (19 checks: each
bit-field alone against the console's bit, and the init's values read the way the code reads them). A scan of every union in `decomp/src/`
and `decomp/include/` that has a plain member next to a struct of bit-fields found no other such pair in use
(`build/cw/worker_tools/story2/bitscan.py`).

## 2026-10-21: crash at exit when started without `--disc` - FIXED (2026-10-21)

Started with no arguments, the port printed "Cannot open the game disc image" and then aborted in the flight recorder's static
destructor (`std::thread` still joinable): a crash report and exit status 3 instead of a clean exit. The early return now shuts the
recorder down, a static guard joins its threads on any other exit, and the message is also shown in a message box when the game was
started from Explorer (no console). `crash-reports.md`, "Exit paths".

## 2026-10-21: crash at start-up on Vulkan after an AMD driver update (before a restart) - NOT REPRODUCED, environmental

D3D12 device creation failed (`DXGI_ERROR_UNSUPPORTED`), Aurora fell back to Vulkan and a null function pointer was called inside
Aurora's own start-up (no port code runs there). After the restart Vulkan works (self test, title, mission 1). A player with a broken
driver for one API can now pick the other: `--gpu-backend vulkan|d3d12|d3d11` or the Graphics tab's "Graphics API" (restart).
`crash-reports.md`, "Vulkan start-up crash"; `display.md`, "Graphics API".

## 2026-10-21: story 1 mission 15 (Y15) cannot be held by the scripted player: JAKHUD falls at 08:59:44 - OPEN, needs a console check

Found by `story_run.py` (playability.md, "Story runs"). The whole army starts in base 0 at (1024, 128); at 08:30 the script turns Yami
Bakura's unit from base 2 toward JAKHUD (base 1, (-416, 192)), and he takes the empty base at 08:59:44, which ends the mission ("JAKHUD
falls to the enemy"). The fastest team (speed class 0, 0.75 units a frame) needs about 1,720 frames from base 0 to JAKHUD's edge; Bakura needs
about 950 after 08:30, and the clock runs 2 game seconds a frame, so a team would have to leave within about 70 frames of the briefing
closing (08:02); opening the base menu, choosing the team and the destination, and the departure itself take 150 to 400. Intercepting him on his way is farther still. Seven tries (defender first, everyone at once, Bakura's base) all lost
the same way, at the same frame. The story run passes the mission with `--assist 14:1` (JAKHUD's lose condition turned off by a script
mod; the fastest team then beats Bakura in JAKHUD).

Checked on PC: the clock adds 2 seconds per frame in the HUD pass, called once per frame; unit speeds are the five-entry table
{0.75, 0.6, 0.5, 0.4, 0.25} indexed by the first monster's speed class; Bakura's unit moves 0.5 a frame; the start positions are the
script's placements. Nothing points to a port bug, but nothing was compared with the console.

**Test guide for the owner (Dolphin or a console, story 1 at mission 15):** start the mission from a save at its world map menu, close the
briefing, and at once send the fastest team from the castle you start in to JAKHUD (the base west of it). Note the clock when Bakura
leaves his castle and when JAKHUD falls (08:59:44 on PC), and whether your team arrives first. If the console holds JAKHUD this way, the
PC is too slow somewhere (clock or unit speed): tell the port lane the two clock times.

## 2026-10-21: the map scene wrote two bytes past `g_map_units` after every battle - FIXED (2026-10-21)

`map_enter` (map scene enter) refreshes the player units' speed classes with a stale group index (8) on a return from a battle, an
original bug (handbook 7.1). On the console the stores land in the AX output buffers; on PC they hit whatever follows the array. Skipped
on PC under `TARGET_PC` (playability.md, "Bug found by the story run"). Nothing visible was traced to it before the fix.

## 2026-10-18: Dark Magician (z020) and Gemini Elf (z171) opening picture shows only streaks in the effect gallery - CLOSED (2026-10-30): the gallery's doing, not a PC bug

**What happened.** Both special effects open with a picture of the attacking monsters (each drawn with its own camera into one half of
the screen, copied into texture slot 3 by `efb_tex_capture`), and the two halves slide in from above and below. In the effect gallery
(`PORT_FX_GALLERY_MODS=z020,z042,z132,z171`, battle demo seed 5) both pictures showed only blue, purple and cyan vertical streaks, at 12
and 30 frames after the start. The rest of both effects drew and both ended by themselves (z020 after 429 frames, z171 after 260).

**Cause.** The gallery started the modules for whichever monster stood first on the demo's player side (target mask `c` = 1). Both
modules take their models from that mask by model id (z020: Dark Magician Girl 0x306 and one of the three casters 0x22, 0x2D1, 0x371;
z171: the elves 0x36A and 0x36B) and draw only those. With none of them in the mask nothing is drawn, the screen copy is empty, and
what remains is the module's coloured overlay on each half (texture 0x3E, cyan to violet): the streaks.

**Evidence (2026-10-30, lane K2, review build of 36f12d42).** A scratch data mod put Dark Magician (24), Dark Magician Girl (34) and
monster 159 (the third member of the debug duel with the two) at level 60, or the two Gemini Elves (170, 171) and monster 37 at level 40, into the five start units the
battle demo draws its player team from (`[start_unit.0.0]`..`[start_unit.0.4]`). In the demo battle the computer player used the
special itself (battle phase 0x2B, the linked special), and the in-app shots 6, 12, 20 and 30 frames after the start show Dark Magician
Girl in the left half and Dark Magician in the right half, and the red-haired elf on the left and the brown-haired elf on the right,
sliding in under the overlay; the beams, sparks and bursts follow as in the gallery. Started from the same team with
`PORT_FX_GALLERY_ARGS=100,3` (both monsters in the mask), the gallery shows the same pictures; with the old mask 1 and no mod it shows
the streaks again. Screens: `<scratch>/review/files/k2/` (`z020_battle_*`, `z171_battle_*`, `z0*_gallery_with_mod.png`,
`z020_gallery_old_streaks.png`); the scripts and the two mods are in the main checkout's `build/cw/worker_tools/k2/`. So the slot-3
screen copy works on the PC for these modules, and no port change was needed.

**Not checked.** A story battle in which the player picks the special (the demo's computer player used it; the battle code and the
effect start are the same). Not compared with Dolphin: the console picture was not needed for the verdict.

## 2026-10-14: Blue-Eyes White Dragon's beam is split: the effect around the beam does not aim at the target (user report) - FIXED (2026-10-14), to check on the user's screen

**What happened.** In Blue-Eyes White Dragon's basic attack (b000, b172, b173: the funnel) the purple beam went to the target but the translucent effect around it went off level, not at the target. The user suspected other effects of the same fault.

**Cause and fix** (`effects.md`, "The aim of the effects"). `fx_sqrtf` in the effect library called the CodeWarrior intrinsic `__frsqrte` without a prototype; clang took it for `int __frsqrte()` and the square root came back as infinity, so the pitch
of every aimed effect (`atan2(len, dy)`) was +-90 degrees whatever the height difference, and the splines that normalise by a length were NaN. `fxlib.h` now declares the intrinsic (GameCube objects unchanged, byte for byte), the module sources are
compiled with implicit declarations as errors, and the self test checks the root and the aim (it fails without the fix). 109 of the 126 modules in C used the root (list in `effects.md`): the funnel (b000 b162 b163 b172 b173 b181 b182), the beam, wave, swirl, scrmesh,
streams, rib and rite families, the tails and beam steps of about 60 modules, the spline trails and bolts, the tubes and cones. Not the presentation: 30 fps and 144 fps with frame generation, 4:3 and wide show the same.

**Check on your screen.** Let Blue-Eyes White Dragon attack a monster at another height (a flying target, or from the hill of an arena): the band around the beam should follow the beam to the target. Attacks with trails or a second layer around a beam
(the tails, spline and wave families; b074 and b086 looked different in the before and after sheets) may look different now, as the console draws them. Not compared with Dolphin at a pitched geometry (see `effects.md`).

## 2026-10-14: the REPLENISH garrison screen's windows jump between the edges and the middle in widescreen (found by the mouse flows) - FIXED (2026-10-14), to check on the user's screen

**What happened.** In the base menu's REPLENISH and HEALING commands, with `display.aspect = wide` and `display.hud_anchor = edges`, the garrison window and the supply unit's window were drawn at the screen edges for about
12 frames and in the middle for about 7 (plus one frame of hold), every 20 frames. 4:3 and stretch were not affected.

**Cause and fix** (`display.md`, "Anchor changes", cause 4). The tile cursor's pieces pulse from 16 to 18 units for 7 of every 20 frames (`hud_draw_tile_cursor`); at 18 the piece next to the right window came within the 2 units of touch
margin, so the two windows were one group, wider than 540 units, which the rule centres. The cursor's prims are now marked (a port-side wrapper around `hud_draw_tile_cursor`), attached to the window they overlap, kept out of its box and never
allowed to join two windows. Every HUD pass of 12 other mouse flows has the same anchors as before; REPLENISH and HEALING keep both windows at the edges for 60 of 60 frames.

**Check on your screen.** Open a base menu in a wide window, build a REPLENISH and a HEALING facility (or load a mission 2 game that has them) and choose the commands: the windows should stay at the edges while the cursor pulses.
Another decoration that pulses into a neighbouring window would show the same flip: `PORT_TRACE_HUD_ANCHOR=1` prints every group that changed its anchor, and a merged group much wider than the windows it is
made of is the thing to look for.

## 2026-10-11: monster shadows stretch and jitter with frame generation (user report) - FIXED (2026-10-11), to check on the user's screen

**What happened.** In the title's battle demo, with `graphics.fps = 144`, `graphics.interpolation = true`, `display.aspect = wide`, 4x internal resolution and MSAA 8x on a 144 Hz monitor, the monsters' shadows on the ground
stretched (some) and jittered (some). The user thought they had seen it before the sub-viewport snap and the depth-copy drop of the same day; it is neither.

**Cause** (`frame-rate.md`, "Shadows"). The shadow is a render-to-texture pass that frame generation interpolates (the casters' matrices and the shadow camera's projection), but the matrix the receivers read the map with
(`tobj.c`, shadow texture matrix = shadow camera's projection x view x inverse of the camera's view) is in the texture matrix range that is not interpolated, so an in-between frame drew the map at one pose and read it with the matrix of the tick's end:
the shadow was off by `(1 - alpha)` times a tick's change at the first present of each tick and snapped at the next tick (jitter), and its size followed the shadow camera's rectangle, which grows and shrinks with how far apart the monsters are (stretch;
6.3 percent and 70 texels in one tick in the demo's lunge). Only frame generation with interpolation on: 30 fps and interpolation off are exact at every aspect, resolution and MSAA setting.

**Fix.** The shadow receivers' texture matrices are marked where the game makes them (`tobj.c` compiled with one function redirected, `port_shadow_gx.c`) and interpolated with the shadow pass (`port_framegen.c`, `ShadowRec`); `PORT_FRAMEGEN_SHADOW=0` brings the old behaviour back.
At alpha 0 the replay now reproduces the live frame's shadows (about 1,900 differing pixels per frame before, about 100 now in the quiet ticks; 2,700 and 4,700 before at two ticks of the story's first battle, 0 and 10 now), the evenness of the steps between presents inside and across ticks is 1.00 (was 1.53), the 30 Hz picture is pixel-identical, 856 self tests pass.

**Check on your screen.** A battle with monsters moving (the demo's lunges, a real fight) at 144 fps: shadows should follow their monsters smoothly, keep their shape and not step at 30 Hz.
Not covered: long thin shadows from a low sun (arena 1 by day, dusk arenas) are what the game draws at 30 Hz too (not compared with Dolphin); the soft-shadow blur of the game is off in the demo and battles (0 passes); effects' glows still step at 30 Hz.
If a shadow still looks wrong, `PORT_FRAMEGEN_SHADOW=0` (the old behaviour) and the flight recorder (F10) show whether it is this.

## 2026-10-11: flight recorder: crash in the collector thread at teardown - FIXED (2026-10-11), to check on the user's screen

**What happened.** One crash in the flight recorder's collector thread (`port_flight.cpp:250`, a `memcpy` into an entry's pixels) while the recorder was being torn down.

**Cause and fix** (`flight-recorder.md`, "Teardown"). An entry whose capture was queued but whose render-thread task had not run yet looked free to the ring; switching the recorder off, a change of
the frame size and the shutdown freed entries that the render thread, a map callback or the collector still wrote to. `Entry::inflight` now keeps an entry alive until the last step of its capture
is done; shutdown synchronises the render thread and drains the read-backs before anything is freed. The new toggle self test crashed the old code three runs out of three (access violation in
`collector_main`) and passes on the new one; 12 shutdowns with captures in flight, switching off during a save, and exit while recording are covered too.

**Check on your screen.** Record, toggle the recorder off and on in the Developer tab many times (also while frame generation runs at 144 Hz), then quit while it records: no crash and no
`crash/` report.

## 2026-10-11: battle UI jitters back and forth in widescreen (user report) - FIXED (merged 2026-10-11), to check on the user's screen

**What happened.** In battles and menus, parts of the 2D interface constantly jumped back and forth sideways. The user's settings:
`display.aspect = wide`, `display.hud_anchor = edges`, `graphics.fps = 144`.

**Causes found** (details, numbers and the fixes in `display.md`, "Anchor changes"):
1. **Frame generation (above 30 fps), the constant one.** The HUD pass sends one projection per anchor (left, centre, right); frame generation
   paired projections by their order in the tick, and their number changes whenever a HUD item appears or moves, so the in-between frames
   drew panels at blends between two anchors (battle panels 135-266 px away from their place, several times a second; seen in the user's
   own title-menu recording too). Fixed: the HUD's projections are not interpolated (`port_display_hud_projection`, `make_interp`).
2. **Target markers anchored like windows** (every rate): a marker crossing a third as the camera turned jumped away from its monster. Fixed:
   markers follow the 3D view (`track`), through the existing `port_battle_marker_note` hook; no decomp edit.
3. **One-frame merges** (every rate): map menu windows that touch for one frame while one of them opens were drawn in the middle for that
   frame. Fixed: an anchor change is drawn only when the rule gives it two frames in a row (per group).

**Check on your screen.** A battle and the map's menus at 144 fps, 16:9: panels, skill names and prompts should stay put between ticks;
target markers should sit on their monsters while the camera turns. `PORT_TRACE_HUD_ANCHOR=1` (Developer tab: "HUD anchor changes") prints any
anchor change that is left.

## 2026-10-11: models flicker with frame generation (above 30 Hz): FIXED (title menu too, confirmed by the user)

**What happened (user report).** The models flickered with `graphics.fps = 144` on the user's 144 Hz monitor, but not at 30 Hz:
- in Team Make Up, with three monsters in a team, only with some models (three Blue-Eyes White Dragons): wing sets jumped between dragons for single frames;
- on the title menu, when the user waits there.

**Cause (confirmed by the user's own flight recording, `flight/20261011_124808`).** Frame generation (`docs/frame-rate.md`) paired this tick's matrix writes with
the previous tick's by stream identity. Models drawn from the same data give identical streams, so they were told apart only by the order they were drawn in. The game
draws the three dragons in an order that changes (two of them swap places in the draw order about once a second), and the in-between frames then blended one dragon's matrices with
another's: 5 of the recording's 92 ticks had a pairing swap (2819, 2842, 2843, 2846, 2879) and 156 matrix writes were refused as jumps.

**Fix (2026-10-11, `frame-rate.md` "Identical models").** The matrix writes of a draw form a block, blocks of one mesh a group, groups drawn in the same rounds a family; a family is
matched with the previous tick's by minimum total motion (Hungarian algorithm), consistently for all the meshes of the same models, and a match that is not clear (another one nearly as good)
or that moves further than the jump limit is not interpolated. `PORT_FRAMEGEN_INST=0` brings the old pairing back.

**Evidence.**
- The user's recording re-paired offline with the production code (`yugioh_fk --framegen-offline`): only the 5 swapped ticks change, each pair gets the best partner (`1->0->2`),
  `flight_view.py` reports 0 swaps and 0 refused jumps (was 5 and 156); nothing else differs.
- Live at 144 presents per second (monitor 2, windowed, `PORT_DISPLAY_HZ=144`), three Blue-Eyes in CHALLENGE's Team Make Up, three 3 s recordings each: old pairing 3 swaps per recording and 12 / 21 / 12 frames flagged by the
  flicker measure (worst difference from the neighbours' average 0.88 to 1.12 of 255); new pairing 0 swaps, 0 flagged (worst 0.21).

**Title menu: fixed too (the user, 2026-10-11).** The title-menu flicker is gone with the same build, although the user's two title recordings (`124730`, `124750`) showed no pairing swap;
the viewer's measure flags only the logo's own 30 Hz shimmer there, which is the game's animation. Open: more than 64 identical moving models whose draw order changes are not re-paired (they keep the draw order's partner where it is clearly right, otherwise they
are not interpolated).

## 2026-10-11: Aurora aborts on a depth texture copy when MSAA is on - FIXED (2026-10-11), to check on the user's screen

**What happened.** With `graphics.msaa` 2x or more the battle demo died at game frame 2127 (`Depth tex copies from multisampled EFB targets are not supported`).

**Cause and fix** (`effects.md`, "MSAA and depth copies"). The copy is not an effect module's: the game's model draw (`model_draw` -> `model_pass_capture` -> `tex_slot_capture(2, ...)`) copies the depth of a model
drawn through the colour/blend capture pass into a `GX_TF_Z16` render texture. The shim `<dolphin/gx.h>` now sends `GXSetTexCopyDst`/`GXCopyTex` through `port_gx_copy.c`, which drops a
depth-format copy while MSAA is on (logged once per caller). The player loses nothing today: Aurora's `GXSetZTexture` is an empty stub, so the saved depth is read by nothing (MSAA off with the copy
forced off is pixel-identical to MSAA off over 28 paced frames of the demo, 90 copies dropped). The 7 "black lower half" modules do not use depth copies; the black half did not reproduce in
arena 5. Upstream suggestion: `fixup/msaa_crash_fog/aurora_msaa_depth_copy.diff`.

**Check on your screen.** MSAA 8x, the title's battle demo for a few minutes (it ran 150 s here with your settings, windowed, without an abort).

## 2026-10-11: crash reports are lost when the game is started from Explorer - FIXED (2026-10-11), to check on the user's screen

Reports are now written to `crash/crash-<date>-<time>.txt` next to the exe (`%LOCALAPPDATA%\yugioh_fk\crash` when that folder cannot be written; since 2026-10-29 `crash\` in the per-user folder, `crash-reports.md`), as well as to stderr, with the stack
(module+offset and symbols), the game frame and scene, the settings, the command line and the last 256 lines of Aurora's log; the process error mode keeps the Windows Error Reporting dialog off.
`PORT_CRASH_TEST=av|thread|abort|stack|crt|div[@frame]` crashes on purpose (developer-only). Details: `crash-reports.md`. The Help tab names the folder (text only).

**Check on your screen.** Start the game from Explorer, press F1, Help: the folder line. (To see a report: start with `PORT_CRASH_TEST=av` in the environment, which crashes at game frame 120.)

## 2026-10-11: night castle arena: scenery beyond the parapet draws solid black - FIXED (2026-10-11), cause: not fog; to check on the user's screen

**Conclusion: another cause, named: the shadow map's unrendered edge strip** (`lighting.md`, cause 5). The arena is 6 (castle rooftop), time of day 2 (night): `PORT_SEED=15` shows it.
The night fog is correct (Aurora's linear perspective fog is the GX formula; `PORT_GX3D_NOFOG=1` draws the same black with fog off). At your settings (wide, 4x, MSAA 8x) the framebuffer is 3413x1920;
there `512 * 3413 / 640` is 2730.4, so the shadow-map pass's viewport (a float-mapped `0 0 512 512`) ended inside a pixel, the last pixel column and row of the map were never drawn, and every
receiver outside the map's frustum (walls, trees, towers) sampled that edge: black. It happened at any framebuffer size whose scale is not exact (853x480, 1366x768, 1706x960, ...); 1280x720, 1920x1080
and 3x worked. `port_GXSetViewport` now snaps sub-viewports to whole pixels; the exact sizes are pixel-identical to before. Upstream suggestion: `aurora_viewport_snap.diff`.

**Check on your screen.** The battle demo on the castle rooftop at night with your settings (to force it: `PORT_SEED=15`): walls, trees and the tower beyond the parapet are dim but visible.
Other arenas at those sizes were probably affected the same way where scenery lies outside the shadow map (not looked at one by one). Not compared with the console.

**Not issues in the same shot.**
- The two logos (top left and bottom right) are drawn by the console's battle demo too.
- The logos look blocky at 1080p because the game's 2D art is 640x480-era texture art (see the HD texture packs idea in `docs/tool-ideas.md`).

## 2026-10-14: effect modules that save and restore the camera put it below the ground on PC - NOT A GAME BUG: the gallery's mistake, FIXED in the tool

**What it looked like.** In the effect gallery `b111`, `b097`, `b047`, `b148`, `b165` (and the modules run after them: `b049`, `b050`, `b112`, `b113`, `b138`, the first shot of `b018`) ended with a camera below the ground
plane (pale sky in the lower half, a dark horizon band, the camera "left the monsters"). On the console the same effects keep the camera above the ground.

**Cause (`effects.md`, "Camera shake modules").** Ten modules (b014, b047, b053, b070, b097, b111, b148, b160, b165, b166) save the camera in use when they start and put it back when their shake ends. The gallery started
them at the top of a frame, where the HUD camera is still the selected one, so they saved the HUD camera's pose and later wrote it onto the 3D camera; the next modules inherited it. The game starts effects inside the scene's update,
where the 3D camera is selected: the 46 effect starts of the game's own code in one gallery run and the 76 of the mission-1 win flow all saw the 3D camera, and 17 modules forced into natural battles
(`PORT_FX_FORCE_B`) keep the camera above the ground. **No play-through is affected**; the gallery now selects the 3D camera for its starts (`PORT_FX_GALLERY_HUDCAM=1` brings the old picture back), the loader warns when an effect
starts with another camera, and the self test checks the restore.

**Not an issue (checked against the console):** the thin long shadows of staffs and spears on arena 1 by day are drawn by the console too; `b080` really is a faint glow (also on the console); `b097` and `b119`
draw at tick 90 to 130 (the gallery shots at 12, 30 and 60 ticks miss it).
