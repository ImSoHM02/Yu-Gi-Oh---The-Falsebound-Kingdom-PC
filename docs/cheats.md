# Cheats (2026-10-13)

The menu's **Cheats** tab (F1, then the tab, or the Cheats entry of the menu bar): gold, monster levels, marshal levels, an invincible side
and one-hit wins. Everything is **off by default**, nothing is applied until the user turns the master switch on and presses a button
or ticks a box, and **nothing on the page is kept in the settings file**: every run starts with cheats off. Gold and levels are written into the
game's own data, so a game saved after using them keeps them (the tab says so).

Code: `src/port_cheats.c/.h` (the logic, no menu), `port_menu_cheats.cpp` (the page and the `--menu-script` ops),
`tools/gen_pc_sources.py` (the eight battle hooks, see below), `port_selftest_cheats.c`, `tools/checks/cheat_flows.py` (a real battle).
**Cheats v2** (2026-10-21: give monsters, unlock marshals, skill cards, the map clock, team speed, win now, damage multipliers, infinite
energy, experience multiplier) is described in its own section at the end; its code is `port_cheats_world.c`, the battle part of
`port_cheats.c`, `port_selftest_cheats2.c` and `tools/checks/cheat_flows2.py`.

## What each one does

| Cheat | What it does | Where it works |
|---|---|---|
| **Enable cheats** | The master switch, this run only. While it is off every button does nothing, the battle switches are off and the hook returns what the game computed. Turning it off turns both battle switches off. | everywhere |
| **Versus lock** (2026-11-02) | `port_cheats_lock(reason)` / `port_cheats_unlock()` for an online versus session (`multiplayer-plan.md`, section 4, "Manifest"): locking turns the master switch and every switch off; while locked, turning the master switch on is refused (the message names the reason), the tab shows the reason and greys the switch, the menu bar's item is greyed. Unlocking leaves everything off. Calls nest. | everywhere |
| **Gold** | Set the gold, add to it, or set the maximum (9,999,999, what the HUD shows). Through the game's own setter `game_set_gold`; in the map scene the scene's own counter (`MapScene.gold`, written back to GameData by the scene) is set too. | the mission hub, the map, the two card menus |
| **Monster levels** | Raise every owned monster, the monsters of the ten teams, or one monster to a level (1 to 99). The experience is set to the game's value for the level (`level_to_exp`) and the game's own level-up routine (`roster_grow`) adds the stat growth of every level gained, with the game's random rolls, so hit points, attack, defence and energy come out as if the levels had been earned. **A level is never lowered** (a monster already at or above it is left alone). | same |
| **Marshal levels** | The same for the unlocked marshals of the current story, all or one team slot: experience, then `marshal_grow` for the stat growth. Marshals that are not unlocked are left alone. | same |
| **Invincible** | The player's monsters never lose hit points in a battle: every place where the battle code lowers their points (hits, damage over time of a status, the points a skill takes from the user's other monsters) leaves them where they were. The battle goes on as usual (hit reactions, damage numbers). | battles |
| **One-hit wins** | Any hit that lands on an enemy monster leaves it with no hit points; the game's own defeat follows (rewards, score, animation). Damage over time and an enemy skill's own cost do not count as a hit. | battles |

"Owned" means the game flags the monster as owned (`monster_is_owned`) or a team has it (the first monsters of a story are in a team without
the flag). Monsters the player does not have are never touched.

The tab's last section, **Story** (2026-10-21), offers all three heroes at the hero select, sets the cleared stories, and starts any
mission of any story with the state the earlier missions leave: [mission-select.md](mission-select.md).

### Not during a battle, and why

Gold and level actions refuse while a battle runs (and during a scene change, on the title and in a movie), with the reason in the tab and
a toast. A battle keeps pointers into the same unit records (`BattleMonster.slot`) and counts experience up from copies it took at the
start, so changing the roster under it would be inconsistent. The two battle switches are the opposite: they only act inside a battle.

### How the levels reach the screens

