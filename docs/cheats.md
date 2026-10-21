# Cheats (2026-10-13)

The menu's **Cheats** tab (F1, then the tab, or the Cheats entry of the menu bar): gold, monster levels, marshal levels, an invincible side
and one-hit wins. Everything is **off by default**, nothing is applied until the user turns the master switch on and presses a button
or ticks a box, and **nothing on the page is kept in the settings file**: every run starts with cheats off. Gold and levels are written into the
game's own data, so a game saved after using them keeps them (the tab says so).

Code: `port/src/port_cheats.c/.h` (the logic, no menu), `port_menu_cheats.cpp` (the page and the `--menu-script` ops),
`port/tools/gen_pc_sources.py` (the eight battle hooks, see below), `port_selftest_cheats.c`, `port/tools/cheat_flows.py` (a real battle).

## What each one does

| Cheat | What it does | Where it works |
|---|---|---|
| **Enable cheats** | The master switch, this run only. While it is off every button does nothing, the battle switches are off and the hook returns what the game computed. Turning it off turns both battle switches off. | everywhere |
| **Gold** | Set the gold, add to it, or set the maximum (9,999,999, what the HUD shows). Through the game's own setter `fn_800A702C`; in the map scene the scene's own counter (`MapScene.gold`, written back to GameData by the scene) is set too. | the mission hub, the map, the two card menus |
| **Monster levels** | Raise every owned monster, the monsters of the ten teams, or one monster to a level (1 to 99). The experience is set to the game's value for the level (`fn_800A5460`) and the game's own level-up routine (`fn_800A63AC`) adds the stat growth of every level gained, with the game's random rolls, so hit points, attack, defence and energy come out as if the levels had been earned. **A level is never lowered** (a monster already at or above it is left alone). | same |
| **Marshal levels** | The same for the unlocked marshals of the current story, all or one team slot: experience, then `fn_800A5A08` for the stat growth. Marshals that are not unlocked are left alone. | same |
| **Invincible** | The player's monsters never lose hit points in a battle: every place where the battle code lowers their points (hits, damage over time of a status, the points a skill takes from the user's other monsters) leaves them where they were. The battle goes on as usual (hit reactions, damage numbers). | battles |
| **One-hit wins** | Any hit that lands on an enemy monster leaves it with no hit points; the game's own defeat follows (rewards, score, animation). Damage over time and an enemy skill's own cost do not count as a hit. | battles |

"Owned" means the game flags the monster as owned (`fn_800A7814`) or a team has it (the first monsters of a story are in a team without
the flag). Monsters the player does not have are never touched.

The tab's last section, **Story** (2026-10-21), offers all three heroes at the hero select, sets the cleared stories, and starts any
mission of any story with the state the earlier missions leave: [mission-select.md](mission-select.md).

### Not during a battle, and why

Gold and level actions refuse while a battle runs (and during a scene change, on the title and in a movie), with the reason in the tab and
a toast. A battle keeps pointers into the same unit records (`BattleMonster.slot`) and counts experience up from copies it took at the
start, so changing the roster under it would be inconsistent. The two battle switches are the opposite: they only act inside a battle.

### How the levels reach the screens

