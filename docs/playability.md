# Playability: movies, mission 1 to its end (win and loss), saving and loading (2026-10-09)

This document is the task's log: what plays now, what was fixed on the way, the dev tools that were added, and what is not verified.
Test runs of the task all used `PORT_WINDOW_POS=2080,100` (the second monitor), `--mute` unless a test needed sound, and
`--card-dir <home>/AppData/Local/Temp/ps/fbko_card` (never the real memory card). Screenshots and WAV dumps are game content and
stay outside the repository (paths below). The scratch scripts are in `<home>/AppData/Local/Temp/ps/fbko_tools/` (not committed;
the THP checks are in `port/tools/thp_checks/`).

What plays now, from the title screen with no diagnostic flag:

* the opening movie (picture and sound; START skips it), "Movies" below;
* the story from NEW GAME through mission 1: dialogues, Team Make Up, the map scene, orders, every battle, the capture of Makhad, the results,
  the hub, and the start of mission 2 (its map, a capture and three battles);
* mission 1 lost on purpose, and played again;
* saving at the world map menu, restarting, LOAD GAME (the same `GameData`), and the game's own messages for no, corrupt, truncated and
  wrong-version card data;
* soaks of random input: 62,152 frames from the mission 1 map, 54,400 frames from the title through the menus, and a 30-minute paced one;
* **the whole of story 1 (2026-10-21)**: all 22 missions, the ending and the clear-data save, each mission in its own process started from
  the previous one's save ("Story runs" below; with cheats, and one mission with an assist);
* **all three stories (2026-10-22)**: Seto's 21 missions and his ending, then Joey's 10 missions and his ending, Joey started the game's
  own way from Seto's clear-data save ("Story runs, part 2" below; with cheats). The run found that no special attack could be used on
  PC at all (fixed, known-issues.md).

One decomp edit beyond the movie player's `TARGET_PC` line: a match-neutral `sizeof` fix in `card_menu.c` (bug 1).

## Movies

The title scene's opening movie (`Movie/fka_opmv.thp`, 640 x 480, 1,024 frames at 29.97 fps, stereo ADPCM at 32 kHz, 34.2 s) plays on PC:
the picture, the sound, the START skip (from movie frame 240) and the hand-over to the title screen ("PUSH START") work, in a 4:3 window and
pillarboxed in 16:9. The picture and the sound are verified against independent decoders and Dolphin's audio dump (below).

### What was missing, and what was done

The player (`src/game/thp.c`) is a state machine on a game thread, woken by DVD callbacks, that reads a THP file in pieces through the
loader's stream category, decodes one frame per logic tick with Aurora's `THPVideoDecode`, decodes the audio into a ring of six buffers,
and mixes the ring into the AI's DMA buffers from the AI's interrupt callback. Five things stood between that code and a running movie;
none needed a change of the original code except one pointer line:

1. **The file's own words are big-endian** (header, component table, component infos, and the size words at the start of every frame):
   converted in place after each read by `thp_convert.c`, called from the loader hook in `dvd_host.c` (`file-conversion.md`, "THP movies").
