# New missions and new stories (2026-10-30)

State: **a data mod can add missions to a story after its last retail one** on PC (tier 1 below, working and tested). New map shapes
(tier 2) are a separate lane, [new-maps.md](new-maps.md). Whole new stories (tier 3) are listed here only: no code yet.

Code: `port/src/port_missions.c/.h` (the counts, the ending, the script names and titles, the save clamp), the `[mission.*]` entries in
`port/src/port_data_tables.c`, the scan, plan and install in `port/src/port_mods_data.c`, the scripts served as files in
`port/src/port_mods.c` (`add_mission_script`), the generated `hub.c` and `map.c` (`port/tools/gen_pc_sources.py`, `HUB_RULES` and two
`MAP_RULES`), the text index in `port/src/text_host.c`, `port/src/port_selftest_newmission.c`. Tools: `port/tools/make_mission_mod.py`
(a demo mission from a blank skeleton), `port/tools/newmission_flows.py`, `port/tools/story_run.py --mods-dir/--script`.
**Decomp edits: none.**

## Quick start (for modders)

    mods/
      MyMission/
        mod.ini
        data/
          mission.toml
          text.toml
        missions/
          tower.lsc                      a mission script, exactly 0x4130 bytes, the disc's format (big-endian)

`data/mission.toml`:

    # Yugi's mission 23: one past his last retail mission (y22). His ending (y23.lsc) now comes after it.
    [mission.yugi.22]
    script = "missions/tower.lsc"
    title = "The Lone Tower"              # what the hub shows when the mission starts
    stage = 0                             # a retail map (0..22): its terrain, scenery and the eight base positions
    deploy_max = 6
    allowed = 0xFFFF
    required = 0x0001                     # the hero's unit (marshal slot 0) must go
    enemy.0.marshal = 20                  # the enemy army, as for a retail mission (handbook 4.5)
    enemy.0.marshal_level = 55
    enemy.0.monster.0.id = 27
    enemy.0.monster.0.level = 55