The game keeps a runtime copy of each deployed team (`ArmySlot`, 8 per side) with the computed stats (`fn_800A5CFC`). After a level action
the port rebuilds the copies of the built teams with the game's own `fn_800A69F4(side, slot, -1, 0)`, as the map scene does itself whenever
it shows a unit (`init` off: the current hit points and skill charges stay; the level-up does not heal, as in the game). A slot that was
never built has no marshal and is skipped (rebuilding it would build a team out of a zeroed formation index). `fn_800A5CFC` leaves the
copy of the experience alone when `init` is off, and the battle counts its experience up from that copy and writes it back to the
roster, so the port copies the roster's experience into it (a stale copy would take the level away after the next battle).
Caches that only the game refreshes when it opens a screen (a map unit's speed class, the Team Make Up list a menu has built) catch up when
the game does that, exactly as after a level-up in a battle.

## The battle hook

The battle code lowers hit points in eight places of `src/game/effect.c`. A cheat has to decide *before* the store, because the defeat
logic follows each store in the same function (`if (ts->stats.hp == 0) { rewards, score, defeat animation }`), so undoing a loss on the
next tick would leave a monster defeated and rewarded, and applying a flag on the next tick would be a tick too late for a lethal hit.
Heals (stores that raise the points) and the forced defeat of a whole side (`fn_800BAA78`) are not hooked.

The hook is **not a decomp edit**. `port/tools/gen_pc_sources.py` writes a PC copy of `effect.c` into the build directory (as it does for
`math.c` and `debug.c`), replacing each store

```c
ts->stats.hp = EFFECT_MAX0(r);                       /* five hits: fn_800B6E00 B6B3C B6414 B5EF8 B4A40, kind 0 */
as->stats.hp = EFFECT_MAX0(base);                    /* the damage over time of a status, fn_800B83E4, kind 1 */
o->stats.hp = v & ((-v & ~v) >> 31);                 /* a skill's cost to the user's other monsters, fn_800B44E4, kind 2 */
```

with `... = port_battle_hp_hook(tm, kind, old, <the original expression>)`. Each rule counts its anchors (5, 1 and 1, plus the
declaration), so a change in `effect.c` that moves one stops the build instead of silently losing the hook. The decomp source and the
GameCube build are untouched. Unit side: the hook finds the side from the `BattleMonster` pointer's place in the battle state
(`lbl_801BF7E0.side[0]` is the player, `[1]` the enemy; a record that is not in the state is left alone).

## Self test and flows

`--selftest` (`port_selftest_cheats.c`, 98 checks; it runs on the live process's GameData, battle state, map gold counter and random number state and puts them all back): the off
state changes nothing (the whole `PlayerData` is byte for byte the same, gold unchanged, the hook is the identity); gold set, add, clamps, the map counter, the refusals by scene
(battle, title, scene change); monster levels (one, teams, all, never lowered, a level above 99 asks for 99, a monster the player does not have refused and untouched, derived
stats equal to a fresh `fn_800A5CFC` of the roster, current hit points kept, the experience copy in step, a slot that was never built untouched, the cap of 9999);
marshal levels (a locked marshal untouched); the names of every owned monster and of the marshals decode from the game's text bank ("Blue-Eyes White Dragon (Azrael)",
"Shadow Specter", "Yugi"); the ops of `--menu-script`'s `cheat=` and `--autoplay`'s `CHEAT` line; the hook's decision table for both switches (every kind, both sides, a record that
is not in the battle state), the counters, and the master switch.

`python port/tools/cheat_flows.py battle --mode off|onehit|invincible|both` plays mission 1's first battle on the PC with the switches set through `--autoplay`'s `CHEAT` line and
reads the six monsters' hit points of every frame from the state line (2026-10-13 runs):

| Mode | Frames | Own side | Enemy wolf | Counters |
|---|---|---|---|---|
| off (control) | 2,493 | ends at 351 (of 480) on the third monster | 750 down in steps | none |
| onehit | 763 | loses points as usual | 750 straight to 0 in one frame, never an intermediate value | 1 first-hit defeat |
| invincible | 2,507 | 800 / 800 / 480 at the end, never a frame below the start | steps down as usual | 1 loss undone |
| both | 783 | never a frame below the start | 750 straight to 0 | 1 and 1 |

`python port/tools/cheat_flows.py progress` sets gold 5000, every monster to level 30, every unlocked marshal to level 30 and both battle switches on the mission's map, wins mission 1
and checks that nothing was lost on the way: before the cheats the ten teams' monsters are level 1; after `monsters:all:30` (10 monsters) and `marshals:all:30` (3 unlocked marshals) every
monster is 30; after the mission (7 first-hit defeats, 2 losses undone) the levels are still 30 (the experience copy is kept in step; by the code (`fn_800BA594`) a stale one would have been written back over the roster at the first
result window) and the gold is 6,758 (5,000 plus the mission's prize). The Team Make Up menu shows Lv. 30 for the marshal and the three monsters (screenshots in
`%LOCALAPPDATA%/Temp/ps/fbkcheat_review/`, game content: not in the repository).

The same soak as for fast forward (`cheat_flows.py ffsoak`, see `fast-forward.md`) used the cheats at random along the way (gold set and added, monsters and marshals raised, both battle switches on and off, the master switch on and off, in every scene it passed through, battles included): the refusals came back with their reasons, the actions that ran changed what they said, 6 enemy monsters fell to a first hit, and the game ran on.

The marshals' levels of the other seven teams stayed (12, 2, 14, ...): those marshals are not unlocked in the first mission of the story, and the action leaves marshals that are not
unlocked alone (`marshals:all` is "every unlocked marshal"; `marshal:SLOT:LEVEL` is the way to raise one on purpose).

What was not done: a person clicking the buttons (the tab was driven with `--autoplay`'s `CHEAT` line and `--menu-script`, and looked at in screenshots: the page renders, the lists are filled,
the buttons carry the level of the slider); the cheats in the hub and the card menus (the actions are scene-independent code that the self test covers with the scene faked; the flows ran on the
map); and an effect on a real second player (the arena battles of the challenge mode have the player on side 0 too, but none was played).