The game keeps a runtime copy of each deployed team (`ArmySlot`, 8 per side) with the computed stats (`stats_compute`). After a level action
the port rebuilds the copies of the built teams with the game's own `army_slot_refresh(side, slot, -1, 0)`, as the map scene does itself whenever
it shows a unit (`init` off: the current hit points and skill charges stay; the level-up does not heal, as in the game). A slot that was
never built has no marshal and is skipped (rebuilding it would build a team out of a zeroed formation index). `stats_compute` leaves the
copy of the experience alone when `init` is off, and the battle counts its experience up from that copy and writes it back to the
roster, so the port copies the roster's experience into it (a stale copy would take the level away after the next battle).
Caches that only the game refreshes when it opens a screen (a map unit's speed class, the Team Make Up list a menu has built) catch up when
the game does that, exactly as after a level-up in a battle.

## The battle hook

The battle code lowers hit points in eight places of `decomp/src/game/battle.c`. A cheat has to decide *before* the store, because the defeat
logic follows each store in the same function (`if (ts->stats.hp == 0) { rewards, score, defeat animation }`), so undoing a loss on the
next tick would leave a monster defeated and rewarded, and applying a flag on the next tick would be a tick too late for a lethal hit.
Heals (stores that raise the points) and the forced defeat of a whole side (`battle_exp_catch_up`) are not hooked.

The hook is **not a decomp edit**. `tools/gen_pc_sources.py` writes a PC copy of `battle.c` into the build directory (as it does for
`math.c` and `debug.c`), replacing each store

```c
ts->stats.hp = EFFECT_MAX0(r);                       /* five hits: battle_fx_attack_basic B6B3C B6414 B5EF8 B4A40, kind 0 */
as->stats.hp = EFFECT_MAX0(base);                    /* the damage over time of a status, battle_status_tick, kind 1 */
o->stats.hp = v & ((-v & ~v) >> 31);                 /* a skill's cost to the user's other monsters, battle_fx_buff, kind 2 */
```

with `... = port_battle_hp_hook(tm, kind, old, <the original expression>)`. Each rule counts its anchors (5, 1 and 1, plus the
declaration), so a change in `battle.c` that moves one stops the build instead of silently losing the hook. The decomp source and the
GameCube build are untouched. Unit side: the hook finds the side from the `BattleMonster` pointer's place in the battle state
(`g_battle.side[0]` is the player, `[1]` the enemy; a record that is not in the state is left alone).

## Self test and flows

`--selftest` (`port_selftest_cheats.c`, 98 checks; it runs on the live process's GameData, battle state, map gold counter and random number state and puts them all back): the off
state changes nothing (the whole `PlayerData` is byte for byte the same, gold unchanged, the hook is the identity); gold set, add, clamps, the map counter, the refusals by scene
(battle, title, scene change); monster levels (one, teams, all, never lowered, a level above 99 asks for 99, a monster the player does not have refused and untouched, derived
stats equal to a fresh `stats_compute` of the roster, current hit points kept, the experience copy in step, a slot that was never built untouched, the cap of 9999);
marshal levels (a locked marshal untouched); the names of every owned monster and of the marshals decode from the game's text bank ("Blue-Eyes White Dragon (Azrael)",
"Shadow Specter", "Yugi"); the ops of `--menu-script`'s `cheat=` and `--autoplay`'s `CHEAT` line; the hook's decision table for both switches (every kind, both sides, a record that
is not in the battle state), the counters, and the master switch.

`python tools/checks/cheat_flows.py battle --mode off|onehit|invincible|both` plays mission 1's first battle on the PC with the switches set through `--autoplay`'s `CHEAT` line and
reads the six monsters' hit points of every frame from the state line (2026-10-13 runs):

| Mode | Frames | Own side | Enemy wolf | Counters |
|---|---|---|---|---|
| off (control) | 2,493 | ends at 351 (of 480) on the third monster | 750 down in steps | none |
| onehit | 763 | loses points as usual | 750 straight to 0 in one frame, never an intermediate value | 1 first-hit defeat |
| invincible | 2,507 | 800 / 800 / 480 at the end, never a frame below the start | steps down as usual | 1 loss undone |
| both | 783 | never a frame below the start | 750 straight to 0 | 1 and 1 |

