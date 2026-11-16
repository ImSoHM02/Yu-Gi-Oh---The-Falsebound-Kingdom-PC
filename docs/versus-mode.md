# Local 1v1 versus mode: feasibility and plan (2026-11-02, lane VERSUS)

The shared core (session file, team build, round loop, scoring, hooks) is built: [versus-core.md](versus-core.md) (lane OV1).

Study only: nothing here is a feature yet. The online design that builds on it (lockstep, connection, checks, anti-cheat) is [multiplayer-plan.md](multiplayer-plan.md).

**Verdict: feasible, and smaller than expected.** The battle already supports a human on either side. Each side has a
computer switch (`BattleSide.cpu`, `battle_side_set_cpu`/`battle_side_is_cpu`). With side 1's switch off, the whole command menu
(attack, special, item, info, flee, guard, wait, target choice, card list) runs for side 1's monsters, because every phase works
relative to the side. The probe showed this on PC: side 1's monsters attacked when commanded. The one thing tied to player 1 is the pad
port: every battle read is `game_pad_query(0, ...)`. Teams, levels, cards and the arena are set with the game's own set-up calls,
and battles can be started one after another from the debug-menu root with no map in between (the probe ran three in a row). The
game's own Team Make Up also edits side 1's unit (the debug menu's TEAM-EDIT 1), so game-styled team screens are realistic too.

Decomp changes needed: one small guarded change for the battle pads (D1). Two more are optional: Team Make Up pads (D2) and a
stalemate cap (D3).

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
- **Probe (`PORT_VERSUS_TEAMS`):** both sides built with the calls above at any level from 1 to 99, with a marshal and level,
  and up to 3 cards a monster at full uses. Mirror matches work (the same ids on both sides, since each side has its own roster in
  `GameData`). Team Make Up then shows the built unit.
- **Constraint 1: one monster id at most once per team** (the roster is indexed by id per side). Both sides may field the same monster.
- **Constraint 2: a unit needs a marshal** (`Formation.marshal < MARSHAL_COUNT`, 0x39 marshals). The marshal matters: its
  affinity bonuses are applied in `stats_compute` and its ability in `battle_marshal_ability`.
- **Constraint 3: building writes `GameData`**, including player 1's own roster and formations (side 0 is the save's army). The mode must
  snapshot `g_game` on entry and restore it on exit. Nothing on the path can save (scene -1, 1 and 3 have no save point).
- **Stat growth is random:** `roster_init_from_def` grows the stats through `roster_grow` with the game's random rolls. In three
  builds, monster 1 at level 30 had 1,689, 1,680 and 1,684 HP. For fairness, roll each player's monsters once per series and keep
  the `MonsterRoster` copies (in a mirror match, copy the same roll to both sides).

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
- **Probe.** A `--start-battle` run with both switches off and a script pressing A on port 0: side 1's monsters took the menu
  (`acting` 0x100/0x200/0x400 reached phase 0x17, attack) and hit side 0. A run with `B` showed side 1 waiting by command.
- **Found on the way (fixed in this branch, commit da7c6dc).** `--start-battle` boots into the debug menu, so `title_enter` never
  ran. Both switches were still 0 (`.bss`), and the toolkit's **Test in game…** battle waited for the player to command the enemy
  too. `run_battle` now sets 0/1 as the title does.
- **Recommended fix (D1, decomp).** A side-to-port hook in `battle_turn_step` (4 call sites), plus `battle_update`'s 3 top reads
  (port 0, or both versus pads). The port maps side 0 to player 1's port and side 1 to player 2's (0 outside versus).
- **Port-only fallback (not recommended).** Re-assign the controllers with Aurora's `PADSetPortForIndex` / `PADSetKeyboardActive`
  whenever side 1 has the menu, so controller 2 *is* port 0 during its turns. It changes no game code and fakes no input.
  - Drawback: HSD derives button edges from the previous read of port 0, so a button held across the swap becomes a press.
  - Drawback: Aurora's controller mapping is changed several times a battle, and the keyboard and mouse owner flips with it.
- **Keyboard and mouse.**
  - Today the keyboard is bound to Aurora port 0 (`port_input.c`: `PADSetKeyBindings`/`PADSetKeyboardActive(PAD_CHAN0)`), and the
    mouse's clicks are added to port 0 (`port_PADRead`). With D1 they belong to player 1 by default.
  - A "keyboard is player 2" option binds the keys to port 1 instead (Aurora supports per-port keyboard bindings) and moves the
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
- **Probe, `rounds=3`, both sides AI on arena 3, mission y01's army against its enemy unit 0:** three battles back to back, each
  about 2,100-2,800 frames plus about 300-500 frames of results and loading. All three ended with every monster alive, out of
  energy, decided by score (2862-2112, 3438-1113, 2491-1388). At low levels most rounds are decided by score, not by knock-outs.
  In the level-30 mirror match, both monster 0s were knocked out and side 1 won 7617-6881.
