# 1v1 versus: how the battle supports it, the rules, local play

How the game's battle supports two human players, the versus rules (R1-R12) and the decomp hooks they need, and the local mode. The
shared core (session file, team build, round loop, scoring, hooks) is [versus-core.md](versus-core.md); the online design
(lockstep, connection, checks, anti-cheat) is [multiplayer-plan.md](multiplayer-plan.md).

**In short:** the battle already supports a human on either side. Each side has a
computer switch (`BattleSide.cpu`, `battle_side_set_cpu`/`battle_side_is_cpu`). With side 1's switch off, the whole command menu
(attack, special, item, info, flee, guard, wait, target choice, card list) runs for side 1's monsters, because every phase works
relative to the side. The one thing tied to player 1 is the pad port: every battle read is `game_pad_query(0, ...)` in the
original. Teams, levels, cards and the arena are set with the game's own set-up calls, and battles can be started one after another
from the debug-menu root with no map in between. The game's own Team Make Up also edits side 1's unit (the debug menu's TEAM-EDIT 1),
so game-styled team screens are possible too.

Decomp hooks (section 7): the battle pads per side (D1), a stalemate cap (D3), the win screen (D4); Team Make Up pads (D2) only for
game-styled team screens.

## 1. Starting a match: yes, from two chosen teams

- **How the game does it.** `debug_duel_setup(set, index)` (`card_data.c`; despite its name, it is challenge mode's foe ladder:
  `card_menu.c` mode 8 calls it once per round) and `mission_setup_enemy` build a unit in this order:
  1. `roster_init_from_def(level, def, roster_get(side, id))`: every monster at level 1 first, then the three at their level.
  2. The cards: `roster->skill[s] = { id, SkillDef.max_uses }`.
  3. `formation_set(side, slot, marshal, m0, m1, m2)`, then `marshal_init_level(level, marshal_def_get(m), marshal_rec_get(side, slot))`.
  4. `marshal_set_unlocked`, `monster_set_owned`, `roster_set_formation`.
  5. `army_slot_refresh(side, slot, formation, 1)` and `battle_side_set_army_slot(side, slot)`.
- **The arena** is `dbg_var_set(3, arena)` and the time of day is `dbg_var_set(7, t)` / `game_set_time_of_day`. The battle is then pushed:
  `scene_request_push(3, 0)` (scene 3's enter: `battle_enter(kind, debug_var[3], debug_var[7] % 3)`).
- **Terrain:** `battle_enter` sets the terrain from the arena (a 17-case switch), and `battle_attach_all` recomputes the stats with
  it (`army_slot_refresh(side, slot, -1, 0)`). The port only sets the neutral terrain bonus (`game_set_terrain_bonus(7)`, as `--start-battle` does).
- **`--start-battle`** already does this from the debug-menu root (`port_mission_select.c` `run_battle`), with a mission's army
  against its enemy unit.
- Both sides can be built with the calls above at any level from 1 to 99, with a marshal and level, and up to 3 cards a monster at
  full uses. Mirror matches work (the same ids on both sides, since each side has its own roster in `GameData`). Team Make Up then
  shows the built unit.
- **Constraint 1: one monster id at most once per team** (the roster is indexed by id per side). Both sides may field the same monster.
- **Constraint 2: a unit needs a marshal** (`Formation.marshal < MARSHAL_COUNT`, 0x39 marshals). The marshal matters: its
  affinity bonuses are applied in `stats_compute` and its ability in `battle_marshal_ability`.
- **Constraint 3: building writes `GameData`**, including player 1's own roster and formations (side 0 is the save's army). The mode must
  snapshot `g_game` on entry and restore it on exit. Nothing on the path can save (scene -1, 1 and 3 have no save point).
- **Stat growth is random:** `roster_init_from_def` grows the stats through `roster_grow` with the game's random rolls (monster 1 at
  level 30 gets a few HP more or less from build to build). The versus core seeds every monster's roll from the series seed, the
  monster id and the level, so a monster gets the same roll in every round and on either side (versus-core.md "Team build").

## 2. Player 2: the game's own menu works for side 1; only the pad port is fixed

- **Who decides a turn.** `battle_update` asks `battle_side_is_cpu(side)` for the acting monster.
  - `battle_turn_step` phase 5 opens the command menu when the switch is 0; when it is 1 it goes to 0x10-0x12 (`battle_ai_choose`).
  - The switch is written only by `title.c`: `title_enter` sets 0/1, the title demo sets 1/1. `battle_enter` does not touch it.