`python tools/checks/cheat_flows.py progress` sets gold 5000, every monster to level 30, every unlocked marshal to level 30 and both battle switches on the mission's map, wins mission 1
and checks that nothing was lost on the way: before the cheats the ten teams' monsters are level 1; after `monsters:all:30` (10 monsters) and `marshals:all:30` (3 unlocked marshals) every
monster is 30; after the mission (7 first-hit defeats, 2 losses undone) the levels are still 30 (the experience copy is kept in step; by the code (`battle_mon_regrow`) a stale one would have been written back over the roster at the first
result window) and the gold is 6,758 (5,000 plus the mission's prize). The Team Make Up menu shows Lv. 30 for the marshal and the three monsters (screenshots in
`%LOCALAPPDATA%/Temp/ps/fbkcheat_review/`, game content: not in the repository).

The same soak as for fast forward (`cheat_flows.py ffsoak`, see `fast-forward.md`) used the cheats at random along the way (gold set and added, monsters and marshals raised, both battle switches on and off, the master switch on and off, in every scene it passed through, battles included): the refusals came back with their reasons, the actions that ran changed what they said, 6 enemy monsters fell to a first hit, and the game ran on.

The marshals' levels of the other seven teams stayed (12, 2, 14, ...): those marshals are not unlocked in the first mission of the story, and the action leaves marshals that are not
unlocked alone (`marshals:all` is "every unlocked marshal"; `marshal:SLOT:LEVEL` is the way to raise one on purpose).

