# Playability: what plays, and how it is tested

What plays on PC from the title screen, how scripted runs play the game, and what is still not verified. The list of everything left
before a release is `release-checklist.md`.

* the opening movie (picture and sound; START skips it), "Movies" below;
* **all three stories** to their endings and clear-data saves: Yugi's 22 missions, Seto's 21, Joey's 10 (Joey started the game's own
  way from a clear-data save), each mission in its own process started from the previous one's save ("Story runs" below; with
  cheats, and Y15 with an assist);
* later playthroughs (Joey after Seto's story, S21 with its super-boss branch after Yugi's);
* mission 1 lost on purpose, and played again;
* saving at the world map menu, restarting, LOAD GAME (the same `GameData`), and the game's own messages for a missing, corrupt,
  truncated or wrong-version save, full cards and slot B ("Memory card edge cases");
* soaks of random input from the map and through the menus, one of them paced in real time ("The soaks").

Test runs use `--mute` unless a test needs sound, a scratch `--card-dir` (never the real memory card) and windows off the main monitor
(`testing.md`). Screenshots and WAV dumps are game content and stay outside the repository.

## Movies

The title scene's opening movie (`Movie/fka_opmv.thp`, 640 x 480, 1,024 frames at 29.97 fps, stereo ADPCM at 32 kHz, 34.2 s) plays on PC:
the picture, the sound, the START skip (from movie frame 240) and the hand-over to the title screen ("PUSH START") work, in a 4:3 window and
pillarboxed in 16:9. The sound equals an independent decode and Dolphin's dump (`audio.md`, "THP: verification"); the picture matches
ffmpeg's decode except where the title draws its own overlay over the movie.

### How the movie player runs on PC

The player (`decomp/src/game/thp.c`) is a state machine on a game thread, woken by DVD callbacks, that reads a THP file in pieces through the
loader's stream category, decodes one frame per logic tick with Aurora's `THPVideoDecode`, decodes the audio into a ring of six buffers,
and mixes the ring into the AI's DMA buffers from the AI's interrupt callback. On PC:

1. **The file's own words are big-endian** (header, component table, component infos, and the size words at the start of every frame):
   converted in place after each read by `thp_convert.c`, called from the loader hook in `dvd_host.c` (`file-conversion.md`, "THP movies").
