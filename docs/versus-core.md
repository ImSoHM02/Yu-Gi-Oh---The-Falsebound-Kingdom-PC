# The versus core (lane OV1, 2026-11-02)

The shared layer of online and local versus: a session record, team build, round loop, result capture, series scoring, the
battle hooks' port side, the state hash and the console's `rand`. The design behind it is in [multiplayer-plan.md](multiplayer-plan.md)
(online) and [versus-mode.md](versus-mode.md) (the local study, rules R1-R12). There is no network and no lobby yet (OV2, OV4).

| File | Content |
|---|---|
| `src/port_versus.h` | the whole API (records, scoring, session, hooks) |
| `src/port_versus_record.c` | the session file, the validator, the toggles, series scoring, seed derivation (no game state) |
| `src/port_versus.c` | the session in the game: boot, team build, round loop, result capture, `GameData` snapshot, hooks, turn timer |
| `src/port_versus_ui.cpp` | the backdrop (ImGui background list) |
| `src/port_state_hash.c/.h` | the logic hash and both random states, for OV2's desync check |
| `src/port_game_rand.c/.h` | `rand`/`srand` of all C code: MSL's generator, always |
| `src/port_selftest_versus.c` | the `--selftest` checks and the `--selftest-versus` soak |

Hook calls outside these files: `port_loop.c` (one call, `port_vs_frame`, next to `port_ms_frame`; it can end the run),
`port_debug_menu.c` (the boot starts in scene -1 while a session is queued), `port_menu.cpp` (draws the backdrop), `pc_main.c` (the
options), `port_selftest.c` (the records test), `include/port_prelude.h` (the `rand` rename).

**Online (lane OV4, [versus-online.md](versus-online.md)):** `port_vs_restart` (a new series from READY or OVER: rematch, new
rules), `port_vs_set_round_seed` (the next round's random states from that round's commit-reveal seed), and `port_vs_forfeit` during a
battle hands the leaving player's side to the computer and makes the stalemate hook answer 1, so the battle ends before the next turn;
the round is not scored and the series is forfeited when the root is back.

## Command line

- `--versus <file>`: a local series from a session file. The boot goes straight to the debug-menu root (no title, no save loaded),
  which stays hidden behind the backdrop; rounds start on their own. Human or computer per side; a human side 1 reads pad port 1
  (the second controller, R11).
- `--versus-online <file>`: the same boot for online versus' session process. Each round waits for `port_vs_request_round()`, which the
  lobby calls (OV4, on an agreed lockstep tick with OV2). Until the lobby exists nothing calls it, so the run waits at the backdrop.
- `--selftest-versus`: the determinism soak (below). Sets `PORT_TURBO=1` and mutes; the exit status is 0 when it passed.

A session file that does not parse or validate stops the start with status 2 and the reason (with its line), as `--start-battle` does.

## Session file

Plain text, `key = value`, `#` or `;` comments, two sections for the players. Unknown keys are errors. `port_vs_session_write` writes
the canonical form (every key), which parses back to the same record, so a replay (OV5) can keep it as it is.

```
version = 1
seed = 0x01234567          # the shared seed: every stat roll and every round's random states
format = best_of 3         # single | best_of N | first_to N   (N 1..99)
levels = any               # any | fixed N | cap N  (monsters and marshal; R3)
gods = off                 # the Egyptian Gods 0xA1-0xA3 (R2)
fusions = off              # the twelve combination results (R2)
cards = 3                  # cards per monster at most, 0..3 (R5)
draw_replays = 1           # a draw is played again this often, then counts for nobody (R4)
changes = both             # both | loser | none: who may change monsters between rounds (R10)
arena = 3                  # 1..8 arenas, e.g. 3,5,7
arena_order = rotate       # rotate | random (from the seed); a replayed draw keeps its arena
time = day                 # day | evening | night
stalemate_cap = 30         # off | 1..255 queue rounds (R8)
turn_time = off            # off | 1..600 seconds for a human in the command menu, then Wait
at_end = stay              # stay (at the backdrop with the result) | title | quit
round_reset = on           # empty the battle's monster model slots before every round (below)
test_same_seed = off       # test only: every round from round 1's random states

[player.1]                 # side 0 (the host online)
name = Yugi                # up to 23 bytes (R9: shown in place of the marshal names later)
controller = human         # human | computer | remote
hide_menu = off            # on: this side's command menu is not drawn (online: the remote side)
team = 1@30; 1@30+5+7, 3@30, 4@30     # marshal@level; then three monsters id@level[+card[+card[+card]]]

[player.2]                 # side 1
name = Kaiba
controller = computer
team = 2@30; 4@30, 5@30, 6@30
```

Ids are decimal or `0x` hex. Monster ids are 16-bit, so mod monsters can be picked.

## The validator