- **Carried over or reset:**
  - **HP and card uses** live in the army slot (`ArmySlotMonster.stats`), and the battle monsters point at them, so they carry over
    unless rebuilt. `army_slot_refresh(..., init 1)` resets HP to the maximum and the uses to the roster's (`stats_compute`); init 0
    keeps them. The probe showed both: `heal=1` started every round full, and `heal=0` kept 275/800 and a dead monster (0 HP), which
    stays down in the next round.
  - **Experience, levels, affinity and the marshal's experience** grow only for side 0 in the result phases: `battle_add_exp(0, …)`,
    `battle_mon_regrow(0, i)` on the roster, `battle_affinity_drift(0, i, ±1)`, `battle_add_marshal_exp(0, …)`. Versus rebuilds both
    teams from the series' own record each round, which throws this away.
  - **The result windows and jingles are player 1's.**
    - The exp windows count side 0 only.
    - The win jingle plays when side 0 wins and the defeat jingle when side 1 wins.
    - The popups over the monsters (kinds 0xB/0xC/0xD) are correct for both sides.
    - Accepting this for v1 is a rule (R9); hiding it needs a decomp hook.

## 4. Between rounds: team screen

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

**ImGui first (recommended).** A "Versus" window in the settings menu, next to Mission select (`port_menu_story.cpp`), on the
same rails. It is enough for every rule and works with any controller, the keyboard or the mouse.

**Game-styled (realistic later).** The game's own Team Make Up runs for side 1: `cmenu_enter(arg)` takes the side from `arg & 0xF`,
and the debug menu's TEAM-EDIT row passes 0 or 1. The probe opened it for side 1 (`PORT_VERSUS_TEAMEDIT=1`): it shows the side's
marshal (Joey for marshal 1), its three monsters at level 20, and the monster grid with side 1's owned monsters (unowned ones as "?").
Screenshots: `<scratch>/review/files/versus/teamedit_side1_*.png`.

What it needs:

- the pool marked owned and seen for that side (`monster_set_owned`);
- D2 (the card menu reads pad 0 at `card_menu.c` 359-361, 2420, 2928);
- a look at the rough edges, still unverified:
  - the gold shown is `GameData.gold`;
  - the card list is the shared inventory;
  - some card-menu code runs only for side 0 (`!m->rank_mode && m->side == 0`);
  - what B at the top level does.

Mock-up of the ImGui flow:

```
Versus  ---------------------------------------------------------------
 Player 1: [Keyboard + mouse v]        Player 2: [Controller 2 v] / [Computer]
 Format:   (o) Single  ( ) Best of [3]  ( ) First to [3]  ( ) Elimination  ( ) Endurance
 Monsters: [All monsters v]  Level [30]   Cards [up to 3]   Gods [off]
 Arena:    [Fixed: 5 v] / Rotate / Random / Loser picks     Time [Day v]
 Changes between rounds: [Both players v]                   [Start]
---------------------------------------------------------------------- 
 Team (Player 1)           Team (Player 2)
 Marshal  [Yugi v] Lv 30   Marshal  [Joey v] Lv 30
 1 [Dark Magician  v] Lv30 cards [..][..][..]   1 [...]
 2 [...]                                       2 [...]
 3 [...]                                       3 [...]
---------------------------------------------------------------------- 
 Round 2 of best of 3: Player 1 leads 1-0 (round 1: score 2862-2112, both alive)
 [Change team]  [Arena: 7]  [Next round]  [End series]
```

## 5. Series modes (short list)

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

The same session with side 1's switch on: `battle_side_set_cpu(1, 1)`, as in a story battle. The probe ran AI-vs-AI series
(`cpu0=1,cpu1=1`) unattended; that is useful for a self-test soak of the series loop.

The computer has no difficulty setting (handbook 3.6 "The computer player": a fixed priority list with 1-in-N rolls), so difficulty
comes from its team: levels, cards, or a random or fixed opponent team. Challenge mode's own ladders (`debug_duel_setup` sets 0 and
1, 7 and 10 foes) could be offered as "Challenge ladder" opponents.

## 7. Decomp changes (all `#ifdef TARGET_PC`; the console build keeps the literal 0, so matching is unchanged)

