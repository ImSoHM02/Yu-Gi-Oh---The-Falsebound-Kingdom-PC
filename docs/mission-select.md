# Mission select and story unlocks (2026-10-21)

The Cheats tab's **Story** section (F1, Cheats, under the master switch "Enable cheats") starts any mission of any story with the
state that the earlier missions of that story leave, and offers Joey's story without finishing Yugi's and Seto's. A command-line
switch does the same for tests. Like the rest of the Cheats tab nothing here is a setting: every run starts with it off.

Code: `src/port_mission_select.c/.h` (the logic, no menu), `src/port_menu_story.cpp` (the section and its cheat ops),
`src/port_selftest_missionsel.c`, `tools/story_run.py --jump` (plays a mission started this way). Game facts behind it are
in [`decomp/docs/game-engine.md`](../decomp/docs/game-engine.md) 3.1 ("Which stories are offered, exactly"), 3.3 (opcodes 35, 36, 42) and 3.10
("What carries from one mission to the next").

## Unlocking the stories

What the game checks (handbook 3.1): the hero select lists Joey when `GameData.story_clear & 3 == 3` (Yugi's and Seto's stories
cleared), and nothing else. Seto's story needs nothing: it is always the second hero. NEW GAME clears `story_clear` before its hero
select, so in the original Joey is reachable only through LOAD GAME of a save whose two stories are finished.

| In the Story section | What it does | Lasts |
|---|---|---|
| **Offer all three heroes at the hero select** | while the title's hero select (state 14) is up, bits 1 and 2 of `story_clear` are raised through the game's own setter `game_set_story_clear`, so the game's own code lists Joey; the tick after the screen is left (picked or backed out) the value it had is put back. NEW GAME's pick then clears `GameData` as always (`game_data_init`), so the new game is a **first playthrough** of the hero you pick; a pick after LOAD GAME keeps the save's own bits | this run (the switch); nothing is saved |
| **Cleared stories in this game: Yugi / Seto / Joey** | writes `story_clear` the way a story's ending does (`game_set_story_clear`). On the title, the world map or Team Make Up | saved with the game |

Cleared stories are not only an unlock: each set bit adds 30 levels to every enemy army (`mission_setup_enemy`) and to a further hero's start
monsters (`game_next_hero_setup`), the missions take their "later playthrough" branches (opcode 63: stronger scripted squads, the super bosses of
`Y22` and `S21`), bits 1 and 2 offer Joey after LOAD GAME and bit 4 offers CHALLENGE after LOAD GAME. The tooltip says so.

## Starting a mission

Pick the story, the mission (listed with its first win condition, from the script: "y05: ..."), and:

| Option | Default | Meaning |
|---|---|---|
| Playthrough | Automatic | Automatic = no story cleared for Yugi and Seto, Yugi and Seto cleared for Joey (how the game reaches Joey). "First playthrough" = none. "The other stories cleared" = the other two bits |
| Army level | Match the mission's enemies | raise every monster and marshal you have to the average level of the mission's enemy monsters (with the +30 per cleared story), through the game's own level-up (`level_to_exp` + `roster_grow` / `marshal_grow`, as the level cheats). "As the story gives them" keeps the levels the start units and gifts give; "Fixed level" asks for one. Never lowers a level |
| Give the skipped missions' rewards | on | each skipped mission's prize money and its three reward skill cards (as opcode 39 pays them) |
| Give the monsters of the skipped missions' side events | on | see "How the state is built" |

**Start mission** works on the title (logo, main menu, the NEW GAME menus, the hero select) and on the world map menu between missions
(not during the briefing, Team Make Up, a cut-scene, a fade, the pause screen or a memory card screen; the button says why). It
**replaces the game in progress**: save first if you want to keep it. The game then starts the mission's world map the way NEW GAME starts
the first one (`scene_request_replace(5, 0)`, sound `0x1036`): the mission's own briefing runs (its own gifts and removals included),
Team Make Up opens once, and the mission is played and saved as usual.