- **Every menu phase works relative to the side:**
  - target choice: `0xFF << ((side ^ t) * 8)`;
  - the card list `battle_menu_row_build(…, side, mon, …)`;
  - info opens on `side`;
  - flee `battle_flee_roll(side)` sets that side's `fled`;
  - guard and wait score for `side`;
  - the status 6 limits.
- **The HUD and camera do not assume side 0 either.** The HUD draws the menu for `menu_actor`, whichever side it is. The camera grid
  is fixed in the world.
- **The pad does assume player 1.**
  - `battle_turn_step` reads `game_pad_query(0, 1/2, -1)` (pressed, repeat) and `game_pad_get_stick(0, 1)` (camera depth,
    phases 5 and 8).
  - `battle_update` reads port 0 at its top: the C-stick HP-plate toggle, START held for the summary, the title demo's START.
  - The HSD layer reads all four ports every frame, so `game_pad_query(1, ...)` already works.
- **`--start-battle`** boots into the debug menu, so `title_enter` never runs; `run_battle` sets the switches 0/1 as the title does
  (without it both stay 0 from `.bss` and the player would command the enemy too).
- **The hook (D1).** A side-to-port hook in `battle_turn_step` (4 call sites), plus `battle_update`'s 3 top reads (both versus
  pads). The port maps side 0 to player 1's port and side 1 to player 2's (0 outside versus). The rejected alternative, re-assigning
  Aurora's controllers whenever side 1 has the menu (`PADSetPortForIndex`), makes a button held across the swap a press (HSD derives
  edges from the previous read of port 0) and flips the keyboard and mouse owner several times a battle.