2. **The player's thread.** `sdk_os.c` runs the thread whose entry was registered with `port_os_register_host_thread_entry`
   (`thp_host.c` registers `movie_thread_main`): resumed threads are run on the main thread, to their next `OSSuspendThread(self)`, which is a
   `longjmp` back to the scheduler. The thread is a loop that restarts at its top after every suspend, so running it from the top at each
   wake is exactly what the console does. The scheduler runs in `port_dvd_pump` (once per frame and after each loader request), so the
   whole opening of a movie (header, components, 20 frames prefetched) takes one pump; a callback never runs inside the call that queued
   its request, as on the console. The DVD loader's own thread stays inert (its work is `port_dvd_pump`). A thread entry that spins forever on
   an error state (`movie_thread_main` loops while `movie_player_step()` returns 0, which it does on the player's error and shutdown states) would hang
   the port as it hangs the console; only a corrupt movie gets there.
3. **The audio interface.** The player chains its AI callback to AX's and mixes into the buffer AX programmed. `snd_ai.cpp` models the DMA
   (`AIInitDMA` / `AIStartDMA` / `AIRegisterDMACallback`, a tick per AX frame that plays the programmed buffer and then runs the callback),
   `AXInit` registers `port_ax_step` as the callback, and the output stage takes what the AI plays (`audio.md`, "THP"). The AI buffers are
   right sample first, then left.
4. **`AIGetDMAStartAddr() + 0x80000000`** (a 32-bit physical address that cannot hold a host pointer): two lines of `thp.c` under
   `#ifdef TARGET_PC` call `port_AIGetDMAStartPtr()`, the register's host pointer.
5. **The picture** needs nothing: Aurora's `THPVideoDecode` writes the planes in the GameCube's I8 tile order, and `movie_draw_frame` draws
   them with its own four-stage YUV to RGB TEV set-up through Aurora's GX.

`port_selftest_thp.c` runs the player on the real opening movie through its thread, callbacks and the AI and compares the decoded audio
with an independent C decoder's, sample for sample; it also covers pause, stop and shutdown.

### Which movies the game plays, and the dev switch

The game plays exactly one: the title's opening movie (the debug movie viewer, scene 10, shows the same table of one entry). `Movie/fka_trial.thp`
(a 3,840-frame trial movie, 150 MB) is on the disc but named by nothing in the DOL, and **no event script starts a THP movie** (the
"movie" scripts of the event script player are dialogue, picture and model cut-scenes, `event.h`).

Dev only: `--movie-file Movie/fka_trial.thp` (or `PORT_MOVIE_FILE`) makes the title open another disc file as its opening movie (`thp_host.c`:
it replaces the table entry; the path must be on the disc); `none` plays no movie (the scripted flows use it). The trial movie plays the
same way; the title stops any movie at frame 880 (its own code).

## Autoplay: playing the game from a script

A timed `--input-script` breaks as soon as a fade, a movie or a random number moves the game by a few frames, and the story needs about
60,000 frames of presses. `--autoplay` (`input.md`, "Autoplay") closes the loop instead: once per game frame the game prints one line of its
state and takes one pad line back, at the PAD source (`PADSetVirtualStatus`), so the game runs its own input code on what the pad
"sends". The controller is `tools/autoplay.py` (`Game`: `step`, `hold`, `wait`, `press`, `wait_until`, `press_until`, `shot`) and
`tools/story_play.py` (boot to the hub, Team Make Up, the map scene; steer the map cursor; base menu orders; unit orders; battles).
`tools/checks/playability_flows.py` runs these scenarios and prints `[check] PASS/FAIL` lines (exit status 1 on a failure):

| Flow | What it does |
|---|---|
| `win` | NEW GAME, story, mission 1: both teams from the castle to Makhad, every battle, the capture, the results, the story hub, the Team Make Up menu of mission 2, START BATTLE, the map scene of mission 2 (about 40,000 game frames, 10 battles) |
| `lose` | the same, but only the first team goes; the team is beaten at Makhad (END_MISSION with 0), the mission is offered again |
| `saveload` | the win, SAVE at the world map menu, quit, restart with the same `--card-dir`, LOAD GAME, ASSEMBLE TEAM, START BATTLE, the mission 2 map |
| `emptycard` | LOAD GAME with no card folder, an empty folder, a corrupt, a truncated and a wrong-version file |
| `soak` | chaos input for N game frames (`--chaos`, `--seed`, `--menus` for the title on, `--paced` for real time) |

All of them run unpaced and muted with a scratch card folder (`--card`). `--movie` plays the opening movie and skips it with START.

The scripted player reads the state line only: a window waits for A, a battle's target selection (phases 0x15 and 0x16) wants A, Y or X
for a **living** target (A on a dead slot gets the game's error sound for ever), the base menu takes two A presses (open, then ENTER on
TEAM COMMAND) and its orders are only carried out when it is closed, a popup ("MAKHAD was liberated!") waits for A.

## Saving and loading

* **Offered points**: the world map menu after the mission's dialogues (Z, SAVE). The first save shows "PRESS THE A BUTTON TO BEGIN SAVING
  DATA", then "SAVE SUCCESSFUL."; a second save over a file shows the game's "OVERWRITE DATA. ... SAVE DATA NOW?" with **No** selected by
  default (A cancels it; LEFT then A overwrites).
* **The file** (Aurora's card emulation, `<card-dir>/USA/Card A/A4-GYFE-Yu_Gi_Oh_FK.gci`): the 0x40-byte GCI directory header (game
  `GYFE`, maker `A4`, file name `Yu_Gi_Oh_FK`, comment at 0, icon at 0x40), the two comment lines (`Yu-Gi-Oh!` / `The Falsebound
  Kingdom`), the banner and icon image (copied from the disc's `icon/card_y.bin`), the header (u16 checksum, u16 version) and the
  payload. `decomp/include/game/save.h` has the layout; version 3's size and layout are in `monster-limit.md` section 6. **PC saves are
  PC-native**: the header and the payload are in host (little-endian) byte order, so a GameCube save is not read and a PC save is not a
  GameCube save. `tools/checks/gci_check.py` reads a PC card file and recomputes the checksum (XOR of the payload's halfwords with
  0x4C6B, `save_checksum`).
* **Round trip**: a second process loads the save of the first (a different address space) and the state is the same: `GameData`'s saved
  part has the same CRC-32, and the loaded game goes on through ASSEMBLE TEAM and START BATTLE.
* **Host pointers past the payload**: the save writes the payload rounded up to 32 bytes, which takes the start of the player's
  `ArmySlot[0]` (on x64 two host pointers, `marshal_def`, `marshal_rec`). `port_save_image_out` writes zeros there before the checksum;
  the slot is rebuilt by `army_slot_build` before anything reads it, so a version 1 file with another process's pointers there loads too.
* **No data and bad data**, each through LOAD GAME from the title: no card folder, and an empty folder, give the game's "no data" message
  (`msg64d`, state 0x23); a payload byte flipped (the checksum catches it) and a changed version give the game's "data cannot be loaded"
  message (`msg651`). In each case A closes the message and the title menu is back. A truncated file is set aside at start ("Unreadable
  card files").

## Story runs: playing whole stories

`tools/story_run.py` plays a story mission by mission, **one process per mission**: the game starts, LOAD GAME loads the save written
by the previous process (the start of this mission; the GameData CRC after the load is compared with the one at the save), the world map
menu's START begins the mission, the map scene is played to its end, and at the next mission's Team Make Up menu the game is saved at the
world map menu and the process quits. Mission 0 starts with NEW GAME and saves at once. Every save is copied to `<out>/saves/mNN/`
(the start of mission NN), so `--from NN` resumes anywhere and one stuck mission does not block the rest (`--keep-going`).

    python tools/story_run.py --out <work dir>/run1 [--story 0|1|2] [--from N] [--to N]
                                   [--cheats onehit,invincible|none] [--assist MISSION:BASE] [--verbose]
    python tools/story_run.py --out <work dir>/run1 --report          # a table of the results, from <out>/results.json
    python tools/story_run.py --out <dir> --story 1 --from 10 --to 10 --jump [OPTIONS]   # no save needed (below)
    python tools/story_run.py --out <dir> --story 2 --joey-from <clear-data save's card folder>   # Joey after a finished story
    python tools/story_run.py --out <dir> --cheats none [--battle smart|plain] [--economy on] [--protect on]

`--jump`: a mission without a start save is started through the mission select (`--start-mission`,
[mission-select.md](mission-select.md); `OPTIONS` as there, e.g. `levels=keep,side=0`), saved at its world map menu like a NEW GAME, and
then loaded and played from that save in a fresh process as usual.

New missions of mods ([new-missions.md](new-missions.md)): `--mods-dir <mods>` runs every process with those mods, `--to` may
then go past the story's retail count, and `--script N=<file.lsc>` takes mission N's goals from the mod's script (dumped with `fk_script`
into `<out>/scripts_mod/`) instead of the disc's file of that number (which is the story's ending):

    python tools/story_run.py --out <dir> --from 21 --to 22 --jump --mods-dir <mods> --script 22=<mods>/NewMissionDemo/missions/y23.lsc

Every run is unpaced (`PORT_TURBO=1`), muted, windowed off the main monitor, with its own card folder, settings file
(`PORT_SETTINGS`) and crash folder under `--out`. It needs the toolkit's `fk_script` (next to `yugioh_fk.exe`, or `FK_SCRIPT`): the mission
scripts are dumped as text into `<out>/scripts/` (never into the repository).

How the map scene is played (`MapAI` in story_run.py), all through the game's own screens:

* **Goals from the scripts** (`tools/story_goals.py`): a condition of the mission's main loop whose block reaches `end_mission
  result=won` is a win condition: a base to capture (`if_base_owner ... owner=player`), an enemy unit to beat (`if_unit_down side=enemy`),
  a base to enter. Bases whose loss ends the mission are read the same way. When beating a unit only wins if one marshal's team did it
  (Y13: "Mai's team defeats Joey", tested with `if_battle_between marshal=0x04`), only that team is sent.
* **Orders**: teams in a base through the base menu (TEAM COMMAND, the garrison tiles in the order of `MapNode.garrison`), teams on the map
  through the move order; one team stays in each base that must not fall while the army has three or more; an empty base that must not
  fall gets the fastest team (speed class from the state line). A goal base that is not taken after 15,000 frames sends the teams to the
  other enemy bases first; a cut-scene the mission script plays inside the map scene is pressed through with A (`evt=`).
* **Routes on the terrain grid** (`tools/story_path.py`, below).
* **Battles**: the battle player (below); **cheats** (cheats.md, through the `CHEAT` line): `onehit` and `invincible`, so a 22-mission
  story takes about 20 to 30 minutes of real time.
* **Records per mission** (`results.json`): frames, result, tries, battles and battle frames, gold, owned monsters and unlocked marshals
  (state line `own=`), team levels (`lv=`), sound voices (`snd=`: AX voices running, acquired, parked, driver table slots; highest and last),
  the GameData CRC at the save and after the load, softlock (no change of the state line for 20,000 frames) and crash (the process ended).

State-line fields for it (port_autoplay.c): `snd=`, `own=`, `um0=`/`um1=` (each unit's marshal), `gar=` (each base's garrison), `ut0=`
(where the player's units are heading), `usp0=` (their speed classes), `urad0=`/`urad1=` (radii), `hpm0=`, `mmon=`, `nfac=`, `bact=`,
`bsk=`; command `TERRAIN` (answer `@T <hex>`).

### Results

With the cheats `onehit` and `invincible` every mission of the three stories is won and every ending comes after its story's last
mission: the GameData CRC after LOAD GAME equals the one at the save every time, `mission` goes up by exactly one per win, the AX voices
stay within 64 (64 acquired, 57 to 64 parked, at most about 35 running, 2 or fewer after every mission: no leak), and no crash report is
written. A whole story takes 150,000 to 420,000 game frames and 50 to 100 battles. Notes:

* **Y15 needs an assist.** "Yugi's forces wipe out Yami Bakura's team; JAKHUD must not fall": at 08:30 Bakura marches on JAKHUD and
  takes it at 08:59:44, and no team of the army (all in the far castle) can get there in time, not even one of speed class 0 sent the
  moment the briefing closes (handbook 3.5, "Mission timings seen in play"; known-issues.md). `--assist 14:1` plays the mission with a
  one-file mod built by the tool (`<out>/assist/`, the toolkit's `fk_script`): JAKHUD's lose condition is turned off (`taken=next`), the
  fastest team reaches JAKHUD after it fell and beats Bakura there, and the mission is won the script's own way. The result says the
  mission was assisted. Whether the console can hold JAKHUD is open (a test guide is in known-issues.md).
* **Y21 and S20** (the bus terminal, a corridor map) need the walk-simulated routes below. Their clocks repeat (Y21 12:00, S20 17:30).
* **j10 cannot be lost**: Joey's defeat, the time limit and the hideout's fall run a block that also ends `result=won` (Kaiba lets
  Joey go), so the story goes on either way (the main loop of `J10`).
* The clear-data saves have `story_clear` 1 (Yugi), 2 (Seto), 6 (Seto and Joey).

### Bug found by the story run

| Where | Bug | Fix |
|---|---|---|
| `decomp/src/game/map.c` `map_enter` (decomp, `#ifdef TARGET_PC`) | on every return from a battle the map scene stores two bytes per player unit at `g_map_units[i][k]` with the stale `i` = 8 left by the model placement loop: the original's own bug (`mulli r0, r20, 0x1900`), harmless on the console (the bytes land in AXOut's `.bss`), but on PC the same index points 40 and more `MapUnit`s past the array into whatever the linker put there | the two stores are skipped when `i >= 3` (the console keeps the old speed classes too) |

## Story runs, part 2: routes, the battle player, Joey and later playthroughs

### Routes the game really walks

Units walk straight and stop at walls, and a team only leaves a base when the point at the base's edge toward its target is free ground
(handbook 3.5, "Moving teams"). The tool asks the game for its 90 x 90 terrain grid (`--autoplay` command `TERRAIN`, read through
`map_terrain_at`) and plans an A* path. A unit pressed flush against a corridor wall, its target a waypoint diagonally into the wall,
never moves again: its step and its 90-degree turned step both enter the wall (handbook 3.5, "The step in detail"), and a second unit
behind it is held by the 1.2 x radius rule. So `story_path.walk_waypoint` simulates the game's own step (`_walk`: terrain under the
centre, the map border, the other units of the side at 1.2 x their radii, the turned step, the post-step undo) and orders a unit only to
a point that walk reaches: the goal, else the farthest reachable point of the A* path, else the point of a ring of candidates whose walk
ends nearest the goal along the ground (`field_at`, a Dijkstra distance field). A unit that stood still for 300 frames steps aside to a
point it can really walk to (`escape_point`).