2. **The player's thread never ran.** `sdk_os.c` now runs the thread whose entry was registered with `port_os_register_host_thread_entry`
   (`thp_host.c` registers `movie_thread_main`): resumed threads are run on the main thread, to their next `OSSuspendThread(self)`, which is a
   `longjmp` back to the scheduler. The thread is a loop that restarts at its top after every suspend, so running it from the top at each
   wake is exactly what the console does. Where the scheduler runs: `port_dvd_pump` (once per frame and after each loader request), so the
   whole opening of a movie (header, components, 20 frames prefetched) takes one pump; a callback never runs inside the call that queued
   its request, as on the console. The DVD loader's own thread stays inert (its work is `port_dvd_pump`). A thread entry that spins forever on
   an error state (`movie_thread_main` loops while `movie_player_step()` returns 0, which it does on the player's error and shutdown states) would hang
   the port as it hangs the console; only a corrupt movie gets there.
3. **The audio interface.** The player chains its AI callback to AX's and mixes into the buffer AX programmed. `snd_ai.cpp` models the DMA
   (`AIInitDMA` / `AIStartDMA` / `AIRegisterDMACallback`, a tick per AX frame that plays the programmed buffer and then runs the callback),
   `AXInit` registers `port_ax_step` as the callback, and the output stage takes what the AI plays (`audio.md`, "THP"). The AI buffers are
   right sample first, then left: the movie's channels come out right (verified).
4. **`AIGetDMAStartAddr() + 0x80000000`** (a 32-bit physical address that cannot hold a host pointer): two lines of `thp.c` under
   `#ifdef TARGET_PC` call `port_AIGetDMAStartPtr()`, the register's host pointer. This is the task's only edit of a decomp source so far;
   the GameCube text is unchanged (`strip_check.py`: `src/game/thp.c OK`).
5. **The picture** needed nothing: Aurora's `THPVideoDecode` writes the planes in the GameCube's I8 tile order, `movie_draw_frame` draws them with
   its own four-stage YUV to RGB TEV set-up through Aurora's GX, and the result matches ffmpeg's decode (below).

### Verification

* `--selftest`: 382 checks, 0 failures (29 new: `port_selftest_thp.c`): the conversion through the game's loader against the disc's bytes; the
  player run on the real opening movie through its thread, callbacks and the AI (288 game ticks, 1,900 AI ticks) with the decoded audio
  equal, sample for sample and channel for channel, to an independent C decoder's for frames 262 to 281; pause, stop and shutdown; AX frames
  once per AI tick while the player is chained to AX and after it is gone. (The test pumps the window while it runs: a window that is not pumped for
  a few seconds makes the keyboard test after it miss its first key; a plain four second sleep in the same place reproduced it.)
* **Sound against Dolphin and an independent decode**: `audio.md`, "THP: verification". Movie seconds 8 to 22 are the decode bit for bit
  (205 dB or more below the signal) and equal Dolphin's dump (correlation 1.00000, gain 1.0000, 74 to 95 dB below the signal); with the
  title jingle mixed in (seconds 24 to 30) the port's output minus the decode is the AX-only jingle to 1 LSB; the trial movie the same.
* **Picture against ffmpeg** (`port/tools/thp_checks/cmp_frames.py`, screenshots of a 1280x960 window brought to 640x480): movie frames 25
  and 285 (black) identical, 125 and 205 at 52 to 58 dB, 675 and 735 at 46 to 49 dB (luma 45 to 47 dB), 775 at 41 to 43 dB; the trial movie
  frames 75, 275, 675 at 42 to 50 dB. Frames 360 to 660 differ more (28 to 37 dB) because the title applies its own overlay there
  (`dbg_overlay_set`, drawn from the previous frame's snapshot, the pause screen's mechanism), which a plain decode does not show; not compared with
  Dolphin. A screenshot shows the frame before or the frame itself depending on when the window is captured (it matched n - 1 once and
  n elsewhere), which does not change these numbers outside the fades.
* Paced (30 Hz, real time) run of 1,000 frames: 33.3 ms per frame throughout; decoding a frame costs 3 to 9 ms. START at movie frame 285
  stops the movie and the title screen follows (`skip/frame_00800.png`).

Screens (outside the repository): `<home>/AppData/Local/Temp/ps/fbko_shots/m2/` (frames of the opening movie with ffmpeg's `ref_N.png`
beside them), `.../trial/` (the trial movie), `.../skip/` (START skip), `.../wide/` (16:9). WAV dumps in
`<home>/AppData/Local/Temp/ps/fbko_out/` (`idle2.wav`: the idle title with the movie, 120 s; `trial.wav`).

### Which movies the game plays, and the dev switch

The game plays exactly one: the title's opening movie (the debug movie viewer, scene 10, shows the same table of one entry). `Movie/fka_trial.thp`
(a 3,840-frame trial movie, 150 MB) is on the disc but named by nothing in the DOL, and **no event script starts a THP movie** (the
"movie" scripts of the event script player are dialogue, picture and model cut-scenes, `event.h`). The task's "any story movies the
event scripts start" is therefore empty.

Dev only: `--movie-file Movie/fka_trial.thp` (or `PORT_MOVIE_FILE`) makes the title open another disc file as its opening movie (`thp_host.c`:
it replaces the table entry; the path must be on the disc). The trial movie plays the same way: 3,840 frames, header and component layout as the
opening movie (max buffer 117,920 bytes), picture 42 to 50 dB against ffmpeg, sound bit for bit. The title stops any movie at frame 880 (its
own code), so only the first 880 frames of the trial movie were run.

Not run: scene 10 (the debug viewer, which loops a movie and draws it through `movie_draw`'s EFB copy), a movie with mode 0 (no sound
driver) through a real run (only `--selftest` can start the player in mode 0, and it uses mode 1), a real sound device for the movie's sound
(SDL's disk driver only), a movie that fails to open (the thread would spin, above).

## Playing the game from a script: `--autoplay` and the flows

A timed `--input-script` breaks as soon as a fade, a movie or a random number moves the game by a few frames, and the story needs about
60,000 frames of presses. `--autoplay` (`input.md`, "Autoplay") closes the loop instead: once per game frame the game prints one line of its
state and takes one pad line back, at the PAD source (`PADSetVirtualStatus`), so the game runs its own input code on what the pad
"sends". The controller is `port/tools/autoplay.py` (`Game`: `step`, `hold`, `wait`, `press`, `wait_until`, `press_until`, `shot`) and
`port/tools/story_play.py` (boot to the hub, Team Make Up, the map scene; steer the map cursor; base menu orders; unit orders; battles).
`port/tools/playability_flows.py` runs the task's scenarios and prints `[check] PASS/FAIL` lines (exit status 1 on a failure):

| Flow | What it does | Result of the last run (the final build of this task) |
|---|---|---|
| `win` | NEW GAME, story, mission 1: both teams from the castle to Makhad, every battle, the capture, the results, the story hub, the Team Make Up menu of mission 2, START BATTLE, the map scene of mission 2 | PASS: 40,516 game frames (22 minutes of game time), 10 battles, `mission` 0 to 1, gold 1000 to 2,873, mission 2 map with 6 bases (`nodeown 1,1,0,1,1,1`) |
| `lose` | the same, but only the first team goes; the team is beaten at Makhad (END_MISSION with 0), the mission is offered again | PASS: back in the Team Make Up menu with `mission` 0, the map scene starts again from the same bases (`nodeown 1,0,2,2`) |
| `saveload` | the win, SAVE at the world map menu, quit, restart with the same `--card-dir`, LOAD GAME, ASSEMBLE TEAM, START BATTLE, the mission 2 map | PASS (below) |
| `emptycard` | LOAD GAME with no card folder, an empty folder, a corrupt, a truncated and a wrong-version file | PASS: the game's own messages, the title survives (below) |
| `soak` | chaos input for N game frames (`--chaos`, `--seed`, `--menus` for the title on, `--paced` for real time) | below |

All of them run unpaced and muted with a scratch card folder (`--card`). `--movie` plays the opening movie and skips it with START.

### Mission 1, win and loss

The scripted player reads the state line only: a window waits for A, a battle's target selection (phases 0x15 and 0x16) wants A, Y or X for a
**living** target (the first run pressed A for ever on a dead slot, and the game answered with its error sound), the base menu takes two A presses
(open, then ENTER on TEAM COMMAND) and its orders are only carried out when it is closed (`team-departure-notes.md`), a popup ("MAKHAD was
liberated!") waits for A. With that, mission 1 is played to its end on PC with the game's own code from the title: the teams march, meet the
wolves and the guards, fight (the battles are the A-spam kind: one plain attack per turn), capture Makhad, get the results screen and the
rewards, and the story goes on to the next dialogue segment and the Team Make Up menu of mission 2. In the loss flow the garrison is beaten
in its first fight and the script's loss branch ends the mission. Shots across mission 1 and the save and load screens are listed at the end of
this file.

### Mission 2: a short run

From the win flow: START BATTLE, the map scene of mission 2 (6 bases, two teams in the castle at (1120, 800), five enemy units), then the first
team to the undefended base 1 at (32, 1024): captured with no fight ("We've successfully taken the fort from the enemy. The few guards that were
here have run off." and the script's following messages), and in the next 18,000 frames three enemy attacks on that base were fought to their
results and a fourth begun (day 2; the A-spam player loses monsters). No crash. Not played: the end of mission 2.

### Saving and loading

* **Offered points**: the world map menu after the mission's dialogues (Z, SAVE). The first save shows "PRESS THE A BUTTON TO BEGIN SAVING
  DATA", then "SAVE SUCCESSFUL."; a second save over a file shows the game's "OVERWRITE DATA. ... SAVE DATA NOW?" with **No** selected by
  default (A cancels it; LEFT then A overwrites: the file's modification time changes).
* **The file** (Aurora's card emulation, `<card-dir>/USA/Card A/A4-GYFE-Yu_Gi_Oh_FK.gci`): 24,640 bytes = the 0x40-byte GCI directory header
  (game `GYFE`, maker `A4`, file name `Yu_Gi_Oh_FK`, 3 blocks, comment at 0, icon at 0x40) + 0x6000 bytes: the two comment lines
  (`Yu-Gi-Oh!` / `The Falsebound Kingdom`), the banner and icon image (copied from the disc's `icon/card_y.bin`), the header at body offset
  0x4200 (u16 checksum, u16 version 1), the payload at 0x4400: `GameData[0 .. 0x1160)`. `include/game/save.h` has the layout. **PC saves are
  PC-native** (user decision 2026-10-08): the header and the payload are in host (little-endian) byte order, so a GameCube save is not read
  and a PC save is not a GameCube save. The checksum (XOR of the payload's halfwords with 0x4C6B, `save_checksum`) was recomputed independently
  from the file (`port/tools/gci_check.py`): it matches.
* **Round trip**: the second process loads the save of the first (a different address space) and the state is the same: `GameData`'s saved
  part has the same CRC-32 (`gd=79a0939d`, 0x114C bytes: mission, story, gold, roster, army formation), `mission` 1, gold 2,873, and the loaded
  game goes on through ASSEMBLE TEAM and START BATTLE into the mission 2 map with the same six bases.
* **The 0x14 bytes of host pointers**: the save writes `GAMEDATA_SAVE_FILE_SIZE` = 0x1160 bytes (the payload rounded up to 32), which is 0x14 bytes
  past the pointer-free `GameData` of 0x114C bytes: the start of the player's `ArmySlot[0]`. On x64 its first two fields are host
  pointers (`marshal_def`, `marshal_rec`), so those bytes in the file are addresses of the process that saved (a second save of the same game
  changed exactly 9 bytes: the checksum and those pointer bytes). The slot is rebuilt by `army_slot_build` before anything reads it, and the flow
  proves that ASSEMBLE TEAM, the first user, works right after a load of a file whose slot 0 holds another process's pointers. (Version 1,
  2026-10-09. Since save version 2, 2026-10-16, `port_save_image_out` writes zeros there before the checksum: "Memory card edge cases
  (2026-10-30)" below.)
* **No data and bad data**, each through LOAD GAME from the title: no card folder, and an empty folder, give the game's "no data" message
  (`msg64d`, state 0x23); a payload byte flipped (the checksum catches it) and a changed version give the game's "data cannot be loaded"
  message (`msg651`); a truncated file (0x2040 bytes) gives the game's card-error message (`msg63c`, card result -5). In all five cases A closes the
  message and the title menu is back; nothing crashes and nothing is loaded.

## Story runs: the whole of story 1 (2026-10-21)

`port/tools/story_run.py` plays a story mission by mission, **one process per mission**: the game starts, LOAD GAME loads the save written
by the previous process (the start of this mission; the GameData CRC after the load is compared with the one at the save), the world map
menu's START begins the mission, the map scene is played to its end, and at the next mission's Team Make Up menu the game is saved at the
world map menu and the process quits. Mission 0 starts with NEW GAME and saves at once. Every save is copied to `<out>/saves/mNN/`
(the start of mission NN), so `--from NN` resumes anywhere and one stuck mission does not block the rest (`--keep-going`).

    python port/tools/story_run.py --out <scratch>/work/story1/run1 [--story 0|1|2] [--from N] [--to N]
                                   [--cheats onehit,invincible|none] [--assist MISSION:BASE] [--verbose]
    python port/tools/story_run.py --out <scratch>/work/story1/run1 --report          # the table below, from <out>/results.json
    python port/tools/story_run.py --out <dir> --story 1 --from 10 --to 10 --jump [OPTIONS]   # no save needed (below)

`--jump` (2026-10-21): a mission without a start save is started through the mission select (`--start-mission`,
[mission-select.md](mission-select.md); `OPTIONS` as there, e.g. `levels=keep,side=0`), saved at its world map menu like a NEW GAME, and
then loaded and played from that save in a fresh process as usual.

New missions of mods (2026-10-30, [new-missions.md](new-missions.md)): `--mods-dir <mods>` runs every process with those mods, `--to` may
then go past the story's retail count, and `--script N=<file.lsc>` takes mission N's goals from the mod's script (dumped with `fk_script`
into `<out>/scripts_mod/`) instead of the disc's file of that number (which is the story's ending):

    python port/tools/story_run.py --out <dir> --from 21 --to 22 --jump --mods-dir <mods> --script 22=<mods>/NewMissionDemo/missions/y23.lsc

Every run is unpaced (`PORT_TURBO=1`), muted, windowed at `PORT_WINDOW_POS=2080,100`, with its own card folder, settings file
(`PORT_SETTINGS`) and crash folder under `--out`. It needs the toolkit's `fk_script` (next to `yugioh_fk.exe`, or `FK_SCRIPT`): the mission
scripts are dumped as text into `<out>/scripts/` (never into the repository).

How the map scene is played (`MapAI` in story_run.py), all through the game's own screens:

* **Goals from the scripts** (`port/tools/story_goals.py`): a condition of the mission's main loop whose block reaches `end_mission
  result=won` is a win condition: a base to capture (`if_base_owner ... owner=player`), an enemy unit to beat (`if_unit_down side=enemy`),
  a base to enter. Bases whose loss ends the mission are read the same way. When beating a unit only wins if one marshal's team did it
  (Y13: "Mai's team defeats Joey", tested with `if_battle_between marshal=0x04`), only that team is sent.
* **Orders**: teams in a base through the base menu (TEAM COMMAND, the garrison tiles in the order of `MapNode.garrison`), teams on the map
  through the move order; one team stays in each base that must not fall while the army has three or more; an empty base that must not
  fall gets the fastest team (speed class from the state line).
* **Routes on the terrain grid** (`port/tools/story_path.py`): units walk straight and stop at walls, and a team only leaves a base when the
  point at the base's edge toward its target is free ground (handbook 3.5, "Moving teams"). The tool asks the game for its 90 x 90 terrain
  grid (`--autoplay` command `TERRAIN`, read through `map_terrain_at`), plans an A* path, and orders each team to the farthest point of it that
  it can walk to in a straight line. A unit that has not moved for 600 frames steps aside to a free point nearby (two teams meeting head on
  in a corridor block each other).
* **Battles**: the plain attack with the target choice of `story_play.battle_play`; **cheats** (cheats.md, through the `CHEAT` line):
  `onehit` and `invincible`, so a 22-mission story takes about 20 minutes of real time.
* **Records per mission** (`results.json`): frames, result, tries, battles and battle frames, gold, owned monsters and unlocked marshals
  (state line `own=`), team levels (`lv=`), sound voices (`snd=`: AX voices running, acquired, parked, driver table slots; highest and last),
  the GameData CRC at the save and after the load, softlock (no change of the state line for 20,000 frames) and crash (the process ended).

New state-line fields for it (port_autoplay.c): `snd=`, `own=`, `um0=`/`um1=` (each unit's marshal), `gar=` (each base's garrison), `ut0=`
(where the player's units are heading), `usp0=` (their speed classes); command `TERRAIN` (answer `@T <hex>`).

### Results, story 1 (Yugi), all 22 missions and the ending

All played with the cheats `onehit` and `invincible`. Run `<scratch>/work/story1/run1` (logs, saves, screenshots outside the repository). Self test after the task: 1,480 checks, 0 failures; `playability_flows.py win` PASS.
"Processes" counts the processes that played the mission, including the ones that ended in a tool problem fixed on the way; the frames
are those of the last, successful one.

| Mission | Result | Frames | Battles | Gold | Owned monsters, marshals | Voices max (running, acquired, parked, driver) | Load CRC | Processes |
|---|---|---|---|---|---|---|---|---|
| y01 | won | 9,766 | 3 | 2,875 | 11, 3 | 12, 64, 64, 13 | same | 1 |
| y02 | won | 9,880 | 1 | 4,799 | 14, 4 | 12, 64, 64, 13 | same | 1 |
| y03 | won | 9,093 | 2 | 6,868 | 14, 4 | 13, 64, 64, 13 | same | 1 |
| y04 | won | 11,848 | 3 | 9,115 | 17, 5 | 13, 64, 64, 13 | same | 1 |
| y05 | won | 20,289 | 7 | 11,712 | 20, 6 | 14, 64, 64, 14 | same | 1 |
| y06 | won | 15,300 | 5 | 12,900 | 24, 6 | 12, 64, 64, 12 | same | 1 |
| y07 | won | 12,463 | 4 | 15,544 | 30, 8 | 14, 64, 64, 14 | same | 1 |
| y08 | won | 17,627 | 6 | 17,672 | 33, 9 | 12, 64, 64, 12 | same | 2 |
| y09 | won | 11,627 | 6 | 19,250 | 33, 9 | 10, 64, 64, 11 | same | 1 |
| y10 | won | 11,438 | 4 | 20,598 | 33, 9 | 14, 64, 64, 14 | same | 2 |
| y11 | won | 7,700 | 3 | 21,993 | 34, 9 | 10, 64, 64, 11 | same | 1 |
| Y12 | won | 12,310 | 4 | 24,875 | 35, 9 | 12, 64, 64, 13 | same | 1 |
| Y13 | won (Mai's team only) | 10,276 | 3 | 26,972 | 36, 9 | 11, 64, 64, 11 | same | 2 |
| Y14 | won | 14,548 | 6 | 27,072 | 36, 9 | 13, 64, 64, 13 | same | 1 |
| Y15 | won **with an assist** (below) | 5,474 | 1 | 28,225 | 39, 10 | 10, 64, 64, 10 | same | 7 |
| Y16 | won | 15,786 | 7 | 30,451 | 40, 10 | 35, 64, 64, 35 | same | 1 |
| Y17 | won | 6,561 | 1 | 33,273 | 41, 10 | 15, 64, 64, 15 | same | 1 |
| Y18 | won | 25,260 | 4 | 35,364 | 42, 10 | 31, 64, 64, 31 | same | 1 |
| Y19 | won | 11,510 | 3 | 38,741 | 42, 10 | 12, 64, 64, 12 | same | 1 |
| Y20 | won | 12,487 | 5 | 40,502 | 42, 10 | 11, 64, 64, 13 | same | 1 |
| Y21 | won (terrain routes) | 29,433 | 3 | 41,502 | 42, 10 | 16, 64, 64, 16 | same | 7 |
| Y22 | won; the ending (Y23's cut-scene), the clear-data save, the title | 11,662 | 2 | 45,534 | 42, 10 | 10, 64, 64, 11 | same | 2 |

Total: 292,338 frames and 83 battles in about 17 minutes of real time. No crash, no softlock of the game itself; every load gave back the
saved GameData (CRC), every save file checks (`gci_check.py`, which now reads version 2 saves), the clear-data save after the ending
has `GameData.story_clear` = 1. The AX pool stays fully acquired by the driver (64 acquired, 62 to 64 parked: the driver parks voices it
frees, `audio.md`) and the running voices go back to 2 (the music stream) after every mission: no leak over 22 missions.

### Story 2 (Seto) and runs without cheats

Story 2 with the same tool (`--story 1`, NEW GAME with Kaiba; run `<scratch>/work/story1/run_seto`, cheats on): **S01 to S19 won** (19 of
21 missions, 279,703 frames, every load CRC the same as the save, voices as in story 1), **S20 stopped**: it is played on Y21's bus
terminal (the corridor map), and two teams ended up stuck near the goal without the tool finding a way out (a tool limit, not a game
problem: the game kept running, the clock and the music too). Two tool changes came from it: a goal base that is not taken after 15,000
frames sends the teams to the other enemy bases first (S14: Dragon Lair sends every team back until bases 1-4 and 6 are the player's), and
a cut-scene that the mission script plays inside the map scene (S17 opens with event 2300/0) is pressed through with A (the state line now
has `evt=` in the map scene too). S21 and the Seto ending were not reached; story 3 (Joey) was not started.

**Without cheats** (`--cheats none`, from the story run's saves): y02 won (19,683 frames, 4 battles); y03 lost three times in a row (17
battles; the plain-attack battle player of `story_play.py` is too weak for it, not a game problem). y01 was won without cheats by the
`win` flow before (40,516 frames). So the scripted player needs the cheats from y03 on; the missions themselves play the same way.

**Y15 needed an assist.** "Yugi's forces wipe out Yami Bakura's team; JAKHUD must not fall": at 08:30 Bakura marches on JAKHUD and takes
it at 08:59:44, and no team of the army (all in the far castle) can get there in time, not even one of speed class 0 sent the moment the
briefing closes (handbook 3.5, "Mission timings seen in play"; known-issues.md). `--assist 14:1` plays the mission with a one-file mod
built by the tool (`<out>/assist/`, the toolkit's `fk_script`): JAKHUD's lose condition is turned off (`taken=next`), the fastest team
reaches JAKHUD after it fell and beats Bakura there, and the mission is won the script's own way. Nothing else of the game changes; the
result says the mission was assisted. Whether the console can hold JAKHUD is open (a test guide is in known-issues.md).

**Tool problems found and fixed on the way** (none were game bugs): the hub's menu ignores Z while it slides in (the save must wait),
the map scene's first frame is mode 0 before its intro, an order cut short by a battle leaves the base menu open, the garrison tiles are
4 across, re-ordering teams that wait to leave keeps them in the base, a garrisoned enemy unit has flags 0 in the state line, the
cursor stops short of bases at the map's edge, Y21's corridors (straight orders leave nobody or stop at walls; two teams block each other
head on), and the clear-data question after the ending (No is the default; No then asks "continue without saving?").

### Bug found by the story run

| Where | Bug | Fix | Check |
|---|---|---|---|
| `src/game/map.c` `map_enter` (decomp, `#ifdef TARGET_PC`) | on every return from a battle the map scene stores two bytes per player unit at `g_map_units[i][k]` with the stale `i` = 8 left by the model placement loop: the original's own bug (`mulli r0, r20, 0x1900`), harmless on the console (the bytes land in AXOut's `.bss`), but on PC the same index points 40 and more `MapUnit`s past the array into whatever the linker put there | the two stores are skipped when `i >= 3` (the console keeps the old speed classes too) | `main.dol: OK`, `233 files OK`; the story run returns from 83 battles without a crash |

The decomp side: `map_enter` (96% fuzzy) carries the stale index on purpose; the fix only guards it.

## Story runs, part 2: Seto's and Joey's stories (2026-10-22)

The same tool, one process per mission, every mission started from the previous one's save loaded in a fresh process (the GameData CRC
after LOAD GAME equal to the one at the save, every time). Runs `<scratch>/work/story2/<run>` (logs, saves, terrain grids; game content, outside
the repository). Build of this task (the battle flag fix below) for every run marked so; the cheat runs before the fix are marked "pre-fix".

### What the tool does now (story_run.py, story_path.py, story_goals.py)

* **Routes the game really walks.** S20 (Seto's mission 20, on Y21's bus terminal) stopped with a unit pressed flush against a corridor
  wall: its target was a waypoint diagonally into the wall, and a unit's step and its 90-degree turned step both entered the wall, so it
  never moved again (handbook 3.5, "The step in detail"); the second unit behind it was held by the 1.2 x radius rule. The straight-line
  test of `Terrain.line_clear` skipped the first 48 and last 64 units of a line (meant for base edges), so for short waypoints it tested
  nothing. `story_path.walk_waypoint` now simulates the game's own step (`_walk`: terrain under the centre, the map border, the other
  units of the side at 1.2 x their radii, the turned step, the post-step undo) and orders a unit only to a point that walk reaches: the
  goal, else the farthest reachable point of the A* path, else the point of a ring of candidates whose walk ends nearest the goal along
  the ground (`field_at`, a Dijkstra distance field). A unit that stood still for 300 frames steps aside to a point it can really walk
  to (`escape_point`). The state line gives unit positions to 0.1 and the radii (`urad0=`, `urad1=`).
* **The battle player** (`BattleAI`, default `--battle smart`; `--battle plain` is the old A on the first target): on each turn of a player
  monster it asks what the game's own menu builder would enable (`bact=`: `battle_mon_can_act`, `battle_special_ready`, `battle_usable_skills`, pure queries) and
  the equipped skills (`bsk=`), and takes the first of: revive a beaten ally (a special of kind 4, a card of effect 1), heal an ally at half
  its hit points or less (special kind 2, card effect 0), the damaging special attack, an attack card (categories 5 to 9), the plain attack
  on the enemy with the fewest hit points, guard. A command the game refuses (the phase stays 5) is crossed off for the turn; the target
  choice takes the game's own mask of valid targets (`bat` field 5). The order is the computer player's own (`battle_ai_choose`).
* **The economy** (`--economy on`; off by default, see "Without cheats"): a team's hit points carry from battle to battle and
  come back slowly in a base (handbook 3.5, "Garrison upkeep"), so a player builds a healing facility (EQUIPMENT, facility 4) where the
  army is, heals hurt teams there (HEALING, 1 gold a hit point, also for a beaten monster) and sends a badly hurt team back. The tool
  does all three through the base menu; teams below 60 percent wait to be healed. State line: `hpm0=` (maximum hit points), `mmon=`
  (the sub-menus' monster, side, marks, gold), `nfac=` (each base's facilities).
* **The hero's team** (`--protect on`; off by default): the marshal whose defeat ends the mission (read from the script: `if_unit_down side=player`
  -> a lost block; Yugi, Kaiba, Joey in every mission) stays in its base while another team can go, and goes along when HEALING is at
  hand and it is at 85 percent or more; it comes back at 60 percent.
* **Joey the game's own way** (`--joey-from <card folder>`): LOAD GAME of a clear-data save of a finished story opens the hero select;
  the Cheats tab's "Offer all three heroes" (`story_offer:1`, only while that screen is up) lists Joey, and the pick runs the further-hero
  set-up `game_next_hero_setup` with the save's own story bits (handbook 3.1). Without it, `--jump` starts Joey through the mission select.

### Results, story 2 (Seto), all 21 missions and the ending

Cheats `onehit` and `invincible`, pre-fix (S20 and S21 with the new routes). Run `<scratch>/work/story2/seto`. Every load CRC the same as the save.

| Mission | Result | Frames | Battles | Gold | Owned monsters, marshals | Voices max (running, acquired, parked, driver) | Processes |
|---|---|---|---|---|---|---|---|
| s01 | won | 11,670 | 3 | 2,871 | 11, 3 | 12, 64, 64, 13 | 1 |
| s02 | won | 9,611 | 2 | 4,774 | 14, 4 | 14, 64, 64, 14 | 1 |
| s03 | won | 15,013 | 3 | 6,720 | 14, 4 | 14, 64, 64, 14 | 1 |
| s04 | won | 19,980 | 6 | 9,207 | 20, 6 | 10, 64, 64, 10 | 1 |
| s05 | won | 15,726 | 6 | 11,133 | 23, 7 | 12, 64, 64, 16 | 1 |
| s06 | won | 11,985 | 3 | 12,953 | 26, 8 | 12, 64, 64, 12 | 1 |
| s07 | won | 10,305 | 4 | 14,736 | 26, 8 | 11, 64, 64, 11 | 1 |
| s08 | won | 16,286 | 6 | 16,509 | 26, 8 | 10, 64, 64, 11 | 1 |
| s09 | won | 15,923 | 4 | 19,167 | 26, 8 | 11, 64, 64, 11 | 1 |
| s10 | won | 17,459 | 7 | 21,506 | 26, 8 | 12, 64, 64, 12 | 1 |
| s11 | won | 21,416 | 8 | 24,784 | 26, 8 | 22, 64, 64, 22 | 1 |
| s12 | won | 8,651 | 3 | 27,803 | 26, 8 | 8, 64, 64, 9 | 1 |
| s13 | won | 10,915 | 4 | 28,780 | 29, 8 | 20, 64, 64, 20 | 1 |
| s14 | won | 39,652 | 7 | 35,388 | 40, 8 | 17, 64, 64, 17 | 1 |
| s15 | won | 12,016 | 3 | 37,879 | 43, 9 | 13, 64, 64, 13 | 1 |
| s16 | won | 19,841 | 8 | 40,145 | 43, 9 | 9, 64, 64, 9 | 1 |
| s17 | won | 7,699 | 1 | 42,307 | 43, 9 | 8, 64, 64, 9 | 1 |
| s18 | won | 13,620 | 4 | 46,368 | 43, 9 | 8, 64, 64, 9 | 1 |
| s19 | won | 14,362 | 5 | 47,913 | 43, 9 | 10, 64, 64, 11 | 1 |
| S20 | won (bus terminal, walk-simulated routes) | 134,450 | 8 | 50,913 | 43, 9 | 12, 64, 64, 12 | 2 |
| S21 | won; the ending (S22's cut-scene), the clear-data save, the title | 11,256 | 2 | 54,978 | 43, 9 | 7, 64, 64, 9 | 1 |

The first S20 process (old routes) stopped as described above (no state change for 20,000 frames). The clear-data save has
`story_clear` = 2 (Seto), `story` 1, `mission` 21. S20's clock repeats 17:30 like Y21's 12:00.

### Results, story 3 (Joey), all 10 missions and the ending

Started with `--joey-from` from Seto's clear-data save (so Seto's bit is set: enemies and Joey's start monsters +30 levels, the
"later playthrough" branches of opcode 63). Cheats `onehit` and `invincible`, pre-fix. Run `<scratch>/work/story2/joey`.

| Mission | Result | Frames | Battles | Gold | Owned monsters, marshals | Voices max | Processes |
|---|---|---|---|---|---|---|---|
| j01 | won | 12,504 | 4 | 57,179 | 52, 3 | 12, 64, 64, 12 | 1 |
| j02 | won | 12,215 | 4 | 59,462 | 52, 3 | 12, 64, 64, 12 | 1 |
| j03 | won | 11,426 | 3 | 62,428 | 55, 4 | 10, 64, 64, 10 | 1 |
| j04 | won | 15,816 | 6 | 64,217 | 55, 4 | 10, 64, 64, 10 | 1 |
| j05 | won | 20,745 | 7 | 66,263 | 58, 5 | 12, 64, 64, 12 | 1 |
| j06 | won | 9,599 | 3 | 67,163 | 58, 5 | 12, 64, 64, 12 | 1 |
| j07 | won | 14,726 | 6 | 68,511 | 61, 6 | 11, 64, 64, 11 | 1 |
| j08 | won | 25,168 | 6 | 72,801 | 62, 6 | 13, 64, 64, 13 | 1 |
| j09 | won | 7,360 | 1 | 75,489 | 62, 6 | 8, 64, 64, 9 | 1 |
| j10 | won; the ending (J11's cut-scene), the clear-data save, the title | 18,355 | 7 | 76,765 | 62, 6 | 10, 64, 64, 10 | 1 |

j10 cannot be lost: Joey's defeat, the time limit and the hideout's fall run a block that also ends `result=won` (Kaiba lets Joey go),
so the story goes on either way (the main loop of `J10`). The clear-data save has `story_clear` = 6 (Seto and Joey). j08 played again with the
battle flag fix and only `invincible` (no `onehit`): won in 58,035 frames and 11 battles, 22 special attacks used by the player (none
were possible before the fix; the computer player's specials run too).

### Other heroes, later playthroughs

There are exactly three heroes: the hero select (title state 14) lists two entries, or three when `story_clear & 3 == 3`, and nothing in
the title, the scripts (56 mission scripts: `y01`-`y23`, `s01`-`s22`, `j01`-`j11`) or `MissionDef` (22, 21, 10 entries) names a fourth
story; challenge mode is not a story. What else can be played is the later playthroughs: a story started after another one is cleared
takes the scripts' `if_story_cleared` branches and +30 enemy levels per cleared story (handbook 3.1, 3.3). Played: Joey's whole story
(above, Seto cleared) and S21 with Yugi cleared (`--jump cleared=1`, won in 12,531 frames, 3 battles, then the ending and the title,
run `<scratch>/work/story2/s21later`).

### Without cheats

`--cheats none`, the final build, default options (battle player `smart`, protect and economy off), each mission from the start save of
the runs above (one try each; runs `<scratch>/work/story2/nc_y`, `nc_s`, `nc_j`):

| Story | Won with no cheats | Lost |
|---|---|---|
| Yugi | y01 (28,984 frames, 9 battles), y02 (18,587, 4) | y03 |
| Seto | s02 (25,457, 6) | s01, s03 |
| Joey (after Seto's story: enemies +30 levels) | none | j01, j02, j03 |

Earlier, with the plain battle player (story 1's run), y01 and y02 were won and y03 lost three times; the same is true now, so the
missions the tool loses are lost on the map, not in the battle menu. Why y03 is lost: the enemy headquarters (base 0) holds six of the
enemy's seven units, the player has two teams, and a beaten unit reappears in its side's headquarters with half its hit points (handbook
3.5, "Garrison upkeep"), so two teams that fight the garrison one unit at a time never empty it before their own monsters are gone.

The economy (`--economy on`: a healing facility at the army's base, HEALING after every fight, badly hurt teams sent back) works as a
mechanism: HEALING took a team from 31 to 100 percent and back several times in y03, but the gold (4,793) ran out and the mission was
still lost; the hero-protection rule (`--protect on`) left one team alone in s01 and lost it, and resting teams made y01 stand still long
enough for the tool's softlock check. Both stay off by default; a player that wins y03 needs a plan this tool does not have (taking the
neutral bases first, building, buying cards, or a stronger formation from Team Make Up, which the tool leaves as the game sets it).

With `invincible` alone (no `onehit`), j08 was won after the battle flag fix (58,035 frames, 11 battles, 22 special attacks by the
player), and s19 (52,069 frames, 9 battles; the monsters of Seto's teams there have no special attack at all).

### Bug found, and checks

| Where | Bug | Fix | Check |
|---|---|---|---|
| `include/game/battle_types.h` `BattleMonster` (decomp header, `#ifdef TARGET_PC`) | the four flag bytes (`flags29`, `status_a`, `status_b`, `flags2C`) are written through bit-fields and read as numbers; clang allocates bit-fields from the bottom bit, MWCC from the top, so on PC `battle_special_ready` never saw a special attack as unlocked (player and computer player), every monster counted as guarding in two hit/status chances and the attack cards' damage, and the status tints read the wrong bits (known-issues.md) | the bit-fields declared in reverse under `TARGET_PC`, every bit in the console's place | `233 files OK`, `main.dol: OK`; `equiv_check` WARN 115; `behav_check` 0 HIT, 38 SOFT; `port_selftest_battle_bits.c` (19 checks); j08 with 22 special attacks |

Tool problems fixed on the way (not game bugs): waypoints the game's walk does not reach (S20, above); the base menu keeps the command it
was left on, so TEAM COMMAND is now chosen explicitly (`open_base_menu`); Joey's first mission without a save.

Final build of the task: `--selftest` 1,651 checks, 0 failures; `playability_flows.py win` PASS (mission 1 won, gold 2,873, mission 2's
map `1,1,0,1,1,1`, as before).

    python port/tools/story_run.py --out <dir> --story 2 --joey-from <clear-data save's card folder>   # Joey after a finished story
    python port/tools/story_run.py --out <dir> --cheats none [--battle smart|plain] [--economy on] [--protect on]

## Regression run, 2026-10-30

All three stories were played again to their endings on the merged build of `a11684e7` (NEWMAP), with the same tool and cheats (`onehit,invincible`)
as on 2026-10-22. The run checks that retail play survived what changed since then:

* every table, the text, the font and the event scripts are now read from the disc at start (R1);
* the new start-up, disc check and per-user folders (STARTUP);
* packaging;
* the hub's ending check and script names now go through `port_missions.c` (NEWMISSION);
* `map_stage_nodes` has 30 rows (NEWMAP).

The runs are in `<scratch>/work/storyreg/<run>` (outside the repository). Two stories ran at a time, unpaced, muted and windowed on monitor 2.

**Result: retail play is unchanged.** Every mission was won, every ending came after its story's last mission, and every invariant held.
There was no crash, no game softlock and no wrong ending. The one finding was a bug in the tool's battle player (below), now fixed.

| Story | Result | Frames, battles (2026-10-22) | Real time |
|---|---|---|---|
| 1 Yugi | y01-Y22 won (Y15 with the `--assist 14:1` mod as before); the ending after Y22, the clear-data save, the title | 374,922, 88 (292,338, 83) | 33 min |
| 2 Seto | s01-S21 won; the ending after S21, the clear-data save, the title | 419,254, 97 (437,836, 97) | 31 min |
| 3 Joey (`--joey-from` Seto's clear-data save) | j01-j10 won (j07 needed the tool fix); the ending after j10, the title | 151,674, 48 (147,914, 47) | 15 min |

Invariants over all 53 missions:

* the GameData CRC after LOAD GAME equals the one at the save, every time;
* `mission` goes up by exactly one per win, and after the last mission it reaches the story's count;
* the AX voices stay within 64: 64 acquired, 57 to 64 parked, at most 24 running, and 2 or fewer after every mission;
* every process exited cleanly and no crash report was written.

Rows that differ from 2026-10-22 by more than normal variation:

| Mission | 2026-10-30 | 2026-10-22 | Why |
|---|---|---|---|
| Y21 (bus terminal) | won, 115,873 frames, 8 battles, owned 43 | won, 29,433 frames, 3 battles, owned 42 | the route planner changed after story 1's run (walk-simulated routes, made for S20 on the same map). The slower route meets more enemies, and one more monster joins. S20 on that map: 114,634 now, 134,450 then |
| Y22 | gold 47,442, owned 43 | 45,534, 42 | carried over from Y21's extra battles |
| j07 | two softlocks, then won (12,923 frames, 6 battles) after the tool fix | won, 14,726, 6 | the tool (below) |

Everything else is within normal variation. The battle player is not frame-exact against the 2026-10-22 runs, because its rules and the
routes changed after story 1's run.

* Frames per mission are within about 15 percent (Y05 17,670 against 20,289; j05 26,593 against 20,745, with one more battle).
* Battles per mission are within one.
* Gold at the end of each story is within 0.5 percent, Y21 aside (Seto 55,046 against 54,978; Joey 76,839 against 76,765).
* The rosters are the same (Seto 43 monsters and 9 marshals, Joey 62 and 6).
* The highest running voice count is lower in Y16 and Y18 (16 and 19, against 35 and 31).

Later playthroughs:

* S21 with Yugi cleared (`--jump cleared=1`) was won in 12,531 frames and 3 battles, **the same frame count as on 2026-10-22**, then the
  ending and the title.
* j01 and j02, started from **Yugi's** clear-data save (`--joey-from`, with the Cheats tab's hero offer), were won.
* From either story's clear-data save, Joey's start monsters came in at levels 32-33 (+30). So the clear bits of both stories were saved.
* j08 to j10, started through the mission select (`--jump cleared=2`, before the fix): j08 and j09 were won, and j10 hit the same softlock as j07.

**Finding: a tool bug, fixed in `story_run.py`.** j07 stopped twice at the same frame (29,540; the run is deterministic) and j10 once.

* The cause is a player monster under status 6 (`battle_mon_status_mask` bit 0x40). For it, the game's command menu enables only Attack and
  the 0x800 entry (handbook, the computer player's rules).
* The battle player pressed A on the very frame that phase 5 began. The game does not read the pad on that frame (`battle_turn_step`'s
  case 2 sets phase 5 and returns), so the A was lost.
* The player then crossed Attack off as refused, and guard (R) and B were refused as disabled. With nothing left to try, it never pressed
  again.
* It was found with a diagnostic state-line field (not committed): the popups, the HUD fades, the menu's enabled mask and the buttons
  `battle_turn_step` saw.
* The fix: the first press comes one frame after phase 5 begins, and a turn whose commands were all crossed off starts over (counted as
  `turn_retry`). With it, j07 to j10 and Joey's ending were won.
* It is not a game bug: on the console a player holds a button for several frames.
* Stories 1 and 2 above ran before the fix. Story 1 was played again with the fix as a check (run `yugi_fix`): all 22 missions won and the
  ending (390,370 frames, 88 battles, gold 47,451 at the end), with every invariant held.

## Memory card edge cases (2026-10-30)

Release checklist rows P6 (slot B, a full card) and R10 (the bytes past the payload). `port/tools/card_flows.py` runs 30 cases (81
checks), each with a fresh scratch card folder: it builds the card (dummy files of a made-up game `01-GZZE-dummyNNN.gci` with zero
bodies, a save, a damaged save), starts the game with `--autoplay` and either `--start-mission y02` (Team Make Up, B, then Z at the world
map menu) or the title (LOAD GAME, or NEW GAME and STORY), presses A on each of the game's messages, and checks the text id on screen,
the files on the card afterwards and that the game runs on. The autoplay state line's `save=` field now ends in `shown<id>`, the text
id on screen (`SaveCtx.shown_message`; `msg` is the last id a card step chose, which the flow may override). All 81 checks pass on the
review build; the screenshots are in `<scratch>/review/files/cardedge/` (outside the repository), named `<case>_<n>_<text id>.png`, and the
tool's output is `card_flows_output.txt` there.

How the card behaves on PC: Aurora keeps each slot as a folder of GCI files (`<card dir>/USA/Card A`, `Card B`) and gives it the size of
a 2043-block card (2048 blocks of 8 KiB less the 5 system blocks) with 127 directory entries; other games' GCI files count. The game uses
slot A only (`SaveCtx.chan` is always 0). Its three card flows (save at the world map menu, LOAD GAME, and the card check of NEW GAME)
map each card result to a message (handbook 3.10).

| Case | What the game showed (text id, screenshot) | Card afterwards |
|---|---|---|
| `save_ok`: an empty card | 0x645 "PRESS THE A BUTTON TO BEGIN SAVING DATA..." (`save_ok_1_645`), 0x647 "SAVE SUCCESSFUL." | the save, 24,640 bytes; nothing in slot B |
| `slotb_save`: a file in slot B | the same | slot B's file untouched |
| `slotb_load`: a save in slot B only, slot A empty | 0x64D, no data (`slotb_load_1_64d`) | unchanged |
| `slotb_only`: a save in slot B, **no slot A folder** | before the fix 0x639 "NO MEMORY CARD IN SLOT A." on every save (`slotb_only_before_fix_639`); now 0x645, 0x647 | slot A made and saved to; slot B untouched |
| `slotb_only_load`: the same, LOAD GAME | 0x64D | unchanged |
| `full_blocks`: one dummy of 2041 blocks (2 free) | 0x641 "THERE IS NOT ENOUGH FREE SPACE ON THE MEMORY CARD IN SLOT A. AT LEAST 1 FREE FILE AND 3 FREE BLOCKS ARE REQUIRED TO SAVE..." (`full_blocks_1_641`), A: "Continue without saving", back at the menu | no save file; the dummy untouched |
| `full_files`: 127 one-block dummies (no free entry) | 0x641 (`full_files_1_641`) | the same |
| `edge_blocks`, `edge_files`: exactly 3 free blocks; 126 dummies | 0x645, 0x647 | the save |
| `full_overwrite`: 3 free blocks and the game's own save | 0x644, the overwrite question (No selected; LEFT, A), 0x647 | the save rewritten |
| `full_load`: a full card without a save | 0x64D | unchanged |
| `too_many_files`: 128 dummies (more than a real card holds) | 0x63B "THE MEMORY CARD IN SLOT A IS CORRUPTED AND NEEDS TO BE FORMATTED." with Format / Continue without saving (`too_many_files_1_63b`); A on Continue | unchanged |
| `too_many_format`: the same, Format | 0x63D "PRESS THE A BUTTON TO BEGIN FORMATTING...", 0x64C "FORMAT SUCCESSFUL.", then 0x645, 0x647 | **nothing erased** (Aurora's format of a folder only re-opens it); the save is written as a 129th file, so the next start finds the card corrupted again |
| `load_ok`, `load_v1`: the save; a version 1 file made from it (the console roster, two x64 pointers past its payload) | 0x64E, then the world map menu; the same game (`GameData` CRC 76337981, mission, gold), the log's "a version 1 save ... was converted" | unchanged |
| `load_empty` | 0x64D | |
| `load_corrupt`, `load_version`: a payload byte flipped; version 3 | 0x651 "THE Yu-Gi-Oh! The Falsebound Kingdom DATA ON THE MEMORY CARD IN SLOT A IS CORRUPT AND MUST BE DELETED." with Delete / Continue without saving (`load_corrupt_1_651`); A on Continue: the title menu | unchanged |
| `load_delete`: the same, Delete | 0x654 (deleting), 0x656 "DELETE SUCCESSFUL." (`load_delete_3_656`), A: the title menu. **Before the fix the title stayed on 0x656 for ever** (`load_delete_before_fix_656_stuck`, below) | the file moved to `Card A/_deleted/` (Aurora keeps deleted files there) |
| `load_truncated`, `truncated_save`: the save cut to 0x2040 bytes | before lane GCIQUAR 0x63C "THE MEMORY CARD IN SLOT A IS DAMAGED AND CANNOT BE USED." (card result -5; nothing could be saved until the file was removed); since then the file is set aside at start (below), so LOAD GAME shows 0x64D and SAVE 0x645, 0x647 | the cut file in `Card A/_unreadable/` |
| `small_save`, `small_load`: a well-formed file of the game's name with 1 block | save: 0x644, then 0x648 "SAVE FAILED." (`small_save_2_648`); load: 0x64F "LOAD FAILED." (`small_load_1_64f`); CARD_RESULT_LIMIT | unchanged |
| `corrupt_overwrite`: a damaged save, then SAVE | 0x644, 0x647: the game overwrites it (it does not read it first) | a good save |
| `new_empty` (NEW GAME, STORY) | no message, on to the story choice | |
| `new_full` | 0x641, then 0x63A "GAME PROGRESS CANNOT BE SAVED. START GAME ANYWAY?" Yes / No (No selected: A goes back) (`new_full_2_63a`) | |
| `new_corrupt` | 0x643 "DATA FOR THIS GAME ALREADY EXISTS. SAVING DURING THE GAME WILL OVERWRITE SAVED DATA..." (`new_corrupt_1_643`): the check does not read the file | |
| `new_truncated`, `new_too_many` | no message since GCIQUAR (before: 0x63C, then 0x63A); 0x63B, then 0x63A | |
| `tail` (R10): the bytes past the payload of a save | the 0x18 bytes at 0x1988..0x19A0 (the start of `ArmySlot[0]` on x64) and the rest of the 0x1C00-byte area are zero | |

No case crashed, loaded garbage or wrote a damaged file. `playability_flows.py saveload` on the same build passes (mission 1 won, saved,
loaded in a second process, ASSEMBLE TEAM and mission 2's map) and its file's tail is zero too.

**Bugs found and fixed (port only):**
* **LOAD GAME, Delete on a damaged save hung the title** on "DELETE SUCCESSFUL." with no way out. The game closes the file it has just
  deleted (`save_card_delete`, then `save_card_close`). The SDK's `CARDClose` checks only the channel and returns READY; Aurora's returns
  NOFILE for a file that is not open any more, and `save_card_close` has no case for NOFILE, so it returned "busy" on every frame (the run
  before the fix sat in state 0xB with card result -4 for 378 frames, through four A presses). `port_CARDClose` (`port/src/compat.c`,
  through `port/include/dolphin/card.h`) returns READY for NOFILE, as the SDK would.
* **A card in slot B alone meant no card in slot A.** Aurora creates slot A's folder only when neither slot has one, so with only
  `Card B` present every save said "NO MEMORY CARD IN SLOT A." and nothing could ever be saved. `port_card_ensure_slot_a`
  (`port/src/port_card.c`, called after CARDInit) creates an empty slot A and re-mounts it, as a first start does; the log says so.
  The game still never reads slot B: a player who has a save there moves it to `Card A`.

**R10.** Already done: since save version 2 (2026-10-16) `port_save_image_out` (`port/src/port_monsters.c`) writes zeros past
`GAMEDATA_SAVE_SIZE` before the checksum (the self test's "zeros past the payload" fills them with 0xAB first). The load copies the whole
`data_size` back, so a loaded game's `slot[0]` starts with zeros until `army_slot_build` fills it, as it did with another process's
pointers in version 1. `load_v1` shows a version 1 file with pointer bytes there still loads. `gci_check.py` now prints the version 2
tail (it printed the version 1 offsets).

**What Aurora does differently, left as it is:**
* A malformed GCI file in the slot's folder made the whole card "damaged" (card result -5, 0x63C) for saving and loading, also when the file was another game's. Since 2026-10-31 such a file is set aside at start: "Unreadable card files" below.
* Format erases nothing on PC. Only reachable with more than 127 files in the folder, which a real card cannot hold.

**Not verified:** the console's own messages for these cases (no Dolphin run: another lane holds Dolphin; the console results for the
real-card cases are read from the decomp's card code instead, handbook 3.10); a card folder removed or made read-only while the game
runs; a save interrupted half-way (Aurora writes in place).

## Unreadable card files (2026-10-31)

Owner decision (2026-10-31): a file Aurora cannot take is set aside into `_unreadable/` inside the slot's card folder, with a one-time
notice naming it and where it went; the rest of the card keeps working; nothing is ever deleted or changed.

**Why.** Aurora mounts a slot by reading every GCI file in its folder (`CardGciFolder::open`, at `CARDInit` and `aurora_card_remount`).
One file it refuses makes the whole mount fail, and every card call answers that error from then on: the game says "THE MEMORY CARD IN
SLOT A IS DAMAGED AND CANNOT BE USED." (0x63C) on every save and load, without naming the file, and formatting the card (the console's
remedy) erases nothing on PC. The player was stuck.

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

**How** (`port/src/port_card_check.cpp`). `port_CARDInit` calls `port_card_check_slot_a` before Aurora's `CARDInit`; it walks slot A's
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
    was moved to <scratch>\work\gciquar\card\USA\Card A\_unreadable\01-GZZE-broken.gci
    The rest of the card can be used.

A failed move: "Memory card slot A: <file> cannot be read (<reason>) and could not be moved to <folder> (<error>). The card cannot be used
until the file is removed." A file that cannot be opened: "... The card cannot be used until it can be read or is removed." The F1 menu's
Help tab adds a line under the card folder ("1 unreadable file was set aside at start, in ..."). The log has a `[card]` line per file.
Once moved, a file is not found again, so the notice comes once.

**Whole-card causes: a notice, nothing moved** (owner's yes to the proposal, 2026-10-31, lane PADCARD). Two causes fail the mount as
a whole without any file being damaged: more than 127 files that pass step g (Aurora answers BROKEN and the game offers Format, 0x63B,
which on PC only re-opens the folder, so every start found the same card: `too_many_files`, `too_many_format` above; a real card cannot
hold that many), and a slot A folder that cannot be listed (no permission, a failing drive). Both now get the same kind of start-up
notice as a set-aside file, a line in the F1 menu's Help tab under the card folder and one `[card]` log line. Nothing is moved: none of
the files is damaged, and which ones go is the player's choice. The notices (`port_card_check_folder`):

    Memory card slot A holds too many files: 128 save files are in
    <scratch>\work\padcard\flowcard\USA\Card A
    and a memory card holds 127. Move some files out of that folder.
    Until then the game will say the card is damaged. No file was moved.

    Memory card slot A cannot be used: its folder
    C:\...\unlistable
    cannot be listed (Access is denied.).
    The game will say the card is damaged until the folder can be read.

The Help line: "The folder holds 128 save files, more than the 127 a card holds: move some out of it, or the game cannot use the card." or
"The folder cannot be listed (<reason>): the game cannot use the card." (after the set-aside line when files were set aside too). The
reason is the system's own message. A listing that stops part way (`directory_iterator::increment` fails) counts as a folder that cannot
be listed. Screenshot: `<scratch>/review/files/padcard/too_many_notice_title.png`.

**Tests.** The self test (`port_selftest_card.cpp`, 41 checks) builds folders of made-up files and checks each case against Aurora itself:
it mounts every folder with Aurora's own `CardGciFolder` (its private header from the pinned checkout) before and after the check and
opens the save as the game does; a refused card must be refused before and usable after, a good card usable both times with the same
files. Cases: cut off, padded, a wrong block count, 0 blocks, empty, shorter than a header, another game's cut file; kept: this game's
save, another game's valid file, a text file, an empty file with a non-canonical name, a Dolphin-style export name, `.GCI`, a renamed
copy, a folder named `.gci`, `_deleted/`; a save next to a broken file; a second check; a name collision in `_unreadable/`; a failed
move; a file held open by another program; the save's name taken by another game's file, by a folder and in other case; 128 valid files
(left, BROKEN, one notice with the folder and the count, every file still there), 127 valid files (no notice, Aurora mounts it) and a
folder that cannot be listed (Windows: a folder whose DACL denies Everyone `FILE_LIST_DIRECTORY`; POSIX: mode 0 when not root; one
notice with the folder and the reason, Aurora cannot mount it either) (PADCARD, 2026-10-31: 6 more checks). `card_flows.py` adds nine live cases (`aside_*`) and changes three: the game loads (`aside_load`, the GameData CRC of
the good save) and saves (`aside_save`, overwrite) next to a set-aside file, a padded save, a wrong block count, an empty file, another
file under the save's name, a collision, a failed move (0x63C as before, the notice says so), and the notice itself
(`aside_notice`: one notice, none at the next start). PADCARD adds `too_many_notice` (128 files: one notice with the folder and the
count, no file moved, a screenshot at the title). The whole run on the review build: 39 cases, 117 checks, all pass (the 30 older cases unchanged except the three truncated ones). Screenshots and the output: `<scratch>/review/files/gciquar/` (`aside_notice_1_start.png`, `card_flows_output.txt`).

**Not verified.** A read-only card folder and a file another program holds are tested only in the self test (made-up folders), not in a
live run; Linux and macOS (the `link` path and the case rule) are compiled in but not run; a card folder changed while the game runs
(Aurora reads it only at the mount).

## The soaks, and the one crash they found

`playability_flows.py soak` pushes random input for N frames: with the chance `--chaos` per slot it sends a random button or a stick push for 4 to 20
frames, otherwise the sane policy (A on windows, battles and popups). Every state change is written to the game log; a stall detector
(`--shots` takes a screenshot) and a crash trace tell what happened.

| Run | Frames | Result |
|---|---|---|
| soak 1: from the mission 1 map, chaos 0.3, seed 20261009, both teams ordered to Makhad first | 62,152 (about 35 minutes of game time; the map scene 11,686, battles 41,924) | no crash |
| soak 2: from the title screen (`--menus`), chaos 0.6, seed 2: menus, saves, the Team Make Up editor, the hub dialogues | crashed at frame 23,411 | **bug 1** below |
| soak 2 again after the fix | 54,400 (the hub 20,359, the Team Make Up menu 32,464) | no crash |
| soak 2 with seed 3 (`--menus`, chaos 0.6) | 54,400 (title 2,365, scene 2 3,406, hub 18,134, Team Make Up 18,066, map scene 11,549) | no crash |
| soak 2 with seed 5 (`--menus`, chaos 0.9) | 54,400 (title 2,271, hub 31,830, Team Make Up 4,355, map scene 15,364) | no crash |
| soak 2 with seed 11 (`--menus`, chaos 0.3) | 54,400 (title 419, hub 13,930, Team Make Up 39,531) | no crash |
| soak 3: from the mission 1 map, `--paced` (real time at 30 Hz), chaos 0.3, seed 7, 54,000 frames | 62,152 in 34 minutes 33 seconds of real time (29.98 frames a second; the soak itself 54,000 frames = 30 minutes; the map scene 16,769, battles 36,661) | no crash, no stall, the game still running at the end |

### Bug 1: the Team Make Up status page crashed on a wild pointer (decomp edit, match-neutral)

Symptom: the draw path of the Team Make Up menu (scene 1) read address 0x000005780514032E in `cmenu_monster_msgs` (the monster's marker window) when the cursor was on a monster
(`unit_view`). Cause: `cmenu_draw_formations` passed `(ArmySlotMonster*)((u8*)&slot + sel * 0x24 + 0x10)`, the GameCube offsets. `ArmySlotMonster` holds two
pointers, so on x64 it is 0x2C bytes and `ArmySlot.monster[]` starts at 0x18: the callee got a pointer off its record and read a pointer out of
the middle of a monster's stats. The same class of mistake was fixed in region A with `ARMY_MON` and in `hud.c` with `HudMonView`; this
call in the card menu unit was missed. Fix, `src/game/card_menu.c:2297`: `sel * sizeof(ArmySlotMonster) + GAME_OFFSETOF(ArmySlot, monster)`
instead of the literals. It is the same expression on the GameCube (0x24 and 0x10), and **`build/GYFEA4/src/game/card_menu.o` is
byte-identical before and after** (`cmp`; `main.dol: OK`, `233 files OK`, `equiv_check` with the same 5 accepted WARNs in the game units).
Because the edit is a plain `sizeof`/`offsetof` replacement (user decision 2026-10-08) it has no `TARGET_PC` guard, so `strip_check.py` reports the
file as different from the reference (the change is outside any `TARGET_PC` block). The other raw `0x24` / `0x10` / `0x80` stride patterns in
`src/game` were searched for: none left in the card menu unit, and the remaining `(u8*)` casts are pointer-free records.

### What the soaks cannot say

The chaos player does not play well: its battles are single plain attacks and its map orders are scripted, so the chaos soaks cover the menus
and the draw and input code at length (the Team Make Up menu for 32,000 frames), not the whole game. A stalled-looking state in a soak is
usually a long dialogue (`evt=` in the state line says which window the story's event script waits on): the first reading of the slow run of
soak 2 as "stuck at hub pc 22 for 4,000 frames" was wrong (chaos presses A on about 2.5 percent of its slots, and a story segment has dozens of
windows).

## Bugs found in this task

| # | Where | Bug | Fix |
|---|---|---|---|
| 1 | `card_menu.c:2297` (decomp) | the Team Make Up unit view used the GameCube stride and offset of `ArmySlotMonster`: wild pointer on x64 | `sizeof` / `GAME_OFFSETOF`, object code unchanged |
| 2 | `thp.c` (decomp, `#ifdef TARGET_PC`) | `AIGetDMAStartAddr() + 0x80000000` cannot hold a host pointer | `port_AIGetDMAStartPtr()` |
| 3 | port: `sdk_os.c`, `dvd_host.c` | the movie player's thread never ran | host thread runner (above) |
| 4 | port: `snd_ai.cpp` | the AI interface was a stub; the player's DMA callback was never called | the AI model (`audio.md`) |
| 5 | port: movie files | the THP header, component infos and frame size words are big-endian | `thp_convert.c` |

Things that looked like bugs and were not (so nobody chases them again): a battle that "never ends" at phase 0x16 (the target slot is dead: pick a
living one); a base order that waited for ever for the base menu (a captured base shows message windows first, and the free cursor of the map
scene is briefly up before the first one opens: wait for the windows to close, not for `map_mode 0`); a "no data" dialog that did not close (the
next A press selected LOAD GAME again); 278 G in the Team Make Up menu (a formation cost, not a gold display bug); a hub that looks stuck at
`pc 22` for thousands of frames (an event script of dozens of dialogue windows).

## Dev tools of this task

| Tool | What |
|---|---|
| `yugioh_fk.exe --autoplay` | the state line out, the pad line in (`input.md`); `evt=` (event script: script, window, command), `pad=` (what the HSD pad layer holds for port 0) and the map, battle and card menu fields |
| `--movie-file <disc path>` or `none` (`PORT_MOVIE_FILE`) | the title's opening movie from another disc file, or none (the flows use `none`: a scripted run does not want 34 seconds of movie in front of the title) |
| `port/tools/autoplay.py`, `story_play.py`, `playability_flows.py` | the controller, the story helpers, the flows above |
| `port/tools/gci_check.py` | reads a PC card file: the GCI header, the comments, the version, and recomputes the checksum |
| `port/tools/thp_checks/` | the movie checks: independent THP audio decode, frame comparison against ffmpeg (`FFMPEG` env var), WAV comparison against Dolphin's dump |
| `--audio-wav <file>` | the AX or AI output as a WAV (`audio.md`) |

Off by default: nothing here is on in a normal run, and there is no warp or cheat; every flow plays through the game's own screens.

## Screens and dumps (outside the repository)

* `<home>/AppData/Local/Temp/ps/fbko_shots/gal/`: 28 shots across mission 1 (the map scene, the first battle's phases, the map after the win).
* `.../flows/`: `win_m2_map.png` (the mission 2 map), `save_prompt.png`, `save_done.png`, `load_msg.png`, `resave_prompt.png` (the overwrite question).
* `.../m2/`: `m2_free_cursor.png`, `m2_node1_captured.png`, `m2_order_problem.png` (the capture message), and the movie frames with ffmpeg references.
* `.../soak/`: `stall_f3493_scene5.png` (a long hub dialogue, not a stall), `probe_after_A.png`; `.../ap1` to `ap8`: the first explorations.
* WAV dumps and logs in `<home>/AppData/Local/Temp/ps/fbko_out/` (`idle2.wav`, `trial.wav`, `ab_old.wav` / `ab_new.wav`, `soak*.log`, `flow_*.log`).

## Open issues and not verified

(Updated 2026-10-29. The list of everything left before a release is `release-checklist.md`.)

* The picture of the map scene and of the story's battles was not compared with Dolphin (Dolphin cannot be given the story's input;
  mission 2's map starts at 22:00 and is dark by design). The title and the battle demo's arenas were (`lighting.md` "Results",
  `effects.md` "Console comparison", `release-checklist.md` D1, D2).
* A real sound device for the movie's sound (SDL's disk driver only); a movie that fails to open; scene 10 (the debug movie viewer).
* The Dolphin comparison of anything outside the movie's sound: the story flows were checked against the game's own state (hit points, base
  owners, `GameData` CRC), not against Dolphin frames.
* All three stories are played to their endings with cheats (story 1 with one assist, Y15), and two later playthroughs (Joey's story
  after Seto's, S21 with its super-boss branch after Yugi's). Not played: Y22 in a later playthrough (its super-boss branch); the
  stories without cheats beyond y01, y02 and s02 ("Without cheats"); a save written by a GameCube (not read, by decision). Slot B and
  full cards: "Memory card edge cases (2026-10-30)" (what is still not verified is listed there).
* Y15 on the console (can JAKHUD be held? known-issues.md has a test guide).
* Real-time play by a human (all of this ran scripted; one paced soak ran in real time).
* A scripted flow once diverged from the others (a battle took another number of frames) and was never reproduced in nine repeats.
* The bytes of host pointers in the save file: zeroed since save version 2 ("Memory card edge cases (2026-10-30)").