Command line, for tests (no cheats switch needed):

    yugioh_fk --start-mission y05                    (or s12, j03, or STORY:N with STORY 1..3)
    yugioh_fk --start-mission "s12,levels=keep,rewards=0,cleared=0,side=0"
    PORT_START_MISSION=y05 yugioh_fk ...

Options: `levels=auto|keep|N`, `rewards=0|1`, `cleared=0..7` (the bits), `side=0|1`. The request waits until the title is idle. The
`--menu-script`/`--autoplay` cheat ops `story_offer:0|1`, `story_cleared:N` and `mission:<spec>` drive the section (the last one needs
the master switch, `cheat=on`). `PORT_TRACE_MISSIONSEL=1` prints the replay of every mission script (which block of the main loop was
taken as a side event, a loss or the victory). The log gets one line per jump:
`[missionsel] y05 replayed=4 gifts=11 removals=15 ... owned=21 marshals=5 deployed=5 gold=6150 cards=5 level=5 cleared=0`.

**New missions of mods (2026-10-30, [new-missions.md](new-missions.md)).** The list, `--start-mission` and the `mission:` op follow the
installed mods: with a mod that adds Yugi's mission 23, the list has `y23 (mod): <its first victory condition>` and `--start-mission y23`
starts it (the 22 retail missions replayed as usual); without the mod `y23` is refused ("'y23' is not a mission"). The replay reads a new
mission's script from the mod.

## How the state is built

`port_ms_build` (all through the game's own routines on the game's own data):

1. **A new game of the story, the title's way.** First playthrough: NEW GAME's `game_data_init`, the story (`game_set_story`), start unit 0
   (`start_unit_give(0)`), exactly title state 18. With cleared stories: the bits, the story, the further-hero set-up of a loaded save
   (`game_next_hero_setup`), start unit 0, the LOAD GAME path of state 18.