### The battle player

`BattleAI`, default `--battle smart` (`--battle plain` is A on the first target): on each turn of a player monster it asks what the
game's own menu builder would enable (`bact=`: `battle_mon_can_act`, `battle_special_ready`, `battle_usable_skills`, pure queries) and the
equipped skills (`bsk=`), and takes the first of: revive a beaten ally (a special of kind 4, a card of effect 1), heal an ally at half its
hit points or less (special kind 2, card effect 0), the damaging special attack, an attack card (categories 5 to 9), the plain attack on
the enemy with the fewest hit points, guard. A command the game refuses (the phase stays 5) is crossed off for the turn; the target
choice takes the game's own mask of valid targets (`bat` field 5). The order is the computer player's own (`battle_ai_choose`).

The first press of a turn comes one frame after phase 5 begins: the game does not read the pad on that frame (`battle_turn_step`'s case
2 sets phase 5 and returns), and a lost A on a monster under status 6 (only Attack enabled) would cross off every command. A turn whose
commands were all crossed off starts over (`turn_retry`).

* **The economy** (`--economy on`; off by default, see "Without cheats"): a team's hit points carry from battle to battle and
  come back slowly in a base (handbook 3.5, "Garrison upkeep"), so the tool builds a healing facility (EQUIPMENT, facility 4) where the
  army is, heals hurt teams there (HEALING, 1 gold a hit point, also for a beaten monster) and sends a badly hurt team back; teams below
  60 percent wait to be healed.