`port_vs_team_validate(rules, team)` (OV4 runs it on the other player's team too):

- a marshal 0..0x38 at level 1..99;
- three monsters, each once (the roster is indexed by id per side), each a roster monster with a definition (retail 0..0xB0 or a mod's
  new id; the model-only ids 0xB1-0xBA are refused);
- levels 1..99 and the level rule (fixed or cap);
- the Gods toggle covers **0xA1-0xA3** (Obelisk, Slifer, Ra; their enemy forms 0xB4-0xB6 are not roster ids);
- the fusion toggle covers the **combination results** of the disc's two tables, read from main.dol: `battle_combo_pair` at
  `0x8017A6C4` (nine pairs, result in the third byte) and `battle_combo_trio` at `0x8017A6E0` (three trios, result in the fourth). On
  the retail disc they are 0x0F, 0x07, 0x09, 0x0E, 0x45, 0x87, 0x4E, 0x1C, 0x4D, 0x02, 0x30, 0xA0, the "12 combination results" of the
  handbook. **Monster 0x02 is one of them** (the trio 0x00, 0xAC, 0xAD), so a team with monster 2 needs `fusions = on`. The 7
  transformation results of `cmenu_fusion_rules` are ordinary monsters a story can give and are not covered;
- at most `cards` cards per monster; a card must exist and be carryable into a battle: not `req_level` 0 (none on the retail disc) and
  not category 3, the map-use cards (only the two `--DUMMY--` entries 0x3A and 0x3B). Any other card goes on any monster (R5); the
  monster's level requirement is not checked.

## Team build and the stat rolls

Each round builds both teams with the game's own set-up calls, the order `debug_duel_setup` uses: the side's roster reset to level 1,
its ten formations emptied, `marshal_init_level`, `roster_init_from_def` per monster, the cards at full uses (`SkillDef.max_uses`),
`formation_set`, the unlock, owned and formation bits, `army_slot_refresh(..., init 1)` (full HP and uses) and
`battle_side_set_army_slot`. Side 0 uses army slot 0, side 1 army slot 1 (`battle_start_music` plays the boss theme when side 1 fights
from slot 0).

`roster_init_from_def` grows the stats with `HSD_Rand`. Before each monster the generator is set from `(seed, monster id, level)`
(`port_vs_derive`), so a monster at a level gets the same roll in every round of the series, on either side (a mirror match is fair)
and on both PCs. The army slot's stats can still differ between the sides, because `stats_compute` adds each marshal's affinity bonus.

## The round loop

1. **Boot** (`PORT_VS_BOOTING`): the run starts in scene -1. When the root has been quiet for 60 ticks (no scene switch, fade, pause,
   save screen, event, queued or pending load) the `GameData` snapshot is taken and the session is `PORT_VS_READY`.
2. **Round start** (`port_vs_request_round`, or by itself in a local session): the reset (below), both teams, the computer switches
   (`battle_side_set_cpu(side, controller == computer)`), terrain 7 and its bonus 7 as `--start-battle` sets them, the time of day, debug
   values 3 (arena) and 7 (time), the hooks, then both random states from `(seed, round index)` (round index = rounds played, replays
   included; 0 for every round with `test_same_seed`), and `scene_request_push(3, 0)`.
3. **Battle** (`PORT_VS_BATTLE`): the game's own battle. Each tick the turn timer counts.
4. **Round end**: when scene 3 has run and the root is quiet again, the result is read: `battle_get_winner()` (2 = a draw), the two
   scores, the `fled` bits, the monsters standing (`battle_mon_is_alive`), `order_head`, the ticks from the push. How it ended: fled
   (R7: the side that fled concedes; `battle_result` already gives the other side the win), the stalemate cap, both standing (score),
   none standing (score), or a wipe-out.
5. **Scoring** (`port_vs_series_add`): a draw is replayed `draw_replays` times (not counted, same teams, same arena) and then counts
   for nobody (R4). Single is best of 1. Best of N ends when a player has more than N / 2 wins, or after N counted rounds (the leader
   wins, or it is drawn). First to N ends at N wins (and after 99 counted rounds at most). `port_vs_forfeit(player)` ends the series
   for the other player (the disconnect ruling: OV2/OV4 call it after their grace timer).
6. **End** (`PORT_VS_OVER`): `at_end` stay keeps the backdrop with the outcome; title restores `GameData`, clears the hooks and
   replaces the root with the title; quit does the same and ends the program.

While the root is up the session blocks the local pad (`port_input_set_blocked(1)` every tick, before the game reads it), so the debug
menu never moves and its LOAD/SAVE rows cannot be reached. A held button becomes a press on the battle's first tick (HSD's edge).

The backdrop is drawn on ImGui's background list whenever a session runs and the scene is not the battle: an opaque fill with the
names, the series score and one line ("Round 2 is next", the outcome). The settings menu still opens over it.

## The battle hooks (decomp DVSHOOKS, pin 4806f8f8)

Set by the first round start, cleared by `port_vs_end`, so story and challenge battles never see them:

| Hook | Port answer |
|---|---|
| `battle_pad_port_hook(side)` | `side` (0 or 1): player 1 = port 0, player 2 = port 1; online port 0 is the host's stream and port 1 the guest's |
| `battle_pad_mask_hook()` | `0x3`: the plate toggle and the START summary take both players' pads |
| `battle_force_end_hook()` | 1 once `g_battle.order_head > stalemate_cap` (`order_head` counts the queue rounds started, 0 at `battle_enter`; with cap N the battle ends by score when round N + 1 would start) |
| `battle_turn_timeout_hook(side)` | 1 when `turn_time` is set, the side is not the computer, and the acting monster of that side has been in the command menu for `turn_time * 30` ticks. The count starts on a turn's first tick in phase 5 (the command menu), runs on through the menu phases (5, 6, 7, 8, 0x13-0x16, 0x7E, so a step back from the target choice does not restart it) and goes back to 0 in any other phase: logic ticks, never wall time. The game asks the hook every tick of phase 5 for a human side; nonzero makes the monster Wait (or, when Wait is not allowed, takes the computer's choice, phase 0x10) |
| `battle_hide_menu_hook(side)` | the side's `hide_menu` flag |

Checked in a human-against-computer battle with a 2 s turn time and a cap of 3 (`hooks_show.vs`, `hooks_hide.vs` in the lane's scratch):
the human's monster waited 63 ticks after each menu opened (60 plus the Wait), the battle ended by score when the fourth queue round
would start (`order_head` 4), and with `hide_menu` on the in-app screenshots differ from the shown menu's only in the command rows' box
(the rows and the selection frame are gone, the frame drawn with alpha 0 leaves nothing). A yellow pointing hand over a monster in
phase 5 and the status icons stay visible in both: the hook guards the rows, the target markers of phases 0x13-0x16 and the
formation window, and the hand is drawn elsewhere (its draw call not identified). The play was identical (the same menu ticks in both runs).

## State hash

`port_state_hash_logic()` is FNV-1a 64 over the battle's logic, field by field, so neither host struct padding nor a pointer value
enters it (pointers count as set or not; the definitions and roster records are fixed by the ids): both `BattleSide`s (monsters with
their army-slot stats, `roster_before`, the summon, the marshal, scores, the side bits), each side's army slot (marshal stats and the
three monsters), the turn queue, the acting/target/menu/roll masks, the phase and its timers, the winner, the intro frame and the flags.
The camera and the HUD are left out (a presentation option must not trip the desync check). `port_state_hash_get(&h)` adds
`HSD_Rand`'s and `rand`'s states; `port_state_rand_set(hsd, crand)` sets both.

## `rand()` is MSL's generator

All C code's `rand`/`srand` go to `src/port_game_rand.c`, the console's own generator (`next * 1103515245 + 12345`, `(next >> 16) & 0x7FFF`,
state 1 at start), with no switch. **For players:** the effects' randomness (sparks, particle spreads, flicker in the effect
modules, the map's sparks) now follows the console's stream instead of the host C library's (on Windows the CRT's per-thread generator,
on Linux glibc's). The battle's logic is unaffected (it draws `HSD_Rand`; measured in multiplayer-plan.md section 1); effects look as
random as before, now the same as on the console and the same on Windows and Linux.

## The per-round reset

`battle_setup_models` loads a monster's model only when its slot holds another one (`id != model_get_id(ms)`). After round 1 the six
slots still hold the same models with their fade-in finished, so round 2's intro wait (`battle_update`, `fl.wait_load`: every living
monster at alpha 0x80) ends early and the random stream shifts. Before every round after the first, the session empties the six slots
the last round used (`g_battle.side[s].model_slot[]`, read at the round end) with the game's own call for an unused slot,
`model_empty(slot, MODEL_ID_NONE)`, as `battle_setup_models` does for a missing monster. Every round then loads and fades in its
monsters as the first did. Result: see the soak below.

## Self tests

`--selftest` runs `port_selftest_versus_records`: the session file (parse, every rule read back, write and parse back to the same bytes,
error lines), the validator (marshal, duplicates, levels, model-only and undefined ids, the Gods and fusion toggles, the twelve
combination results, the card limit, map-use cards, fixed and capped levels, a missing arena), the scoring (single, best of 3, the draw
replay and the draw for nobody, first to 2, loser-only changes, forfeit, the arena rotation), the seed derivation, the team build on the
live `GameData` (ids, levels, cards with uses, full HP, the same roll on both sides, the same roll again, another seed another roll; put
back afterwards) and the generators (MSL's 16838, 5758 from seed 1; the hash is stable).

`--selftest-versus` (the soak): an AI-against-AI best of 3, marshal 1 with monsters 1, 2, 3 against marshal 2 with 4, 5, 6, all at level
30, arena 3, by day, seed `0x01234567`, `test_same_seed = on`, unpaced. It records the logic hash every tick of every round and checks
that round 2 repeats round 1 tick for tick, with the same result, and that round 1's hash at ticks 300, 1000, 2000 and 3000 and its
length are the stored values in `port_selftest_versus.c` (retail disc, no mods). When a deliberate behaviour change (a decomp fix, a
port change to battle code) changes them, the soak prints the new values to store.