- **D1 (needed): the battle's pad port per side.** In `battle.c`:

  ```c
  #ifdef TARGET_PC
  s32 port_battle_pad(s32 side);   /* port: the pad port of the side's player; 0 outside versus (port_versus.c) */
  #define BATTLE_PAD(side) port_battle_pad(side)
  #else
  #define BATTLE_PAD(side) 0
  #endif
  ```

  - `battle_turn_step`: `game_pad_query(BATTLE_PAD(side), 1, -1)`, `(…, 2, -1)` (lines 1504-1505), and
    `game_pad_get_stick(BATTLE_PAD(side), 1)` (1579, 2288).
  - `battle_update`'s three top reads (1067-1069) are shared screen toggles (the HP plates, the START summary). Either keep them
    at port 0, or read every versus pad with the existing `game_pad_query_ports(port_battle_pad_mask(), …)` (`pad.c`).
- **D2 (only for game-styled team screens):** the same for `card_menu.c`'s reads (`cmenu` update 359-361, the X-held reads at 2420 and 2928):
  `game_pad_query(CMENU_PAD(m->side), …)` with `port_cmenu_pad(side)`.
- **D3 (recommended for two humans): a stalemate cap.** Waiting costs no energy, and `battle_can_continue` needs only one monster
  with energy, so two players who only wait never end a battle (the AI waits 1 turn in 12, so story battles end). In
  `battle_can_continue`:

  ```c
  #ifdef TARGET_PC
  if (port_battle_force_end()) { return 0; }
  #endif
  ```

  The port says when (for example after N queue rounds). The battle then ends through its own result path, decided by score.
- **D4 (optional, presentation):** a hook to skip or mirror the side-0 exp windows and jingles of phases 0x81-0x82. v1 can live without it (R9).
- **D5 (dropped):** a decision hook at phase 0x11 before `battle_ai_choose`. The online design runs both pads in per-tick lockstep
  instead, because one decision per turn desyncs (the time spent in the menu changes the next roll), so D5 is not needed
  ([multiplayer-plan.md](multiplayer-plan.md) section 2).

## 8. Online later

**What the local version leaves ready:**

- the series and rules layer;
- the team format (marshal and level, plus 3 × (monster id, level, cards): a few dozen bytes, ready to send);
- side 1 played as a human through the game's own menu;
- the round loop and result capture;
- the per-side pad routing (D1), which online replaces by "my side is local, the other side is remote".

**What it does not:**

- **Determinism:** measured in [multiplayer-plan.md](multiplayer-plan.md) section 1 (the battle is bit-identical per tick for
  the same pads; the effect modules draw only `rand()`, never `HSD_Rand`). The stat rolls of the team build come from the shared
  seed, so both PCs roll the same rosters.
- **The input transport (per-tick lockstep)** and the desync hash.
- **The guest's view:** player 2's plates are at the top and the camera is not mirrored.
- **Connection and lobby.**

The online order is in [multiplayer-plan.md](multiplayer-plan.md) section 9; this document is its shared layer and the local mode.

## 9. Rules (owner rulings, 2026-11-02)

| # | Question | Ruling |
|---|---|---|
| R1 | Roster | all monsters |
| R2 | Gods and combination results | Gods off, as an option; fusion monsters (combination results) get their own toggle |
| R3 | Levels | the host selects the levels |
| R4 | Draws in a series | replay once, then the round counts for nobody |
| R5 | Cards | up to 3 per monster, any card |
| R6 | Marshal | chosen by the player |
| R7 | Flee | allowed; it concedes the round |
| R8 | Stalemate (two players who only wait never end a battle) | a cap, configurable (D3) |
| R9 | Player 1's exp windows and jingle after each round | to be removed later (D4) and replaced by a Player 1 / Player 2 win screen; players may also set custom names shown in place of the marshal names |
| R10 | Who may change monsters between rounds | both players; loser-only as an option |
| R11 | Player 2's input (local play) | the second controller |
| R12 | Where the mode starts | a Versus tab in the settings menu |

**Order (owner, 2026-11-02): online versus comes first, not local.** One player hosts; both games check that the game build, the
disc and the mods are the same (hashes) before a match; anti-cheat is to be looked into. The online design is in
[multiplayer-plan.md](multiplayer-plan.md); the session, team-build, round and result layers below are shared by both. D1 (the
pad port per side) serves both: online, both PCs run both players' pads in lockstep, the host's as port 0 and the guest's as port 1.

## 10. Lanes (local first)