- **Keyboard and mouse.**
  - The keyboard is bound to Aurora port 0 (`port_input.c`: `PADSetKeyBindings`/`PADSetKeyboardActive(PAD_CHAN0)`), and the
    mouse's clicks are added to port 0 (`port_PADRead`). With D1 they belong to player 1 by default.
  - A "keyboard is player 2" option (not built) would bind the keys to port 1 instead (Aurora supports per-port keyboard bindings) and moves the
    first gamepad to port 0 (`PADSetPortForIndex`).
  - The mouse should follow the keyboard (the port of `port_PADRead`'s OR). Each player owns one port; no input is ever synthesised.

## 3. Round end: caught by the port, next round straight away

- **How a battle ends** (`battle_result`, `battle_can_continue`, handbook 3.6):
  - a side has no living monster;
  - a side fled (`BattleSide.fled`; the other side wins);
  - no monster of either side can act (all out of energy): the higher battle score wins, and equal scores are a draw.

  There is no clock. Score: attack +100, guard +300, wait -50, plus kills; challenge mode adds bonuses.
- **What stays readable after the pop:** `battle_get_winner()` (0, 1 or 2 = draw), `g_battle.phase_scratch` (`out`: 0 a side wiped out,
  1 both alive and decided by score, -1 none alive), and `side[].fled` and `side[].score`. All of them stay until the next `battle_enter`.
- **What happens next:** phase 0x83 calls `scene_request_pop()` back to the parent scene. On the `--start-battle` path that is the
  debug menu (scene -1, the root), where the port's frame hook can build the next round and push scene 3 again.
- **How long a round is:** an AI-against-AI battle with mission y01's armies lasts about 2,100-2,800 frames plus about 300-500
  frames of results and loading. At low levels most rounds end with every monster alive, out of energy, decided by score, not by
  knock-outs.
- **Carried over or reset:**
  - **HP and card uses** live in the army slot (`ArmySlotMonster.stats`), and the battle monsters point at them, so they carry over
    unless rebuilt. `army_slot_refresh(..., init 1)` resets HP to the maximum and the uses to the roster's (`stats_compute`); init 0
    keeps them (a dead monster then stays down in the next round).
  - **Experience, levels, affinity and the marshal's experience** grow only for side 0 in the result phases: `battle_add_exp(0, …)`,
    `battle_mon_regrow(0, i)` on the roster, `battle_affinity_drift(0, i, ±1)`, `battle_add_marshal_exp(0, …)`. Versus rebuilds both
    teams from the series' own record each round, which throws this away.
  - **The result windows and jingles are player 1's.**
    - The exp windows count side 0 only.
    - The win jingle plays when side 0 wins and the defeat jingle when side 1 wins.
    - The popups over the monsters (kinds 0xB/0xC/0xD) are correct for both sides.
    - The win screen hook (D4) replaces them in versus (R9).

## 4. Between rounds: team screen (local mode, not built)

**Roster sources** (all through `roster_init_from_def` on the side's roster):

1. **The whole monster table.** `MON_FOR_ROSTER` covers the 177 retail roster ids plus mod monsters (16-bit ids,
   `monster-limit.md`); `roster_get` takes them on both sides. Exclusions to decide (R2):
   - the three Egyptian Gods `0xA1`-`0xA3` (summon-only in the story; a God on the field also changes the arena on summon);
   - the combination results.
2. **A save's monsters.** Player 1 picks from the save in memory (side 0's roster is the save's). Player 2 needs a save copied into
   side 1's roster (read from card slot B; same `MonsterRoster` layout). Levels, stats and equipped cards come with it.
3. **Mod monsters** come with option 1 automatically.

**Other choices on the team screen:**

- **Levels:** a fixed level for everyone, a cap, or the save's levels.
- **Cards:** none, or up to three per monster from the whole card table. The game has one shared card inventory, so pooled cards
  would need a split; the versus screen should equip directly on the roster as `debug_duel_setup` does.
- **Marshal:** chosen, or one fixed marshal for both.
- **Arena:** 0-18. Arena 19 hangs the game unless a mod repaired it (`port_arena_usable`). The God-summon arenas 14 (0x0E),
  17 (0x11) and 18 (0x12) are listed separately. Mod arenas are 20-49.
- **Time of day:** 0-2.

**ImGui first.** A local part of the Versus tab, on the same rails as the online team panel. It is enough for every rule and works
with any controller, the keyboard or the mouse.

**Game-styled (realistic later).** The game's own Team Make Up runs for side 1: `cmenu_enter(arg)` takes the side from `arg & 0xF`,
and the debug menu's TEAM-EDIT row passes 0 or 1. Opened for side 1 it shows the side's marshal (Joey for marshal 1), its three
monsters, and the monster grid with side 1's owned monsters (unowned ones as "?").

What it needs:

- the pool marked owned and seen for that side (`monster_set_owned`);
- D2 (the card menu reads pad 0 at `card_menu.c` 359-361, 2420, 2928);
- a look at the rough edges, still unverified:
  - the gold shown is `GameData.gold`;
  - the card list is the shared inventory;
  - some card-menu code runs only for side 0 (`!m->rank_mode && m->side == 0`);
  - what B at the top level does.

## 5. Series modes

Single, best of N and first to N are built (session file `format`); elimination, endurance and handicaps are not.

| Mode | Rule | Notes |
|---|---|---|
| Single | one battle | the base everything else repeats |
| Best of N (3, 5, 7) | first to more than N/2 wins | draws: replayed or counted for nobody (R4) |
| First to N | first to N wins | the same loop without a round limit |
| Elimination | each player brings a pool of K (6 or 9); a monster knocked out (0 HP at the round's end) is out for the series; a player who cannot field 3 (or any) loses | fits the game's KO and score ends; the pool is picked once |
| Endurance | one team; HP and card uses carry over between rounds (`army_slot_refresh` init 0), no healing; the first side with no monster able to fight loses | as challenge mode carries side 0's state |

Options that apply to all modes:

- **Arena:** fixed, rotation (a list), random, or the loser picks.
- **Changes between rounds:** both players, the loser only, or none.
- **Handicap:** a per-player level offset or a cards limit.
- **Time of day.**

## 6. Versus the computer

The same session with side 1's switch on: `battle_side_set_cpu(1, 1)`, as in a story battle (`controller = computer` in the
session file). AI-against-AI series run unattended, which the versus soak (`--selftest-versus`) uses.

The computer has no difficulty setting (handbook 3.6 "The computer player": a fixed priority list with 1-in-N rolls), so difficulty
comes from its team: levels, cards, or a random or fixed opponent team. Challenge mode's own ladders (`debug_duel_setup` sets 0 and
1, 7 and 10 foes) could be offered as "Challenge ladder" opponents.

## 7. Decomp hooks (all `#ifdef TARGET_PC`; the console build keeps the literal 0, so matching is unchanged)

Each hook is a function pointer in `battle.c` that the port sets during a versus session (versus-core.md "The battle hooks").

- **D1: the battle's pad port per side.** `BATTLE_PAD(side)` asks `battle_pad_port_hook(side)` (0 without a hook) in
  `battle_turn_step`'s `game_pad_query` and `game_pad_get_stick` reads; `battle_update`'s three top reads, shared screen toggles
  (the HP plates, the START summary), go through `game_pad_query_ports` with `battle_pad_mask_hook()`.
- **D2 (only for game-styled team screens, not made):** the same for `card_menu.c`'s pad reads (the `cmenu` update and the X-held
  reads), per `m->side`.