* **The hero's team** (`--protect on`; off by default): the marshal whose defeat ends the mission (read from the script: `if_unit_down side=player`
  -> a lost block; Yugi, Kaiba, Joey in every mission) stays in its base while another team can go, and goes along when HEALING is at
  hand and it is at 85 percent or more; it comes back at 60 percent.
* **Joey the game's own way** (`--joey-from <card folder>`): LOAD GAME of a clear-data save of a finished story opens the hero select;
  the Cheats tab's "Offer all three heroes" (`story_offer:1`, only while that screen is up) lists Joey, and the pick runs the further-hero
  set-up `game_next_hero_setup` with the save's own story bits (handbook 3.1). Without it, `--jump` starts Joey through the mission select.

### Other heroes, later playthroughs

There are exactly three heroes: the hero select (title state 14) lists two entries, or three when `story_clear & 3 == 3`, and nothing in
the title, the scripts (56 mission scripts: `y01`-`y23`, `s01`-`s22`, `j01`-`j11`) or `MissionDef` (22, 21, 10 entries) names a fourth
story; challenge mode is not a story. What else can be played is the later playthroughs: a story started after another one is cleared
takes the scripts' `if_story_cleared` branches and +30 enemy levels per cleared story (handbook 3.1, 3.3). Played: Joey's whole story
after Seto's (and j01, j02 after Yugi's: Joey's start monsters come in at +30 either way), and S21 with Yugi cleared (`--jump cleared=1`,
its super-boss branch). Not played: Y22 in a later playthrough.

### Without cheats