Correction (2026-10-21, cheats v2): a locked slot's formation is not a team but what NEW GAME's clear left, all zero (marshal 0, three times
monster 0; handbook 4.3). v1 counted monster 0 as "in a team" because of them, so `monsters:all` raised monster 0 although the player
did not have it, and the marshal list named every locked slot after marshal 0 ("Yugi"). Both now look at unlocked slots only (a locked
slot is named after the story's start unit for it), and the state line's `lv=` and `xp=` list unlocked teams only.

What was not done: a person clicking the buttons (the tab was driven with `--autoplay`'s `CHEAT` line and `--menu-script`, and looked at in screenshots: the page renders, the lists are filled,
the buttons carry the level of the slider); the cheats in the hub and the card menus (the actions are scene-independent code that the self test covers with the scene faked; the flows ran on the
map); and an effect on a real second player (the arena battles of the challenge mode have the player on side 0 too, but none was played).

## Cheats v2 (2026-10-21)

Nine more cheats on the same tab, under the same rules: off by default, inert until the master switch is on (a v2 switch set while the
master switch is off is not taken), never written to the settings file, all of them off again when the master switch goes off. What they
change in the game's data goes through the game's own routines, so a save made after using them holds them like anything earned.

| Cheat | How it works | Game routine | Where |
|---|---|---|---|
| **Give a monster** (and **every monster I don't have**) | Exactly what a mission script's gift does (opcode 35, mode 0) without the popup: `roster_init_from_def(level, def, roster)` builds the roster record (base stats, then the level-ups of `roster_grow` with the game's random rolls, no skill card, in no team) and `monster_set_owned(0, id, 1)` flags it owned and seen. A monster the player has (owned flag, or in an unlocked team) is **refused**: the roster holds one record per monster, and the script's gift would rebuild it at the new level and drop its equipped cards. New monsters are in no team; Team Make Up places them. Level 1 to 99. Ids 0..0xB0 (and new monsters of mods). | `roster_init_from_def`, `monster_set_owned` | hub, map |
| **Unlock marshals** (one, or every locked one of the story) | Through the game's only unlock, `start_unit_give(slot)` (opcode 35 mode 2, NEW GAME; handbook 4.3): the slot's team becomes the story's start unit, the marshal is unlocked and seen (what opcode 58 tests), its monsters owned and assigned. One thing more than the game: a start monster that the player already has in another unlocked team stays there and the new team gets an empty place (the game would put it into two teams); monsters the slot's old formation had assigned and that are not in the new team are set to "no team". The marshal is not deployed: Team Make Up does that. | `start_unit_give`, `roster_set_formation`, `formation_set` | hub, map |
| **Skill cards**: N copies of a card, or **fill the stock** | One card at a time through `skill_card_add` (the mission reward's and the trader's: the first free place of `GameData.skill_cards`) until N or the cap of 512 (what the trader shows as "/512"; `skill_card_add` itself drops a card when the stock is full). The list shows the names the results window uses (text `0x552 + id`). | `skill_card_add`, `skill_card_count` | hub, map |
| **Freeze the mission clock** | The clock tick `map_clock_tick` asks `port_map_clock_frozen()` before it adds its 2 seconds and lowers the time limit (a rule of `gen_pc_sources.py` in the generated copy of `map.c`). It holds the clock, **except on a minute that a time condition of the running mission script tests**: opcode 57 (day or any day, hour, minute), 49 (the end time) and 48 (midnight). The game holds such a condition true for one game minute (30 ticks, handbook 1.4); a clock held on that minute would make it true every frame. So on such a minute the clock runs on to the next one and stops there: the event fires once, as without the cheat. Frame waits (opcode 25) and dialogues count frames, not the clock, and are not affected. | `map_clock_tick` (hooked) | map |
| **Team speed x2 / x4** | The movement step `map_units_move` sets a unit's velocity from its speed class (0.75 to 0.25 a tick); for the player's units the PC copy multiplies it by `port_map_move_scale(0)` (two rules: x and z). The rest of the step is the game's: the collision test against other units (with its sidestep), the terrain test that undoes a step onto blocked ground (terrain 0x63, one axis then the other), arrival at a base and the engagement test. At x4 a step is at most 3 units, a tenth of a 32-unit terrain cell, so no step can cross a wall. Enemy units keep their speed. | `map_units_move` (hooked) | map |
| **Win the current mission now** | Calls the mission script's own closing block as its condition would (`map_script_call(offset)`, the interpreter's call), at a moment when the script stands at its main loop: map in play (mode 0, phase 0), no window or message open, not paused, script mode 4, call depth 0, pc at the loop's entry. The block is the first one that a condition of the main loop calls and that, **walked on paper with the live state** (clock, bases, script flags including those the walk sets, the roster with the walk's own gifts, defeated units, finished stories), ends in `end_mission result=won` without a battle. So the dialogue, the reward gold and cards (opcode 39), the last gift guarded by opcode 59 (Blackland Fire Dragon in y01), the results window and the step to the next mission are the game's. A block that would end in a loss now is not called: Y13's closing block ends won only when Mai's team was the one that met Joey (flag 1 = 2), so the button stays off ("Not yet") until then. A condition the walk cannot decide (a unit near a point, opcode 54; 61) makes it pass that block over. All 53 mission maps have such a block (self test over every script of the disc). | `map_script_call`, the script | map |
| **My damage x1 / x2 / x4**, **enemy damage x1 / x1/2 / x0** | The v1 hit point hook (`port_battle_hp_hook`, the eight stores of `battle.c`) scales the loss of a **hit** (kind 0: attacks, special attacks, skills) after the game's damage formula: an enemy monster loses 2 or 4 times as much (down to 0), one of the player's half (rounded down) or nothing. Damage over time of a status and what a skill costs its own side are not hits. Invincible and one-hit wins come first. The damage number on the screen and the battle score show the game's own (unscaled) value. | `port_battle_hp_hook` (existing anchors) | battles |
| **Infinite energy** | 26 stores of a battle monster's energy in `battle.c` (the acting monster's cost of an attack, a special attack, a skill and a flee, its linked allies' cost, and what a hit, a special attack or a skill takes from or gives to a target) ask `port_battle_energy_hook(monster, old, new)`, which keeps the player's side at the old value when the store would lower it. Gains pass. | new rules in `gen_pc_sources.py` | battles |
| **Experience x1 / x2 / x4** | The two places where a battle adds earned experience to the running copies that the result windows level up from, `battle_add_exp` (a monster's, with the game's affinity bonus already added) and `battle_add_marshal_exp` (the marshal's), add `port_battle_exp_hook(side, ..., amount)`: the player's side gets the amount times 2 or 4 (the copies are capped at 0xFFFF as before). The level-ups then run as usual (`battle_mon_regrow` to `roster_grow`, `battle_marshal_regrow` to `marshal_grow`). | new rules in `gen_pc_sources.py` | battles |

"hub, map": the actions refuse in the Team Make Up screens (scenes 1 and 2: they list the roster and the cards as they were when they
opened), in a battle, on the title and during a scene change, with the reason in the tab.

### The new hooks (no decomp edit)

`tools/gen_pc_sources.py` gained:

* `battle.c` (already generated for the v1 hook): one rule of 20 places `bm->energy = EFFECT_MAX0(v)` / `bm->energy = 0` (the acting
  monster: 19 costs and the flee), one of 2 places `bs->monster[lk].energy = EFFECT_MAX0(v)` (linked allies), one of 4 places
  `tm->energy = ...` (targets), and one rule each for `v = sl->stats.exp + bonus;` and `v = as->marshal.exp + add;`. Each counts its
  anchors, so a change of `battle.c` that moves one stops the build.
* `map.c`, now also compiled from a generated copy (`CMakeLists.txt`; its `map_sphere_visible=port_on_screen_wide` definition
  moved to the generated path): the clock tick's `if (TestBit(g->flags, 0) == 0)` gains `&& !port_map_clock_frozen()`, and the two
  velocity lines of `map_units_move` multiply by `port_map_move_scale(s)`.

The decomp sources and the GameCube build are untouched.

### Ops of `--menu-script` (`cheat=`) and `--autoplay` (`CHEAT`), state line

`give_monster:ID:LEVEL`, `give_all:LEVEL`, `unlock:SLOT|all`, `give_card:ID:COUNT`, `fill_cards:ID`, `win_now`, `freeze_clock:0|1`,
`move_speed:1|2|4`, `dmg_mine:1|2|4`, `dmg_enemy:100|50|0`, `energy:0|1`, `exp_mult:1|2|4`. The state line has `cheat2=` (the six switches,
then the counters: energy losses undone, experience gains multiplied, hits scaled, clock ticks held, ticks it ran on at an event minute,
things given, wins started; last, 1 when win now could start at this frame), `cards=` (cards in the stock) and `xp=` (the ten teams'
experience, like `lv=`). `story_run.py --cheats onehit,invincible,win` uses win now on every mission (and passes any `op:value` item on as
a `CHEAT` line).

### Self test and flows (2026-10-21)

`--selftest` (`port_selftest_cheats2.c`, 124 checks, run after the v1 test, same save-and-restore of GameData, the battle state, the map
scene, the script context, the mission script buffer, the scene and the random number state): the off state (every action refused, every
switch neutral, the hooks the identity, the player's data byte for byte the same); a gift equal to what `roster_init_from_def` builds with the same
random numbers, a second gift refused and the record untouched, a start monster in a team refused, give-all on the map; the story's
marshals listed and named, one unlocked exactly as `start_unit_give` does, a start monster already in team 0 kept there, unlock-all;
cards up to the cap with the "full" message, names from the text bank ("Monster Reborn"); the clock through the generated `map_clock_tick`
(held, the time limit held, run on through a 57 condition's minute to the next one, midnight, the end time, a day-specific 57, markers
ignored); the speed factor per side; win now on synthetic scripts (refusals by scene, map mode, message, script mode and pc; the block
of the condition that wins, the call stack as `map_script_call` leaves it; a battle-only win refused; a win reached through a goto; a
Y13-shaped block refused until its flag is set, a flag the block sets before its test followed); win now over every mission script of the
disc through the game's loader (53 of 53 maps have a win block; y01's is command 264); the damage table, energy and experience hooks, and
experience through the generated `battle_add_exp` / `battle_add_marshal_exp` (x4 is exactly four times the gain with the affinity bonus); every
script op.

`python tools/checks/cheat_flows2.py battle` (mission 1's first battle, unpaced, the same battle each run):

| Run | Result |
|---|---|
| off (control) | the player's monsters spend energy and lose hit points; experience: monsters 46, marshal 40 |
| `energy:1` | no frame where one of the player's monsters has less energy than the frame before; 10 losses undone |
| `dmg_mine:4`, `dmg_enemy:0` | the player's monsters never lose hit points; the enemy loses 508 to a hit that takes 127 without the cheat; the battle took 1,005 frames instead of 2,908 |
| `exp_mult:4` | the same battle (same hit values), experience monsters 184, marshal 160: exactly four times |

`collection` (two processes): at the world map menu `give_monster:100:25`, `unlock:all` (3 -> 10 marshals, 9 -> 30 monsters), `give_card:27:5`;
a second gift of monster 100 changes nothing; saved; a new process loads it with the same GameData CRC and the same monsters, marshals and
cards; the mission is started and won with `win_now`: Shimon's closing words, the reward gold (1,000 -> 2,176), the three reward cards
(5 -> 8), Blackland Fire Dragon given by the block, mission 2's Team Make Up. (The next mission's opening takes back some monsters that
"unlock all" handed out early, with opcode 36, as it does when the story gives them: the game's own script, see below.)

`clock` (mission 1): frozen, the clock shows 08:01:02 for 900 frames (902 ticks held); released, it runs 2 seconds a tick again.
`y15` (Yugi's mission 15 from a story run's start save): frozen from the start, the clock stays at 08:01:02 for 3,000 frames, Yami Bakura's
unit never leaves base 2 and JAKHUD stays the player's; frozen at 08:30:00 itself, the clock runs on 30 ticks to 08:31:00 and stops there,
and the 08:30 event fires once: Bakura marches and takes JAKHUD while the clock stands at 08:31.

`speed` (mission 1, one team from the castle to Makhad): 0.500 units a frame at x1, 2.002 at x4; no frame with the team inside blocked
ground. A story run of Y21 (the bus terminal's corridors, 6,588 of 8,100 cells blocked) with `move_speed:4` played 400,000 frames
(3 battles) with no frame where a player unit stood inside blocked ground; the story tool did not take the goal in that time (its known
limit on that map, `playability.md`), not a game problem.

**Story 1 with win now**: `story_run.py --cheats onehit,invincible,win` from NEW GAME won all 22 missions and reached the ending (the title
after Y23's cut-scene), each mission in its own process from the previous one's save (every load gave back the saved GameData CRC). Win
now started at 129 to 1,369 frames into the map in 20 missions; in Y13 it was declined ("Not yet") until Mai's team had met Joey (frame
8,767, after 3 battles; an earlier build without the walk on paper started Y13's closing block at once and lost the mission three times,
which is why the walk exists); in Y22 it came after one battle. Y15 needed no assist.

`menushots`: screenshots of the tab's v2 sections over the map (`--menu-script scroll=<pixels>`, a new op for long tabs).

What was not done: a person clicking the new controls (they were driven by `--autoplay`'s `CHEAT` line and looked at in screenshots);
the cheats in Seto's and Joey's stories; give-all followed by a battle with the three Gods (ids 0xA1..0xA3, which no script gives the
player; the Team Make Up's slot rules apply to them as to any monster).

### Things to know

* **"Unlock every marshal" early in a story** gives the start teams of later chapters at once. Later mission scripts take some of those
  monsters back (opcode 36, "out of every formation, owned flag cleared") before they give them again as the story intends; y02's
  opening removes Gazelle. That is the scripts' own behaviour, not the cheat's.
* **Infinite energy** keeps the player's side able to act, so a battle no longer ends with "nobody can act" while the player has monsters
  left: it ends when a side is beaten or flees.
* **Damage numbers** show the game's computed damage, not the multiplied loss (as with the v1 invincible switch).