2. **Every earlier mission's script, run on paper.** Each script is read from the disc (a mod's replacement included) and converted like
   the game's loader does (`port_file_convert`). A walker follows it the way the two interpreters do:
   - the hub part from command 0 to the skip in mode 2 (no conditions there),
   - the map's set-up part from there to the goto into the main loop,
   - the blocks the main loop's conditions call, in the loop's order (side events), then the first block that ends in "end mission, won"
     (the victory). Conditions it can decide are decided as the game would (script flags with the flags set on the way, marshal
     unlocked, monster owned, a story cleared); everything else (clock, bases, units, battles) is taken as "the event happens"; a battle
     is won. A block that ends in "end mission, lost" is left out with everything it gave or took (y07's loss block takes Joey and Mai
     away again). The victory is searched after the side events, because some victories depend on them (Y13 is won only when Mai's team
     met Joey: flag 1 = 2).
   - What the walk applies: opcode 35 (a monster at its level, owned and seen: `roster_init_from_def` + `monster_set_owned`; a skill card,
     `skill_card_add`; a start unit, `start_unit_give`), opcode 36 (a marshal locked and undeployed; a monster out of every formation and not
     owned), opcode 42 (the map interpreter's `start_unit_give` of a formation: Seto's S04 brings Pegasus that way). A monster gift of a
     monster owned at that point is skipped (the scripts guard every gift with opcode 59; a repeat would reset its level).
   - With rewards on: the prize (node record 7's last byte x 10) and the three reward cards.
3. **The chosen mission.** `game_set_mission(mission)`, runtime flags 0 (what a won mission leaves), the gold, every marshal undeployed, then
   the mission's required units (`MissionDef.required`) that are unlocked deployed in mask order (`marshal_set_army_slot`), as the debug menu's
   WORLD-MAP row does. The debug row also unlocks a required unit that is not unlocked (`start_unit_give`); the replay never needs that on
   the retail disc (0 of 53 missions: the units the mission's own briefing gives are accounted for), but a mod's script could.
4. **Levels** (optional), then the skill cards sorted (`skill_cards_sort`). The monsters the chosen mission's own briefing gives are raised
   too: the port raises again once the briefing reached its skip (GameData flag 8), before Team Make Up opens.

### What is approximate

| Thing | Real run | Mission select |
|---|---|---|
| Side recruitments (an ambush beaten, a place visited, a monster bought into the army by an event) | what the player happened to do | all of them (`side=1`) or none (`side=0`). On the retail disc the two bound a real run: before y08, 37 or 26 monsters (the scripted story run had 30) |
| Levels and experience | earned in battles | the start units' and gifts' levels, or raised to the mission's enemy level (the stat growth is the game's own, with its random rolls) |
| Gold | prizes minus the army's rating (opcode 39), plus base income, minus purchases | 1000 + the full prizes (the rating, base income and purchases are not known) |
| Skill cards | rewards, gifts, shop purchases, cards used up in battles | rewards and gifts only |
| Equipped skills, formations | what the player arranged | the start units' formations and whatever the gifts and removals leave; Team Make Up opens at once, as at the start of every mission |
| A later playthrough's roster | everything the earlier stories left (the further-hero set-up keeps the roster) | a fresh roster plus the hero's start monsters at +30 per cleared story |
| Seen-only monsters (met in battle, not owned) | from play | none |
| The ranking (`GameData.ranking`) | from play | left as it was (NEW GAME's `game_data_init` does not clear it either) |

Survey of the retail disc (self test, `[missionsel] survey` lines): all 53 missions build; every replayed script reaches a victory block
(0 without one), no required unit needs the debug rule, and the marshal counts equal those of the scripted story run of 2026-10-21 at
every mission of story 1 (playability.md, "Story runs"); its monster counts lie between the side-events-off and side-events-on counts.

## Straight to a map or a battle (2026-11-01, TKTEST)

Two command-line options start the game in the place a modder is working on (the toolkit's **Test in game…** passes them; both are
checked once the disc and the mods are read, and a bad value ends the run with status 2 and the reason on stderr):

    yugioh_fk --mods-dir <dir> --start-mission y01,map=1
    yugioh_fk --mods-dir <dir> --start-battle 20,time=night        (PORT_START_BATTLE=... the same)

**`map=1`** (an option of `--start-mission`) skips the mission's briefing and Team Make Up and starts its map. The state is built as
above; then the mission's own hub part is run on paper like the earlier missions' (its gifts and removals, in order), the mission's units
are deployed again with what it unlocked, and GameData flags 2 and 8 are set: the state a save made at that mission's world map menu
holds. The hub then starts the script at its menu part (`hub_on_script_loaded`'s loaded-save path: `entry_a`, mode 2), and as soon as the
world map menu takes input the port does what the menu's START does (`hub_update_menu`: the army check, sound `0x9002`,
`HUBFLAG_START_MISSION`); `hub_update` deploys the armies and pushes the map. The map's own part of the script then runs (y01 on a new
stage 27: its first window, "The resistance is about to engage...", about 1,500 frames after the start). If a deployed unit has no
monsters, Team Make Up opens instead (the menu's own refusal). The briefing's script flags (opcode 28) are not kept, as a loaded save does
not keep them. With a mod's `[mission.<story>.<n>] stage = <id>` (the toolkit's "Try it with") this lands on the mod's stage.

**`--start-battle <arena>[,time=day|evening|night|0..2][,mission=<m>][,levels=auto|keep|N][,enemy=0..7]`** starts a battle on an arena:
0-18, arena 19 when a mod repaired it, or a new arena 20-49 a mod defines (`port_arena_usable`, the same rule as the mod loader's;
otherwise refused with its reason, for example "arena 25 is not defined (no installed mod has a [new_arena] entry for it), so a battle
in it would crash"). The player's army is mission `<m>`'s (default y01, built as `--start-mission` builds it, levels matched by default),
the opponent its enemy unit `enemy` (default 0, `mission_setup_enemy`), the time of day `time` (default day). The battle is the one the
debug menu's BATTLE row starts (handbook 1.5.1): `debug_var[3]` the arena, `debug_var[7]` the time, terrain 7 as the ROUTE row leaves it,
`scene_request_push(3, 0)` from scene -1. The run starts in the debug menu for it (`port_debug_menu.c`), because a battle entered from
the title is the title's demo (`battle.c` tests the previous scene: the logos over the picture, START or two orders end it); the battle
is on screen after about 150 frames, and its end goes back to the menu and on to the title. The opponent is the computer: `run_battle` sets the per-side switch
(`battle_side_set_cpu(0, 0)`, `(1, 1)`) as `title_enter` does; until 2026-11-02 the run never passed the title, both switches were still 0
(`.bss`) and the command menu opened for the opponent's monsters too, read from the same pad (found by lane VERSUS).

Self test: the text forms and refusals (`map=2`, arenas 19 and 20 without a mod, 50, a bad time, mission or enemy).

## Missions played (2026-10-21)

Every row: a fresh card, `story_run.py --jump` (the game started with `--start-mission`, the state built, the mission's own briefing,
Team Make Up left, saved at the world map menu, the process quits), then a fresh process loaded that save (the GameData CRC after the
load equal to the one at the save: "same") and played the mission to its end with the v1 cheats `onehit` and `invincible`; where a
second row follows, a third process loaded the save written at the next mission's world map and played that one too (continue). Default
options (levels matched, rewards and side events on, automatic playthrough). Runs in `<scratch>/work/missionsel/runs/` (not kept).

| Mission | Start (owned, marshals; gold) | Result | Frames | Battles | Next mission's start (owned, marshals) | Load CRC |
|---|---|---|---|---|---|---|
| y03 | 17, 4; 3,450 | won | 8,266 | 2 | 17, 4 | same |
| y04 (continued) | 17, 4; 5,521 | won | 11,212 | 3 | 20, 5 | same |
| y05 | 21, 5; 6,150 | won | 17,599 | 7 | 24, 6 | same |
| y12 | 46, 9; 14,950 | won | 11,703 | 4 | 47, 9 | same |
| y22 | 63, 10; 28,350 | won, the ending, the clear-data save (`story_clear` 1), the title | 10,907 | 2 | | same |
| y22 with `cleared=2` (Seto cleared: the later-playthrough branch, +30 levels) | 63, 10; 28,350 | won (one battle more: the super boss), ending, `story_clear` 3 | 12,808 | 3 | | same |
| s03 | 14, 4; 3,450 | won | 15,261 | 3 | 14, 4 | same |
| s04 (continued) | 14, 4; 5,401 | won | 18,920 | 6 | 20, 6 | same |
| s11 | 34, 8; 14,800 | won | 20,481 | 8 | 34, 8 | same |
| s19 | 58, 9; 28,800 | won | 15,171 | 5 | 58, 9 | same |
| j02 (Yugi and Seto cleared: enemies +60) | 12, 3; 2,500 | won | 11,894 | 4 | 12, 3 | same |
| j03 (continued) | 12, 3; 4,390 | won | 10,581 | 3 | 15, 4 | same |
| j06 | 24, 5; 9,300 | won | 9,569 | 3 | 24, 5 | same |
| j10 | 28, 6; 15,500 | won, the ending, `story_clear` 7, the title | 19,037 | 7 | | same |

`tools/checks/missionsel_flows.py` (all pass): `heroes` (with the switch the hero select lists Joey, RIGHT twice picks him, NEW GAME runs
story 2, mission 0), `nooffer` (without it two heroes: RIGHT twice wraps to Yugi), `menu` (the Cheats tab drawn over the title with the
Story section, then the section's op starts s05 from the title; the s05 briefing's gifts raised after the briefing), `hub` (a game of y01
at its world map menu, then a jump to j03 from there).

## Self test

`port_selftest_missionsel.c` (on the live process's `GameData`, title state, scene and random state, all put back): the mission counts
(22, 21, 10) and y01's name from its script; y01 = NEW GAME; y02 = y01's start units 0, 8, 9, Blackland Fire Dragon (win block),
Silver Fang (side event), the loss blocks left out, 1000 + 1200 gold, the three reward cards; rewards off; y08 has Joey and Mai back
after y07; the auto level raises every owned monster, a fixed level; Joey's natural playthrough (Yugi and Seto cleared) and +30 levels per
cleared story; all 53 missions build with their unlocked required units deployed, every victory found, no forced unit; the text form and
its refusals; the menu's request needs the master switch; the hero select's flag raised while it is up, put back when it is left or the
switch is turned off (a saved value kept); cleared stories written on the title.