With `--cheats none` and the default options the scripted player wins y01, y02 and s02 and loses y03, s01, s03 and Joey's first three
missions (after Seto's story: enemies +30 levels). The missions the tool loses are lost on the map, not in the battle menu: in y03 the
enemy headquarters (base 0) holds six of the enemy's seven units, the player has two teams, and a beaten unit reappears in its side's
headquarters with half its hit points (handbook 3.5, "Garrison upkeep"), so two teams that fight the garrison one unit at a time never
empty it before their own monsters are gone. The economy works as a mechanism (HEALING takes a team from 31 to 100 percent) but the gold
runs out; the hero-protection rule leaves one team alone. A player that wins y03 needs a plan the tool does not have (taking the neutral
bases first, building, buying cards, or a stronger formation from Team Make Up). With `invincible` alone (no `onehit`) j08 and s19 are
won, j08 with the player's special attacks.

### Bug found, and checks

| Where | Bug | Fix | Check |
|---|---|---|---|
| `decomp/include/game/battle_types.h` `BattleMonster` (decomp header, `#ifdef TARGET_PC`) | the four flag bytes (`stance`, `status_a`, `status_b`, `protect`) are written through bit-fields and read as numbers; clang allocates bit-fields from the bottom bit, MWCC from the top, so on PC `battle_special_ready` never saw a special attack as unlocked (player and computer player), every monster counted as guarding in two hit/status chances and the attack cards' damage, and the status tints read the wrong bits (known-issues.md) | the bit-fields declared in reverse under `TARGET_PC`, every bit in the console's place | `port_selftest_battle_bits.c` |

## Memory card edge cases

`tools/checks/card_flows.py` runs scripted cases, each with a fresh scratch card folder: it builds the card (dummy files of a made-up
game `01-GZZE-dummyNNN.gci` with zero bodies, a save, a damaged save), starts the game with `--autoplay` and either `--start-mission y02`
(Team Make Up, B, then Z at the world map menu) or the title (LOAD GAME, or NEW GAME and STORY), presses A on each of the game's
messages, and checks the text id on screen, the files on the card afterwards and that the game runs on. The autoplay state line's
`save=` field ends in `shown<id>`, the text id on screen (`SaveCtx.shown_message`; `msg` is the last id a card step chose, which the flow
may override).

How the card behaves on PC: Aurora keeps each slot as a folder of GCI files (`<card dir>/USA/Card A`, `Card B`) and gives it the size of
a 2043-block card (2048 blocks of 8 KiB less the 5 system blocks) with 127 directory entries; other games' GCI files count. The game uses
slot A only (`SaveCtx.chan` is always 0). Its three card flows (save at the world map menu, LOAD GAME, and the card check of NEW GAME)
map each card result to a message (handbook 3.10).

| Case | What the game shows (text id) | Card afterwards |
|---|---|---|
| `save_ok`: an empty card | 0x645 "PRESS THE A BUTTON TO BEGIN SAVING DATA...", 0x647 "SAVE SUCCESSFUL." | the save; nothing in slot B |
| `slotb_save`: a file in slot B | the same | slot B's file untouched |
| `slotb_load`: a save in slot B only, slot A empty | 0x64D, no data | unchanged |
| `slotb_only`: a save in slot B, **no slot A folder** | 0x645, 0x647 (the port creates slot A, below) | slot A made and saved to; slot B untouched |
| `slotb_only_load`: the same, LOAD GAME | 0x64D | unchanged |
| `full_blocks`: one dummy of 2041 blocks (2 free) | 0x641 "THERE IS NOT ENOUGH FREE SPACE ON THE MEMORY CARD IN SLOT A. AT LEAST 1 FREE FILE AND 3 FREE BLOCKS ARE REQUIRED TO SAVE...", A: "Continue without saving", back at the menu | no save file; the dummy untouched |
| `full_files`: 127 one-block dummies (no free entry) | 0x641 | the same |
| `edge_blocks`, `edge_files`: exactly 3 free blocks; 126 dummies | 0x645, 0x647 | the save |
| `full_overwrite`: 3 free blocks and the game's own save | 0x644, the overwrite question (No selected; LEFT, A), 0x647 | the save rewritten |
| `full_load`: a full card without a save | 0x64D | unchanged |
| `too_many_files`: 128 dummies (more than a real card holds) | 0x63B "THE MEMORY CARD IN SLOT A IS CORRUPTED AND NEEDS TO BE FORMATTED." with Format / Continue without saving; a start-up notice ("Unreadable card files") | unchanged |
| `too_many_format`: the same, Format | 0x63D "PRESS THE A BUTTON TO BEGIN FORMATTING...", 0x64C "FORMAT SUCCESSFUL.", then 0x645, 0x647 | **nothing erased** (Aurora's format of a folder only re-opens it); the save is written as a 129th file, so the next start finds the card corrupted again |
| `load_ok`, `load_v1`: the save; a version 1 file made from it (the console roster, two x64 pointers past its payload) | 0x64E, then the world map menu; the same game, the log's "a version 1 save ... was converted" | unchanged |
| `load_empty` | 0x64D | |
| `load_corrupt`, `load_version`: a payload byte flipped; another version | 0x651 "THE Yu-Gi-Oh! The Falsebound Kingdom DATA ON THE MEMORY CARD IN SLOT A IS CORRUPT AND MUST BE DELETED." with Delete / Continue without saving; A on Continue: the title menu | unchanged |
| `load_delete`: the same, Delete | 0x654 (deleting), 0x656 "DELETE SUCCESSFUL.", A: the title menu | the file moved to `Card A/_deleted/` (Aurora keeps deleted files there) |
| `load_truncated`, `truncated_save`: the save cut to 0x2040 bytes | set aside at start ("Unreadable card files"), so LOAD GAME shows 0x64D and SAVE 0x645, 0x647 | the cut file in `Card A/_unreadable/` |
| `small_save`, `small_load`: a well-formed file of the game's name with 1 block | save: 0x644, then 0x648 "SAVE FAILED."; load: 0x64F "LOAD FAILED."; CARD_RESULT_LIMIT | unchanged |
| `corrupt_overwrite`: a damaged save, then SAVE | 0x644, 0x647: the game overwrites it (it does not read it first) | a good save |
| `new_empty` (NEW GAME, STORY) | no message, on to the story choice | |
| `new_full` | 0x641, then 0x63A "GAME PROGRESS CANNOT BE SAVED. START GAME ANYWAY?" Yes / No (No selected: A goes back) | |
| `new_corrupt` | 0x643 "DATA FOR THIS GAME ALREADY EXISTS. SAVING DURING THE GAME WILL OVERWRITE SAVED DATA...": the check does not read the file | |
| `new_truncated`, `new_too_many` | no message (the file is set aside); 0x63B, then 0x63A | |
| `tail`: the bytes past the payload of a save | zero | |

**Port fixes:**
* **LOAD GAME, Delete on a damaged save.** The game closes the file it has just deleted (`save_card_delete`, then `save_card_close`).
  The SDK's `CARDClose` checks only the channel and returns READY; Aurora's returns NOFILE for a file that is not open any more, and
  `save_card_close` has no case for NOFILE, so it would return "busy" on every frame and the title would stay on "DELETE SUCCESSFUL."
  for ever. `port_CARDClose` (`src/compat.c`, through `include/dolphin/card.h`) returns READY for NOFILE, as the SDK would.
* **A card in slot B alone.** Aurora creates slot A's folder only when neither slot has one, so with only `Card B` present every save
  would say "NO MEMORY CARD IN SLOT A.". `port_card_ensure_slot_a` (`src/port_card.c`, called after CARDInit) creates an empty slot A
  and re-mounts it, as a first start does; the log says so. The game still never reads slot B: a player who has a save there moves it
  to `Card A`.

**What Aurora does differently, left as it is:** Format erases nothing on PC. Only reachable with more than 127 files in the folder,
which a real card cannot hold.

**Not verified:** the console's own messages for these cases (they are read from the decomp's card code, handbook 3.10, not from a
Dolphin run); a card folder removed or made read-only while the game runs; a save interrupted half-way (Aurora writes in place).

## Unreadable card files

A file Aurora cannot take is set aside into `_unreadable/` inside the slot's card folder, with a one-time
notice naming it and where it went; the rest of the card keeps working; nothing is ever deleted or changed.

**Why.** Aurora mounts a slot by reading every GCI file in its folder (`CardGciFolder::open`, at `CARDInit` and `aurora_card_remount`).
One file it refuses makes the whole mount fail, and every card call answers that error from then on: the game says "THE MEMORY CARD IN
SLOT A IS DAMAGED AND CANNOT BE USED." (0x63C) on every save and load, without naming the file, and formatting the card (the console's
remedy) erases nothing on PC. The player would be stuck.