| Lane | Kind | Content | Size |
|---|---|---|---|
| L1 VSCORE | port + D1 | `port_versus.c`: the session (`g_game` snapshot and restore, back to the title on exit); team build from a record with the stats rolled once; the computer switches; the round loop from the debug-menu root behind an opaque ImGui backdrop (the dev menu is never shown); result capture; `port_battle_pad` with the controller and keyboard assignment; `--versus` test hook; self test (an AI-vs-AI best-of-3 soak) | medium |
| L2 VSMENU | port (ImGui) | the Versus tab: players and inputs, format, rules, team pick (searchable monster list, marshal, levels, cards), arena and time, the between-rounds panel, the end screen | medium-large |
| L3 VSRULES | port + D3 | elimination, endurance, handicaps, draw replay, arena rotation and loser-picks, the stalemate cap | small-medium |
| L4 VSSTYLED (optional) | port + D2 | team pick in the game's own Team Make Up per side (TEAM-EDIT path, pool marked owned), its rough edges checked | medium, some risk |
| L5 VSSAVES (optional) | port | bring a save: player 1 from slot A, player 2 from slot B into side 1's roster | small-medium |
| Online | port + D1, D3, D4 | lanes OV1-OV8 of [multiplayer-plan.md](multiplayer-plan.md) section 9 (OV1 is L1) | 4-6 lanes |

D1 goes to the decomp repository before L1 merges (the orchestrator makes it and bumps the pin). L1 can start on the port-only
fallback and switch to D1 when the pin moves.

## 11. Risks

- **Stalemates** between two humans without D3.
- **Fairness of the random stat growth** (roll once per series; copy it for mirrors).
- **The debug menu as the root:** it must stay hidden behind the versus screen. Its LOAD/SAVE rows must not be reachable: the
  port does not pass input to it while versus is open.
- **`GameData` clobbering** without the snapshot: player 1's roster and formations, side 1's ladder.
- **Team Make Up for side 1 is a developer path** (L4 only): unverified beyond the two screenshots.
- **Presentation asymmetry:**
  - the HP plates (side 0 at the bottom);
  - the exp windows, the jingle and the boss theme: `battle_start_music` picks the boss row when side 1 uses army slot 0, so
    versus could use slot 1 for the normal theme;
  - a God summoned by player 2 uses the enemy summon arena and the alternate (enemy) form `id + 0x13`.
- **Effect modules** run the same for a human side 1 as for the computer side 1 (the probe's attacks), but specials and cards
  chosen by a human side 1 were not exercised one by one.
- **The battle kind** is 0xD from the debug-menu root against 0xC from a map or challenge. Their difference, bit 0, was not found
  tested on the battle's set-up path as read; story battles use 0xC. (A correction to the parked plan: kind 0x11 is the
  debug menu's PREVIEW, scene 0, not challenge mode. Challenge battles are pushed from scene 2 and enter with 0xC.)

## Probe (not merged: kept on the local branch `parked/versus-probe`, commits e2fa847 and 9524c3e, marked "probe")

`src/port_versus_probe.c` and `src/port_versus_probe_teams.c`, with hooks in `port_mission_select.c` (`run_battle`, the
battle-over branch, `port_ms_frame`). It is active only with these environment variables on a `--start-battle` run (or with
`--debug-menu` for TEAM-EDIT):

- `PORT_VERSUS_PROBE="cpu0=-1|0|1,cpu1=-1|0|1,rounds=N,heal=0|1"`
- `PORT_VERSUS_TEAMS="M:id@lv[+card…],id@lv,id@lv[^mlv];M:…"`
- `PORT_VERSUS_TEAMEDIT=<side>`

The run script is `decomp/build/cw/worker_tools/versus/run.sh`.

| Run | Shows |
|---|---|
| `cpu0=-1,cpu1=-1` (before the fix) | the switches were 0/0 on `--start-battle`: side 0 and side 1 both take the menu |
| `cpu0=1,cpu1=1,rounds=3,heal=1` | three AI battles back to back from the debug menu; full HP every round; all decided by score |
| `cpu0=0,cpu1=0` + A every 8 frames on port 0 | side 1's monsters attack through the command menu (`acting` 0x100/0x200/0x400 in phase 0x17); round 2 with `heal=0` starts with 275/800 and a 0-HP monster |
| `PORT_VERSUS_TEAMS` mirror at level 30, cards | any level from 1 to 99; cards with full uses; the same monsters on both sides; the stat rolls differ per build |
| `PORT_VERSUS_TEAMEDIT=1` | Team Make Up opens on side 1's unit (screenshots in `<scratch>/review/files/versus/`) |
