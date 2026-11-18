# Cheats

The menu's **Cheats** tab (F1, then the tab, or the Cheats entry of the menu bar): gold, monster and marshal levels, gifts, skill cards,
the map clock, team speed, win now, an invincible side, one-hit wins, damage and experience multipliers, infinite energy. Everything is
**off by default**, nothing is applied until the user turns the master switch on and presses a button or ticks a box, and **nothing on
the page is kept in the settings file**: every run starts with cheats off. What a cheat changes in the game's data goes through the
game's own routines, so a game saved after using them keeps them (the tab says so).

Code: `src/port_cheats.c/.h` (the logic and the battle part, no menu), `port_cheats_world.c` (gifts, unlocks, cards, clock, speed, win
now), `port_menu_cheats.cpp` (the page and the `--menu-script` ops), `tools/gen_pc_sources.py` (the hooks, see below),
`port_selftest_cheats.c`, `port_selftest_cheats2.c`, `tools/checks/cheat_flows.py` and `cheat_flows2.py` (real battles and flows).

## What each one does

| Cheat | What it does | Where it works |
|---|---|---|
| **Enable cheats** | The master switch, this run only. While it is off every button does nothing, the battle switches are off and the hook returns what the game computed. Turning it off turns both battle switches off. | everywhere |
| **Versus lock** | `port_cheats_lock(reason)` / `port_cheats_unlock()` for an online versus session (`multiplayer-plan.md`, section 4, "Manifest"): locking turns the master switch and every switch off; while locked, turning the master switch on is refused (the message names the reason), the tab shows the reason and greys the switch, the menu bar's item is greyed. Unlocking leaves everything off. Calls nest. | everywhere |
| **Gold** | Set the gold, add to it, or set the maximum (9,999,999, what the HUD shows). Through the game's own setter `game_set_gold`; in the map scene the scene's own counter (`MapScene.gold`, written back to GameData by the scene) is set too. | the mission hub, the map, the two card menus |
| **Monster levels** | Raise every owned monster, the monsters of the ten teams, or one monster to a level (1 to 99). The experience is set to the game's value for the level (`level_to_exp`) and the game's own level-up routine (`roster_grow`) adds the stat growth of every level gained, with the game's random rolls, so hit points, attack, defence and energy come out as if the levels had been earned. **A level is never lowered** (a monster already at or above it is left alone). | same |
| **Marshal levels** | The same for the unlocked marshals of the current story, all or one team slot: experience, then `marshal_grow` for the stat growth. Marshals that are not unlocked are left alone. | same |
| **Invincible** | The player's monsters never lose hit points in a battle: every place where the battle code lowers their points (hits, damage over time of a status, the points a skill takes from the user's other monsters) leaves them where they were. The battle goes on as usual (hit reactions, damage numbers). | battles |
| **One-hit wins** | Any hit that lands on an enemy monster leaves it with no hit points; the game's own defeat follows (rewards, score, animation). Damage over time and an enemy skill's own cost do not count as a hit. | battles |

"Owned" means the game flags the monster as owned (`monster_is_owned`) or an unlocked team has it (the first monsters of a story are in
a team without the flag). Monsters the player does not have are never touched. A locked slot's formation is not a team but what NEW
GAME's clear left, all zero (marshal 0, three times monster 0; handbook 4.3), so only unlocked slots count: `marshals:all` means
"every unlocked marshal" (`marshal:SLOT:LEVEL` raises one on purpose), a locked slot is named after the story's start unit for it, and
the state line's `lv=` and `xp=` list unlocked teams only.

The tab's last section, **Story**, offers all three heroes at the hero select, sets the cleared stories, and starts any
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

* `--selftest` (`port_selftest_cheats.c`) runs on the live process's GameData, battle state, map gold counter and random number state
  and puts them all back. It checks that the off state changes nothing (the whole `PlayerData` byte for byte, the hook the identity);
  gold set, add, clamps, the map counter and the refusals by scene; monster and marshal levels (never lowered, a monster the player does
  not have untouched, derived stats equal to a fresh `stats_compute`, current hit points kept, the experience copy in step, a slot never
  built untouched); the names decoded from the text bank; the script ops; the hook's decision table for both switches.
* `python tools/checks/cheat_flows.py battle --mode off|onehit|invincible|both` plays mission 1's first battle with the switches set
  through `--autoplay`'s `CHEAT` line and reads the six monsters' hit points of every frame from the state line.
* `python tools/checks/cheat_flows.py progress` sets gold, levels and both battle switches on mission 1's map, wins the mission and checks
  that nothing was lost on the way (levels kept after the result windows, gold plus the prize).
* `cheat_flows.py ffsoak` (`fast-forward.md`) uses the cheats at random along a long soak.

## Cheats v2: more cheats

Nine more cheats on the same tab, under the same rules: inert until the master switch is on (a switch set while the master switch is off
is not taken), all of them off again when the master switch goes off.