- **D3: a stalemate cap.** Waiting costs no energy, and `battle_can_continue` needs only one monster with energy, so two players who
  only wait never end a battle (the AI waits 1 turn in 12, so story battles end). `battle_force_end_hook()` makes
  `battle_can_continue` return 0; the battle then ends through its own result path, decided by score.
- **D4: the win screen.** `battle_skip_results_hook()` skips the side-0 exp windows and jingles of phases 0x81-0x82 (R9).
- **D5 (dropped):** a decision hook at phase 0x11 before `battle_ai_choose`. Online runs both pads in per-tick lockstep instead,
  because one decision per turn desyncs (the time spent in the menu changes the next roll; [multiplayer-plan.md](multiplayer-plan.md)
  section 2).

The online view adds D7-D9 and the turn timer and menu hiding hooks (multiplayer-plan.md section 8).

## 8. Online

Online versus runs the same session, team build and round loop, with both PCs running both players' pads in per-tick lockstep
(the host's as port 0, the guest's as port 1): [multiplayer-plan.md](multiplayer-plan.md).

## 9. Rules

| # | Topic | Rule |
|---|---|---|
| R1 | Roster | all monsters |
| R2 | Gods and combination results | Gods off, as an option; fusion monsters (combination results) get their own toggle |
| R3 | Levels | the host selects the levels |
| R4 | Draws in a series | replay once, then the round counts for nobody |
| R5 | Cards | up to 3 per monster, any card |
| R6 | Marshal | chosen by the player |
| R7 | Flee | allowed; it concedes the round |
| R8 | Stalemate (two players who only wait never end a battle) | a cap, configurable (D3) |
| R9 | Player 1's exp windows and jingle after each round | replaced by a Player 1 / Player 2 win screen (D4); the players' names are shown on the port's own screens |
| R10 | Who may change monsters between rounds | both players; loser-only as an option |
| R11 | Player 2's input (local play) | the second controller |
| R12 | Where the mode starts | a Versus tab in the settings menu |

## 10. Local mode: what is built

`--versus <file>` plays a local series from a session file, with a human or the computer per side; a human side 1 reads pad port 1
(the second controller, R11). Not built: a local part of the Versus tab (team pick, between-rounds panel; section 4), the
keyboard-as-player-2 option, elimination, endurance and handicaps (section 5), game-styled team screens (D2), bringing a save's
monsters (player 2 from card slot B into side 1's roster).

## 11. Risks

- **The debug menu as the root:** it must stay hidden behind the versus screen. Its LOAD/SAVE rows must not be reachable: the
  port does not pass input to it while versus is open.
- **`GameData` clobbering** without the snapshot: player 1's roster and formations, side 1's ladder.
- **Team Make Up for side 1 is a developer path** (game-styled team screens only): its rough edges are unverified.
- **Presentation asymmetry:**
  - the HP plates (side 0 at the bottom);
  - the exp windows, the jingle and the boss theme: `battle_start_music` picks the boss row when side 1 uses army slot 0, so
    versus could use slot 1 for the normal theme;
  - a God summoned by player 2 uses the enemy summon arena and the alternate (enemy) form `id + 0x13`.
- **Effect modules** run the same for a human side 1 as for the computer side 1, but specials and cards chosen by a human side 1
  have not been exercised one by one.
- **The battle kind** is 0xD from the debug-menu root against 0xC from a map or challenge. Their difference, bit 0, was not found
  tested on the battle's set-up path as read; story battles use 0xC. (Kind 0x11 is the debug menu's PREVIEW, scene 0, not
  challenge mode. Challenge battles are pushed from scene 2 and enter with 0xC.)