`data/text.toml` (the mission's own lines; the script names these ids):

    [text]
    0x4000 = "Take the lone tower."
    0x4001 = "We march at dawn!"

* **The section** is the retail `[mission.<story>.<n>]` table (stage 2 of [mods.md](mods.md)) with the story as a number (0, 1, 2) or a
  name (`yugi`, `seto` or `kaiba`, `joey`). `n` is the 0-based mission index: Yugi's retail missions are 0..21, Seto's 0..20, Joey's
  0..9, so the first new mission of each is 22, 21, 10. A story can have up to 16 new missions.
* **`script`** (required for a new mission, refused on a retail one) is the path of the mission script inside the mod's folder. It is
  checked when the mod is scanned (inside the folder, no link leaving it, exactly 0x4130 bytes) and served to the game at its own disc
  path, `newmission/y23.lsc` and so on, so no disc file is replaced. A retail mission's script is still replaced as a whole file
  (`files/y05.lsc`, [mods.md](mods.md) stage 1).
* **`title`** (optional, a new mission only) is the title the hub shows. Without it the hub shows a blank title.
* **Every other member** is a retail mission's (`stage`, `deploy_max`, `allowed`, `required`, `enemy.0..7`). A new mission starts blank:
  stage 0, eight units, every unit allowed, the hero's unit required, no enemy army (every enemy unit empty).
* **The count.** A story gets the new missions that follow its last retail one without a gap: `[mission.yugi.22]`, `[mission.yugi.23]`,
  ... A script after a gap (a `[mission.yugi.24]` without a 23) is not used, and the log and the Mods tab say so. The story's ending
  then comes after the last new mission. The log says `[mods] story 0 has 1 new mission(s) after its 22 retail ones; its ending is now
  mission 24`.
* **Text.** `[text]` accepts the message ids **0x4000 to 0x7FFF** (16,384 to 32,767) besides the retail bank's 4..4790: none of them
  exists in the retail bank, so they are a mod's own. The script's dialogue (opcode 22), the victory and defeat conditions (header
  `win_msg`/`lose_msg`) and anything else that takes a message id can name them. Two mods that use the same id are a text conflict (the
  later mod wins, as for any message). A message id no mod fills reads as a space (the PC's message index covers every 16-bit id).
* **Writing the script.** `python port/tools/make_mission_mod.py --out <mods>` writes a complete example (the demo below) from a blank
  skeleton, with comments on every command it uses; `--skeleton` the bare skeleton (bases, placements, win and loss, no dialogue).
  The format is handbook 3.3 ([docs/game-engine.md](../../docs/game-engine.md)). The toolkit's `fk_script build` assembles a script from
  text too; its `check` still refuses message ids past the retail bank (below, "Toolkit").

## The demo mission ("The Western Fort")

`make_mission_mod.py` (no disc needed, nothing taken from the disc: the commands are assembled in the tool, the lines are its own, the
table entry names retail ids only). Yugi's story gets mission 23 on stage 0: his army starts in base 1, the enemy holds base 0 (one team
stays, a second one attacks), bases 2 and 3 are villages. Taking base 0 wins (2,000 gold, Monster Reborn, Blue Medicine); the hero's
team beaten, base 1 lost or the time limit (day 2, 21:00) loses; taking village 2 first plays a line once (a side event with a script
flag). The script uses 59 of the 0x400 command slots: modes 0 and 1 empty, mode 2 the hub part (portrait load, fade in, an icon, two
lines), mode 3 the map set-up (enemy orders, camera, two lines, the briefing window), mode 4 the main loop of five conditions, and three
blocks.

## Tier 1: more missions in an existing story

What fixes a story's length, and what each place needs:

| Where | Symbol / address | What it fixes | PC (done) | Console |
|---|---|---|---|---|
| mission counts | `mission_counts`, `u8[3]` at `0x8015AFFC` (confirmed) = 22, 21, 10 | read by name by every `mission_get_*` getter, `game_set_mission` (accepts mission == count, the ending), `mission_setup_enemy`, `mission_setup_player` (the title's LOAD GAME: mission >= count = a finished story) | writable copy; raised by the installed new missions; the disc check still requires 22, 21, 10 on the disc | a byte each, in place |
| the missions | `MissionDef` arrays at `0x80159118`, `0x80159D4C`, `0x8015A8F4`; pointer table `mission_defs` at `0x8018C380` (confirmed) | 22, 21, 10 entries back to back; the game reaches them only through the pointer table | `port_missions` has room for 16 new missions after each story's retail ones; `mission_defs` points at each story's part | no room: the arrays touch (raising Yugi's count alone makes his mission 22 read Seto's first entry; Joey's 10 would read the debug duels at `0x8015AE80`); the arrays must move and the three pointers change |
| the story's ending | `hub_enter` and `hub_script_step` (`hub.c`): mission 22 / 21 / 10 by story, three constants in each, not the counts | the ending's index (skip the title, then the ending in mode 2: clear bit, clear-data save, ending event) | generated `hub.c`: index == `mission_counts[story]` | two `cmpwi` triples to patch |
| the script name | `hub_enter` (`hub.c`) and `map_enter` after a battle (`map.c`): `"y%02d.lsc"` (`s`, `j`) of mission + 1 | a mission's file; the ending is file count + 1 (`y23`, `s22`, `j11`) | a new mission's script at `newmission/<letter><NN>.lsc`, the ending keeps its retail file at its new index | a new mission would be `y23.lsc` (the ending's name): the ending needs a new file name, so a new disc file (the FST at `0x1AA200` would grow; not tried) |
| the mission title | `hub_draw_intro_text` (`hub.c`): message `0x658` / `0x66F` / `0x685` + mission | each story's titles: one message per mission and one blank (a space) at the ending's index (`0x66E`, `0x684`, `0x68F`); the next block follows at once | generated `hub.c`: a new mission's `title` message (ids 5335..5382, after the new monsters' texts) | the first new mission of a story can use the blank title message (`0x66E` ...); a second one reads another story's title |
| text | the text bank: 4,791 messages, start table `0x800ECAA0` of fixed size; the codes fill their region exactly (handbook 2.6) | no free message id | the message index covers all 65,536 ids; `[text]` 0x4000..0x7FFF are free for mods | no new ids; reuse the 228 unused messages (handbook 4.7) with the room the toolkit's shared layout frees |
| hub icons | `g_hub_icons` at `0x80182330`, 20 entries of (x, y, image) in `.data`; `HubScene.icon_mask` u32 | which places the hub picture can mark (opcodes 37, 38) | unchanged: a new mission shows or hides the 20 retail icons | the same |
| hub picture | `Texture/SYSTEM.MRG` record 2 (worldmap), one picture for every story | the map behind the hub | unchanged (a record mod replaces it for every story) | the same |
| enemy levels of a later playthrough | `mission_setup_enemy`: +30 per set bit 0..2 of `story_clear` | | unchanged: a new mission gets them (verified, below) | unchanged |
| won-mission fanfare | `map_script_step` opcode 39: nine (story, mission) pairs play no fanfare | | new missions are not in the list: they play it | the same |
| the save | `GameData.mission` (u8, `0x25E`), `story`, `story_clear` | a story position | no layout change (save version 2 stays); a save in a mission the mods do not have is clamped at load (below) | no change needed |
| memory card icons, endings | `icon/card_{y,s,j}.bin` by story; ending events 8010/0, /10, /20 by story (hub mode 9) | per story, not per mission | unchanged | unchanged |
| the event scripts | 51 ids, no free room (handbook 3.4) | cut-scenes a new mission can start | a mod's `events.bin` in the `FKEV` format adds scripts with new ids ([mods.md](mods.md) stage 2) | the toolkit's code patch (tables moved into the text region's freed end) |
| PC: mission select (Cheats tab), `--start-mission` | `port_mission_select.c` | the counts, the script names, the list | count-driven; the list names a new mission `y23 (mod): <its first victory condition>`; `--start-mission y23` is accepted only while the mod is installed | |
| PC: `story_run.py`, `story_goals.py` | `MISSIONS = [22, 21, 10]`, goals from the disc's script dump of that number | | `--to` past the retail count, `--mods-dir`, `--script N=<file.lsc>` (the goals of a new mission from its own script) | |
| PC: cheats "Win the current mission now" | reads the running script | | works on a new mission (its own win block) | |
| PC: `--dump-data` | the retail rows | | new missions are not dumped | |
| PC: the disc check (`dol-data.md`) | counts 22, 21, 10 required on the disc | | unchanged (new missions come only from mods) | |

Checked beliefs of the brief: the hub treats mission index 22 / 21 / 10 (one past the last `MissionDef`) as the ending, in two places, with
`y23`/`s22`/`j11` and the ending events 8010/0, 8010/10, 8010/20 (event ids `0x04C63AA0`, `0x04C63AAA`, `0x04C63AB4`) — confirmed; but the
hub does **not** compare with `mission_counts`: it has its own constants. The hub picture has at most 20 icons — confirmed (the table and
the draw loop are 20; the mask is a u32, so opcode 37 with an icon of 20 or more sets a bit nothing draws). Counts `u8[3]` at
`0x8015AFFC`, pointer table `0x8018C380`, start units `UnitSetup[3][10]` at `0x8015B000` — confirmed (`config/GYFEA4/symbols.txt`).

**Console verdict, tier 1:** possible, not tried. It needs a code patch (the two `cmpwi` triples of the hub), the counts, moved
`MissionDef` arrays and their three pointers, a new disc file for the moved ending (the FST grows), and text through reused unused
message ids. The first new mission of each story gets its title for free (the blank title message at the ending's index).

### Saves

The PC save format does not change (version 2). On a load (`port_save_image_in` -> `port_missions_clamp_save`):

* with the mods that made the save: nothing changes;
* a save made in a new mission whose mod is not installed (mission >= the story's count, the story's clear bit not set) continues at
  the story's **last mission that exists** (Yugi's y22): the world map menu of that mission, its briefing already played (it was, in the
  earlier run), so START plays it again, with its rewards;
* a clear-data save made after a mod's moved ending (mission past the count, the clear bit set) is the **finished story** (mission =
  count), as a retail clear-data save is: LOAD GAME opens the hero select;
* the log says `[save] the save is at mission 23 of story 0, which has 22 mission(s) with the installed mods: it continues at the
  story's last mission`.

A retail clear-data save (Yugi finished: mission 22, his bit set) loaded **with** a mod that adds Yugi's mission 23 continues the story at
the new mission: an already finished story can be extended. Missions are found by their index, not by a key: a save made with mod A's
mission 23 and loaded with another mod's mission 23 plays the other mod's (no check; see "Open questions").

### Verification (2026-10-30)

Build `<scratch>/review` (x64, clang-cl). Runs: `PORT_WINDOW_POS=2080,100`, windowed, muted, scratch card and settings folders under
`<scratch>/work/newmission/` (not kept), the demo mod written by `make_mission_mod.py`.

| Check | Result |
|---|---|
| `--selftest` | **1,731 PASS, 0 failures** (1,698 before; `port_selftest_newmission.c` adds 33: the retail answers before and after, the entries and their refusals, two new missions with a gap after them, the scripts at their disc paths through the game's loader, the blank defaults, the titles and the mods' message ids, the mission select's names and `--start-mission`, the save clamp with and without the mod) |
| `story_run.py --from 21 --to 22 --jump --mods-dir <demo>` (cheats `onehit,invincible`) | y22 **won**, and the next process starts at **mission 23** (the hub's next mission, not the ending); y23 won; then the ending (hub mode 9, event 35 = 8010/0), the clear-data save and the title: `story complete` with `mission` 23. Load CRC same at both starts |
| the same without the mod | y22 won, then the ending and the title (`story complete`): unchanged |
| `story_run.py --from 22 --to 22 --jump` with the mod | y23 started through the mission select (the 22 retail missions replayed), saved at its world map menu, loaded in a new process (Load CRC same), won, the ending |
| the same with `cleared=1` (a later playthrough) | the enemies' hit points rise by the +30 levels: monster 70 2,312 -> 2,803, monster 27 1,878 -> 2,269 (battle state `bid=`) |
| `newmission_flows.py hub` | the Cheats tab's `mission:y23` op starts the new mission from the title; the hub shows the mod's title and its lines with Yugi's portrait; Team Make Up opens; START starts the map; the briefing window shows the mod's victory and defeat conditions (screenshots `hub_title.png`, `hub_2.png`, `map_briefing.png`) |
| `newmission_flows.py spec` | `--start-mission y23` without the mod: exit 2, "'y23' is not a mission (y01..y22, ...)"; with it: accepted |
| `newmission_flows.py clamp` | LOAD GAME without the mod of the save made in y23: the world map menu of **y22**, START plays it; the log has the `[save]` line |

## Tier 2: new map shapes

Owned by the NEWMAP lane: [new-maps.md](new-maps.md) (stages, terrain, scenery, the mission table's `stage` range). A new mission uses a
retail stage until then.

## Tier 3: whole new stories (list only, nothing built)

Everything that has one entry per story, or tests the three stories by number:

| Place | Symbol | What a fourth story needs |
|---|---|---|
| story id | `GameData.story` (u8), `game_set_story` (refuses >= `STORY_COUNT` 3) | the range |
| cleared stories | `GameData.story_clear` (u8: Yugi 1, Seto 2, Joey 4); `mission_setup_enemy` and `game_next_hero_setup` add 30 levels per set bit 0..2 (`STORY_COUNT` loops); opcode 63 tests "any bit" | a fourth bit (free) and the loops over 4; whether a new story counts for +30 is a design choice |
| missions | `mission_defs[3]`, `mission_counts[3]` | a fourth array and count (PC: one more part of `port_missions`) |
| start units | `start_units[3][10]` (`UnitSetup`, `0x8015B000`); start unit 0 is the hero | a fourth row |
| marshal records | `GameData.player.marshals[3][10]` (8 bytes each, in the saved payload) | a fourth row: **a PC save version bump** (3), converting version 2 files the way stage 3 converted version 1 |
| hero select | `title_update` / `title_draw_hud` (`title.c`, state 14): two or three entries (`(story_clear & 3) == 3`), the three hero models (monster ids 0xB8..0xBA, title models), the pick animation, `sel[2]` wrap | a fourth entry, its model and the rule that offers it |
| LOAD GAME | state 8: STORY / CHALLENGE only with bit 4 (Joey's story cleared); state 19: a finished story opens the hero select | where challenge mode unlocks |
| script letters | `hub.c`, `map.c`: `y`, `s`, `j` | a fourth letter (PC: the generated copies) |
| mission titles | `hub.c`: `0x658`, `0x66F`, `0x685` | a fourth base (PC: titles like a new mission's) |
| the ending | `hub.c`: index constants per story; mode 9's event 8010/0, /10, /20 by story | a fourth ending event (PC: an `FKEV` events mod) and the ending's script |
| memory card | `save.c`: `icon/card_y.bin`, `card_s.bin`, otherwise `card_j.bin` (16,384 bytes each) | a fourth icon file (PC: a mod's file); story 3 would get Joey's icons |
| battle music | `battle_start_music`: `battle_bgm[3][2]` indexed by story | a fourth row: story 3 reads past the table |
| map | the Konami code's voice clip by story (`map_input`); the silent wins by (story, mission) | a clip (or none) |
| PC features | mission select (`k_stories`, letters), `--start-mission` letters, `story_run.py`/`story_goals.py` (`STORY_PREFIX`, `MISSIONS`), the Cheats tab's cleared-story boxes | the fourth entry |

Not per story (checked): the arenas' and stages' `env[3]` are the three times of day, not stories (the type's name `SCENE_STORIES`
misleads); `g_map_light_keys[3][3]` the same.

**Console verdict, tier 3:** not realistic as data: the hero select, the per-story tables in code and the save layout all need code
changes. **PC:** possible with the generated copies of the decomp units above, a fourth row in every per-story table, and a save version
bump for the marshal records.

## Toolkit (not in this lane; `port/toolkit` is its own repo)

* **New mission**: start from a blank skeleton (what `make_mission_mod.py --skeleton` writes: the five sections, a player and an enemy
  base, eight player and eight enemy placements in them, the hero-down, base-lost, time-up and base-taken conditions, win and loss
  blocks), in `fk_script` text, for a chosen story and stage.
* **`fk_script check` and `build`** for PC mods: accept message ids 0x4000..0x7FFF (today: "message 0x4000 is beyond the text bank"); show
  a mod's `[text]` lines next to the commands that name them.
* **Structure checks** a new mission needs (all found while writing the demo): the hub part fades in from black (the hub starts black),
  every block ends in a return, goto or skip, no loop without a waiting command (handbook 3.3), a dialogue's portrait loaded first (opcode
  43 and a wait), the briefing (26) inside a scene (40 on).
* **Placement editor**: the stage's eight base positions (`map_stage_nodes`, `map.c`, doubled on x and z), the 90 x 90 terrain grid (free
  ground vs terrain 0x63, from the stage's `mapNNN` file), placements by mode (in a base or at x, z), enemy orders (opcode 47), camera
  targets (23, 24), engagement points (33, 54).
* **Mission table** for the new slot: stage, unit limit, allowed and required units, the enemy army (`[mission.<story>.<n>]`).
* **Mod output**: `data/mission.toml` (`script`, `title`, the table members), `missions/<file>.lsc`, `data/text.toml` with the mission's
  lines in the mod range; the mod-folder writer (TKSYNC) learns the `script` and `title` keys.

## Limits and open questions

* 16 new missions a story (`PORT_NEW_MISSION_MAX`); the mission index stays a u8.
* **Apply now** (the Mods tab) changes the counts at once, but a game that is inside a new mission when its mod is turned off keeps
  running it until the next load (the clamp runs at a load). Restarting is the safe way to add or remove mission mods.
* The hub's 20 location icons and its one picture are the retail ones.
* New missions use retail stages (tier 2 is NEWMAP's).
* The mods' message ids are one range for all mods: two mods that pick the same ids conflict (reported). Per-mission local ids (the port
  renumbering a mission's ids at load) would avoid that; not done.
* A save finds its new mission by index only. Open question for the owner: should new missions carry a key (like new monsters) so a
  save made with one mod's mission is refused or clamped when another mod puts a different mission at that index?
* Open question: should a finished retail story (its clear-data save) continue into a mod's new missions when the mod is installed later
  (what happens now), or stay finished?
* Not verified: a new mission for Seto's or Joey's story in a real run (the self test covers the entries and the counts); a script with
  cut-scenes of its own (events mod) in a new mission; the console route.