**Aurora's rules** (`lib/card/CardGciFolder.cpp` at the pin; `open` and `openFile`), in its order, and what the port does with each:

| Step | Aurora | Port |
|---|---|---|
| a | an entry whose extension is not exactly `.gci` is skipped | nothing |
| b | a name other than the canonical `MM-GGGG-name.gci` (`is_gci_filename`: `gci_filename` of its own parts) is skipped | nothing |
| c | an entry whose status cannot be read: the mount fails (IOERROR) | left, logged and named in a notice |
| d | an entry that is not a regular file is skipped | nothing |
| e | a file that cannot be opened: the mount fails (IOERROR) | left (another program may hold a good save), logged and named in a notice |
| f | a file shorter than its 0x40-byte header (an empty file too): the mount fails (IOERROR) | **set aside** |
| g | a header whose game, maker and name do not give the file's own name is skipped | nothing |
| h | a 128th file that passed g: the card is BROKEN (-6, 0x63B "CORRUPTED AND NEEDS TO BE FORMATTED") | left (a whole-card cause), logged and a notice with the folder and the count |
| i | 0 blocks in the header, or a size other than 0x40 + blocks x 0x2000 (cut off or padded): the mount fails (IOERROR) | **set aside** |
| `openFile` | the game's `CARDOpen` of a file that is not on the card, when its disk name (`A4-GYFE-Yu_Gi_Oh_FK.gci`) is taken by an entry skipped in a, b, d or g (another game's header under the save's name, a folder, the name in other case on Windows): the card fails (IOERROR) for the rest of the run; `CARDCreate` answers EXIST | **set aside** |