| Cheat | How it works | Game routine | Where |
|---|---|---|---|
| **Give a monster** (and **every monster I don't have**) | Exactly what a mission script's gift does (opcode 35, mode 0) without the popup: `roster_init_from_def(level, def, roster)` builds the roster record (base stats, then the level-ups of `roster_grow` with the game's random rolls, no skill card, in no team) and `monster_set_owned(0, id, 1)` flags it owned and seen. A monster the player has (owned flag, or in an unlocked team) is **refused**: the roster holds one record per monster, and the script's gift would rebuild it at the new level and drop its equipped cards. New monsters are in no team; Team Make Up places them. Level 1 to 99. Ids 0..0xB0 (and new monsters of mods). | `roster_init_from_def`, `monster_set_owned` | hub, map |
| **Unlock marshals** (one, or every locked one of the story) | Through the game's only unlock, `start_unit_give(slot)` (opcode 35 mode 2, NEW GAME; handbook 4.3): the slot's team becomes the story's start unit, the marshal is unlocked and seen (what opcode 58 tests), its monsters owned and assigned. One thing more than the game: a start monster that the player already has in another unlocked team stays there and the new team gets an empty place (the game would put it into two teams); monsters the slot's old formation had assigned and that are not in the new team are set to "no team". The marshal is not deployed: Team Make Up does that. | `start_unit_give`, `roster_set_formation`, `formation_set` | hub, map |
| **Skill cards**: N copies of a card, or **fill the stock** | One card at a time through `skill_card_add` (the mission reward's and the trader's: the first free place of `GameData.skill_cards`) until N or the cap of 512 (what the trader shows as "/512"; `skill_card_add` itself drops a card when the stock is full). The list shows the names the results window uses (text `0x552 + id`). | `skill_card_add`, `skill_card_count` | hub, map |
| **Freeze the mission clock** | The clock tick `map_clock_tick` asks `port_map_clock_frozen()` before it adds its 2 seconds and lowers the time limit (a rule of `gen_pc_sources.py` in the generated copy of `map.c`). It holds the clock, **except on a minute that a time condition of the running mission script tests**: opcode 57 (day or any day, hour, minute), 49 (the end time) and 48 (midnight). The game holds such a condition true for one game minute (30 ticks, handbook 1.4); a clock held on that minute would make it true every frame. So on such a minute the clock runs on to the next one and stops there: the event fires once, as without the cheat. Frame waits (opcode 25) and dialogues count frames, not the clock, and are not affected. | `map_clock_tick` (hooked) | map |
| **Team speed x2 / x4** | The movement step `map_units_move` sets a unit's velocity from its speed class (0.75 to 0.25 a tick); for the player's units the PC copy multiplies it by `port_map_move_scale(0)` (two rules: x and z). The rest of the step is the game's: the collision test against other units (with its sidestep), the terrain test that undoes a step onto blocked ground (terrain 0x63, one axis then the other), arrival at a base and the engagement test. At x4 a step is at most 3 units, a tenth of a 32-unit terrain cell, so no step can cross a wall. Enemy units keep their speed. | `map_units_move` (hooked) | map |
| **Win the current mission now** | Calls the mission script's own closing block as its condition would (`map_script_call(offset)`, the interpreter's call), at a moment when the script stands at its main loop: map in play (mode 0, phase 0), no window or message open, not paused, script mode 4, call depth 0, pc at the loop's entry. The block is the first one that a condition of the main loop calls and that, **walked on paper with the live state** (clock, bases, script flags including those the walk sets, the roster with the walk's own gifts, defeated units, finished stories), ends in `end_mission result=won` without a battle. So the dialogue, the reward gold and cards (opcode 39), the last gift guarded by opcode 59 (Blackland Fire Dragon in y01), the results window and the step to the next mission are the game's. A block that would end in a loss now is not called: Y13's closing block ends won only when Mai's team was the one that met Joey (flag 1 = 2), so the button stays off ("Not yet") until then. A condition the walk cannot decide (a unit near a point, opcode 54; 61) makes it pass that block over. All 53 mission maps have such a block (the self test walks every script of the disc). The walk is needed: starting the first closing block at once loses Y13. | `map_script_call`, the script | map |
| **My damage x1 / x2 / x4**, **enemy damage x1 / x1/2 / x0** | The hit point hook (`port_battle_hp_hook`, the eight stores of `battle.c`) scales the loss of a **hit** (kind 0: attacks, special attacks, skills) after the game's damage formula: an enemy monster loses 2 or 4 times as much (down to 0), one of the player's half (rounded down) or nothing. Damage over time of a status and what a skill costs its own side are not hits. Invincible and one-hit wins come first. The damage number on the screen and the battle score show the game's own (unscaled) value. | `port_battle_hp_hook` (existing anchors) | battles |
| **Infinite energy** | 26 stores of a battle monster's energy in `battle.c` (the acting monster's cost of an attack, a special attack, a skill and a flee, its linked allies' cost, and what a hit, a special attack or a skill takes from or gives to a target) ask `port_battle_energy_hook(monster, old, new)`, which keeps the player's side at the old value when the store would lower it. Gains pass. | new rules in `gen_pc_sources.py` | battles |
| **Experience x1 / x2 / x4** | The two places where a battle adds earned experience to the running copies that the result windows level up from, `battle_add_exp` (a monster's, with the game's affinity bonus already added) and `battle_add_marshal_exp` (the marshal's), add `port_battle_exp_hook(side, ..., amount)`: the player's side gets the amount times 2 or 4 (the copies are capped at 0xFFFF as before). The level-ups then run as usual (`battle_mon_regrow` to `roster_grow`, `battle_marshal_regrow` to `marshal_grow`). | new rules in `gen_pc_sources.py` | battles |

"hub, map": the actions refuse in the Team Make Up screens (scenes 1 and 2: they list the roster and the cards as they were when they
opened), in a battle, on the title and during a scene change, with the reason in the tab.

### The new hooks (no decomp edit)

`tools/gen_pc_sources.py` adds:

* `battle.c` (already generated for the hit point hook): one rule of 20 places `bm->energy = EFFECT_MAX0(v)` / `bm->energy = 0` (the acting
  monster: 19 costs and the flee), one of 2 places `bs->monster[lk].energy = EFFECT_MAX0(v)` (linked allies), one of 4 places
  `tm->energy = ...` (targets), and one rule each for `v = sl->stats.exp + bonus;` and `v = as->marshal.exp + add;`. Each counts its
  anchors, so a change of `battle.c` that moves one stops the build.
* `map.c`, compiled from a generated copy too (`CMakeLists.txt`): the clock tick's `if (TestBit(g->flags, 0) == 0)` gains `&& !port_map_clock_frozen()`, and the two
  velocity lines of `map_units_move` multiply by `port_map_move_scale(s)`.

The decomp sources and the GameCube build are untouched.

### Ops of `--menu-script` (`cheat=`) and `--autoplay` (`CHEAT`), state line

`give_monster:ID:LEVEL`, `give_all:LEVEL`, `unlock:SLOT|all`, `give_card:ID:COUNT`, `fill_cards:ID`, `win_now`, `freeze_clock:0|1`,
`move_speed:1|2|4`, `dmg_mine:1|2|4`, `dmg_enemy:100|50|0`, `energy:0|1`, `exp_mult:1|2|4` (the first set: `on`/`off`, `gold_set:N`, `gold_add:N`, `monsters:all|teams:LEVEL`, `monster:ID:LEVEL`, `marshals:all|teams:LEVEL`, `marshal:SLOT:LEVEL`, `invincible:0|1`, `onehit:0|1`). The state line has `cheat2=` (the six switches,
then the counters: energy losses undone, experience gains multiplied, hits scaled, clock ticks held, ticks it ran on at an event minute,
things given, wins started; last, 1 when win now could start at this frame), `cards=` (cards in the stock) and `xp=` (the ten teams'
experience, like `lv=`).

### Self test and flows

* `--selftest` (`port_selftest_cheats2.c`, after the first cheat test, with the same save and restore plus the map scene, the script
  context, the mission script buffer and the scene) covers the off state, gifts against what `roster_init_from_def` builds with the same
  random numbers, unlocks against `start_unit_give`, cards up to the cap, the clock through the generated `map_clock_tick` (held, run on
  through a tested minute, midnight, the end time), the speed factor, win now on synthetic scripts and over every mission script of the
  disc, the damage, energy and experience hooks, and every script op.
* `python tools/checks/cheat_flows2.py battle|collection|clock|y15|speed|menushots`: the battle switches on mission 1's first battle;
  gifts, unlocks and cards saved and loaded in a second process, then a mission won with `win_now`; the frozen clock (also through
  Y15's 08:30 event, which fires once); team speed with no frame inside blocked ground; screenshots of the tab
  (`--menu-script scroll=<pixels>` scrolls long tabs).
* `story_run.py --cheats onehit,invincible,win` uses win now on every mission (and passes any `op:value` item on as a `CHEAT` line);
  it plays a whole story to its ending.

### Things to know

* **"Unlock every marshal" early in a story** gives the start teams of later chapters at once. Later mission scripts take some of those
  monsters back (opcode 36, "out of every formation, owned flag cleared") before they give them again as the story intends; y02's
  opening removes Gazelle. That is the scripts' own behaviour, not the cheat's.
* **Infinite energy** keeps the player's side able to act, so a battle no longer ends with "nobody can act" while the player has monsters
  left: it ends when a side is beaten or flees.
* **Damage numbers** show the game's computed damage, not the multiplied loss (as with the invincible switch).