Blocks beyond the card's 2043 are not a mount error (Aurora's free count stops at 0: the card reads as full, 0x641). Slot B is not
checked: the game never reads it, so a damaged file there harms nothing.

**How** (`src/port_card_check.cpp`). `port_CARDInit` calls `port_card_check_slot_a` before Aurora's `CARDInit`; it walks slot A's
folder with the same steps (Aurora's own `aurora_card_gci_filename` for the names, SDL's file calls as Aurora's) and moves each file of f,
i and `openFile` into `<slot folder>/_unreadable/` under its own name, or `<name> (2).gci`, `(3)`... when that is taken (a move that
cannot replace: `MoveFileExW` without `MOVEFILE_REPLACE_EXISTING`, `link` + `unlink` elsewhere). `_unreadable/` and Aurora's own
`_deleted/` are not scanned (step a). The other mount, `aurora_card_remount` in `port_card_ensure_slot_a`, only follows the creation of
an empty slot A folder. A failed move (a read-only folder, a file in use, a file named `_unreadable`) leaves the file where it is: Aurora
then refuses the card as before, and the log and the notice say so.

**The notice.** A toast (the menu's bottom-of-screen message, `port_menu_notice`) that stays 20 seconds from its first drawn frame (the
check runs before anything is on screen), one per file, at most four (then "N more damaged files; the log names each one"):

    Memory card slot A: a damaged file was set aside.
    01-GZZE-broken.gci (it is 8256 bytes but its header gives 4 blocks (32832 bytes): cut off or padded)
    was moved to C:\...\USA\Card A\_unreadable\01-GZZE-broken.gci
    The rest of the card can be used.

A failed move: "Memory card slot A: <file> cannot be read (<reason>) and could not be moved to <folder> (<error>). The card cannot be used
until the file is removed." A file that cannot be opened: "... The card cannot be used until it can be read or is removed." The F1 menu's
Help tab adds a line under the card folder ("1 unreadable file was set aside at start, in ..."). The log has a `[card]` line per file.
Once moved, a file is not found again, so the notice comes once.

**Whole-card causes: a notice, nothing moved.** Two causes fail the mount as
a whole without any file being damaged: more than 127 files that pass step g (Aurora answers BROKEN and the game offers Format, 0x63B,
which on PC only re-opens the folder, so every start finds the same card: `too_many_files`, `too_many_format` above; a real card cannot
hold that many), and a slot A folder that cannot be listed (no permission, a failing drive). Both get the same kind of start-up
notice as a set-aside file, a line in the F1 menu's Help tab under the card folder and one `[card]` log line. Nothing is moved: none of
the files is damaged, and which ones go is the player's choice. The notices (`port_card_check_folder`):

    Memory card slot A holds too many files: 128 save files are in
    C:\...\USA\Card A
    and a memory card holds 127. Move some files out of that folder.
    Until then the game will say the card is damaged. No file was moved.

    Memory card slot A cannot be used: its folder
    C:\...\unlistable
    cannot be listed (Access is denied.).
    The game will say the card is damaged until the folder can be read.

The Help line: "The folder holds 128 save files, more than the 127 a card holds: move some out of it, or the game cannot use the card." or
"The folder cannot be listed (<reason>): the game cannot use the card." (after the set-aside line when files were set aside too). The
reason is the system's own message. A listing that stops part way (`directory_iterator::increment` fails) counts as a folder that cannot
be listed.

**Tests.** The self test (`port_selftest_card.cpp`) builds folders of made-up files and checks each case against Aurora itself:
it mounts every folder with Aurora's own `CardGciFolder` (its private header from the pinned checkout) before and after the check and
opens the save as the game does; a refused card must be refused before and usable after, a good card usable both times with the same
files. Cases: cut off, padded, a wrong block count, 0 blocks, empty, shorter than a header, another game's cut file; kept: this game's
save, another game's valid file, a text file, an empty file with a non-canonical name, a Dolphin-style export name, `.GCI`, a renamed
copy, a folder named `.gci`, `_deleted/`; a save next to a broken file; a second check; a name collision in `_unreadable/`; a failed
move; a file held open by another program; the save's name taken by another game's file, by a folder and in other case; 128 valid files
(left, BROKEN, one notice with the folder and the count, every file still there), 127 valid files (no notice, Aurora mounts it) and a
folder that cannot be listed (Windows: a folder whose DACL denies Everyone `FILE_LIST_DIRECTORY`; POSIX: mode 0 when not root; one
notice with the folder and the reason, Aurora cannot mount it either). `card_flows.py` has live cases (`aside_*`, `too_many_notice`):
the game loads (`aside_load`) and saves (`aside_save`, overwrite) next to a set-aside file, a padded save, a wrong block count, an empty
file, another file under the save's name, a collision, a failed move (0x63C, the notice says so), and the notice itself
(`aside_notice`: one notice, none at the next start).

**Not verified.** A read-only card folder and a file another program holds are tested only in the self test (made-up folders), not in a
live run; Linux and macOS (the `link` path and the case rule) are compiled in but not run; a card folder changed while the game runs
(Aurora reads it only at the mount).

## The soaks, and the one crash they found

`playability_flows.py soak` pushes random input for N frames: with the chance `--chaos` per slot it sends a random button or a stick push for 4 to 20
frames, otherwise the sane policy (A on windows, battles and popups). Every state change is written to the game log; a stall detector
(`--shots` takes a screenshot) and a crash trace tell what happened.

The soaks run tens of thousands of frames each: from the mission 1 map (chaos 0.3, about 62,000 frames), from the title through the
menus, the hub dialogues and the Team Make Up editor (`--menus`, chaos 0.3 to 0.9, several seeds, 54,400 frames each), and one paced in
real time at 30 Hz for 30 minutes. They found one crash (below).

### The Team Make Up status page's wild pointer (decomp edit, match-neutral)

Symptom: the draw path of the Team Make Up menu (scene 1) read address 0x000005780514032E in `cmenu_monster_msgs` (the monster's marker window) when the cursor was on a monster
(`unit_view`). Cause: `cmenu_draw_formations` passed `(ArmySlotMonster*)((u8*)&slot + sel * 0x24 + 0x10)`, the GameCube offsets. `ArmySlotMonster` holds two
pointers, so on x64 it is 0x2C bytes and `ArmySlot.monster[]` starts at 0x18: the callee got a pointer off its record and read a pointer out of
the middle of a monster's stats. The same class of mistake was fixed in region A with `ARMY_MON` and in `hud.c` with `HudMonView`; this
call in the card menu unit was missed. Fix, `decomp/src/game/card_menu.c:2297`: `sel * sizeof(ArmySlotMonster) + GAME_OFFSETOF(ArmySlot, monster)`
instead of the literals. It is the same expression on the GameCube (0x24 and 0x10), so the object is byte-identical. Because the edit
is a plain `sizeof`/`offsetof` replacement it has no `TARGET_PC` guard (`strip_check.py` reports the file as different from the
reference for that reason). The other raw `0x24` / `0x10` / `0x80` stride patterns in
`decomp/src/game` were searched for: none left in the card menu unit, and the remaining `(u8*)` casts are pointer-free records.

### What the soaks cannot say

The chaos player does not play well: its battles are single plain attacks and its map orders are scripted, so the chaos soaks cover the menus
and the draw and input code at length (the Team Make Up menu for 32,000 frames), not the whole game. A stalled-looking state in a soak is
usually a long dialogue (`evt=` in the state line says which window the story's event script waits on): chaos presses A on about 2.5
percent of its slots, and a story segment has dozens of windows.

## Not bugs

Things that looked like bugs and were not (so nobody chases them again): a battle that "never ends" at phase 0x16 (the target slot is dead: pick a
living one); a base order that waited for ever for the base menu (a captured base shows message windows first, and the free cursor of the map
scene is briefly up before the first one opens: wait for the windows to close, not for `map_mode 0`); a "no data" dialog that did not close (the
next A press selected LOAD GAME again); 278 G in the Team Make Up menu (a formation cost, not a gold display bug); a hub that looks stuck at
`pc 22` for thousands of frames (an event script of dozens of dialogue windows).

## Dev tools

| Tool | What |
|---|---|
| `yugioh_fk.exe --autoplay` | the state line out, the pad line in (`input.md`); `evt=` (event script: script, window, command), `pad=` (what the HSD pad layer holds for port 0) and the map, battle and card menu fields |
| `--movie-file <disc path>` or `none` (`PORT_MOVIE_FILE`) | the title's opening movie from another disc file, or none (the flows use `none`: a scripted run does not want 34 seconds of movie in front of the title) |
| `tools/autoplay.py`, `story_play.py`, `checks/playability_flows.py` | the controller, the story helpers, the flows above |
| `tools/checks/gci_check.py` | reads a PC card file: the GCI header, the comments, the version, and recomputes the checksum |
| `--audio-wav <file>` | the AX or AI output as a WAV (`audio.md`) |

Off by default: nothing here is on in a normal run, and there is no warp or cheat; every flow plays through the game's own screens.

## Open issues and not verified

* The picture of the map scene and of the story's battles has not been compared with Dolphin (Dolphin cannot be given the story's input;
  mission 2's map starts at 22:00 and is dark by design). The title and the battle demo's arenas were (`lighting.md` "Results",
  `effects.md` "Console comparison", `release-checklist.md` D1, D2).
* A real sound device for the movie's sound (SDL's disk driver only); a movie that fails to open; scene 10 (the debug movie viewer).
* The Dolphin comparison of anything outside the movie's sound: the story flows were checked against the game's own state (hit points, base
  owners, `GameData` CRC), not against Dolphin frames.
* Not played: Y22 in a later playthrough (its super-boss branch); the stories without cheats beyond y01, y02 and s02 ("Without
  cheats"); a save written by a GameCube (not read, by decision). Slot B and full cards: "Memory card edge cases" (what is still not
  verified is listed there).
* Y15 on the console (can JAKHUD be held? known-issues.md has a test guide).
* Real-time play by a human (all of this ran scripted; one paced soak ran in real time).
* A scripted flow once diverged from the others (a battle took another number of frames) and was never reproduced in nine repeats.
