# Online versus: the session, the lobby and the Versus tab (lane OV4, 2026-11-02)

The online part of the Versus tab (owner ruling R12, "use the settings menu for connecting"), built on the versus core
([versus-core.md](versus-core.md), OV1), the network layer ([netcore.md](netcore.md), OV2) and the game check (manifest,
[multiplayer-plan.md](multiplayer-plan.md) section 4, OV3). The design is multiplayer-plan.md section 7; the owner's answers 2-8 of its
section 11 are what this follows.

| File | Content |
|---|---|
| `src/port_vs_online.c/.h` | the session process, the lobby's state, the session messages, commit-reveal, round starts, results, the locks, `--vs-auto` |
| `src/port_menu_versus.cpp` | the Versus tab and the overlays over the game ("Waiting for", "is choosing", "You are the top side") |
| `src/port_relaunch.c/.h` | starting the program again (into the session process, or back to the normal game from a battle) |
| `src/port_net.c/.h` (OV2's, extended) | protocol 2: session messages, the round-start hold, this PC's addresses |
| `src/port_versus.c/.h` (OV1's, extended) | `port_vs_restart`, `port_vs_set_round_seed`, a forfeit during a battle |
| `tools/vs_online_test.py` | the two-program tests on 127.0.0.1 |

Other changes: `port_loop.c` (the lobby's frame and tick calls, the test stall, the stall path's frames, fast forward held off),
`sdk_vi.c` (`PORT_TURBO` held off), `port_cardjump.c` (no card jumps in lockstep or in a session), `port_menu.cpp` (the tab, the menu
bar entry, `port_menu_open_tab`, the `versus=start` script op), `pc_main.c` (options, settings, the restart at the end).

## The session process

The normal game's Versus tab has the name, the input delay and **Start online versus**. That restarts the program with the same
arguments plus `--versus-lobby` (`port_relaunch`: the new process is started at the very end of `main`, after this one has written its
settings and closed its window and audio). The session process boots like OV1's `--versus-online`: straight to the debug-menu root behind
the versus backdrop, no title, no save loaded, with a placeholder session that the lobby replaces before the first round
(`port_vs_restart`). The cheats are locked for the whole process (OV3's `port_cheats_lock`, "off in online versus"), and the game check
(this PC's manifest) is built in the background from the start.

Both PCs then share their whole history: the boot, and from the first round on every tick in lockstep (OV2), the rounds in the same
order. Between rounds the lockstep keeps running at the root (the pads are blocked there), so the next round starts on both PCs from
the same state. A second connection in the same process would not share that history, so once the lockstep has run, the only ways out
are the title (Leave) or a new process.

**Leaving** (Leave, Back to the game, the end screen's Leave) says goodbye to the other player, puts `GameData` back (OV1's
snapshot), removes the hooks and replaces the root with the title: the normal game, in the same process. From the middle of a battle
(the session ended there) the program starts again without `--versus-lobby` instead. Nothing on any path loads or writes a save.

## The flow (multiplayer-plan.md section 7)

| Screen (phase) | Host | Guest |
|---|---|---|
| Host / Join (`start`) | name, input delay, port (default 7777), **Start hosting**: binds all interfaces (the Windows firewall asks once) | name, input delay, address, join code, **Connect** |
| `hosting` / `joining` | this PC's IPv4 addresses with the port and the join code (`KQ7M-XR2D`), "Waiting for a guest..." | "Connecting...", "Checking the join code..." |
| `check` | both games' checks are exchanged right after the handshake; "Comparing the two games" | the same |
| `mismatch` | OV3's panel (`port_menu_versus_check_draw`); Back returns to Host / Join; nothing goes further | the same |
| `rules` | edits R1-R12 (series, levels, Gods, fusions, cards, changes between rounds, draw replays, time, stalemate cap, turn time, arena order and up to 8 arenas); **Offer these rules**, then "Waiting for <name> to accept" | the rules read-only; **Accept** or **Leave** |
| `pick` | marshal and level, three monsters with levels and up to `cards` cards (lists under the rules: the Gods and fusion toggles); **Lock in**; "<name>: locked in / choosing..." | the same |
| `starting` | the seed's commit-reveal, the round start agreed | the same |
| `battle` | the game's battle; the menu closes itself | the same, with the "You are the top side" banner for 5 s |
| `pick` again | "Round 2, best of 3. Alice 0 - 1 Bob", the last round's line; the panel for whoever R10 lets change, else "Your team stays" | the same |
| `end` | "Bob wins 2-0", one line per round (winner, scores, how, "played again"); **Rematch**, **Change rules**, **Leave** | **Rematch**, **Leave** |
| `closed` | why it ended; Back to Host / Join (before any lockstep) or Back to the game | the same |

The tab opens by itself on every lobby screen (`port_menu_open_tab("versus")`). [Save replay] is OV5's; the game's own exp windows
after a round are OV6's and still show. The UPnP checkbox and its status line have marked places on the Host panel and the hosting
screen (`/* OV4U: ... */` in `port_menu_versus.cpp`).

## Messages

OV2's protocol goes to **version 2**: a new sealed message `0x29 SESSION` carries a piece of a session message (`more` byte, then up to
254 bytes); the pieces of one message are put together and handed whole to `PortNetCallbacks.on_session`
(`port_net_session_send`, up to 4 MB). They travel on the reliable channel in order with everything else, from the end of the
handshake on (MEASURING, READY, LOCKSTEP). Byte 0 of a session message is its type; "stage" is a u16 that both PCs count the same way
(1 for the first picks, one more for every round of picks after it: between rounds, a rematch, new rules). Integers are little-endian.

| Type | Sender | Content |
|---|---|---|
| `0x01` MANIFEST | both, once | the game check, `port_manifest_serialize` compact form (about 2 KB) |
| `0x02` RULES | host | revision (u32), the rules (24 bytes: the `PortVsRules` fields in order, the two u16 at the end) |
| `0x03` ACCEPT | guest | the revision it accepts (an edit after the offer makes it stale) |
| `0x04` LEAVE | either | why (0 left, 1 game check, 2 set-up, 3 a broken rule, 4 an unexpected message), a sentence |
| `0x05` TEAM_COMMIT | either | stage, SHA-256(team record ‖ nonce) |
| `0x06` TEAM_REVEAL | either | stage, the team record (21 bytes: marshal, its level, 3 x (id u16, level, 3 cards), the computer flag), the nonce (32) |
| `0x07` SEED_COMMIT | both | stage, SHA-256(nonce) |
| `0x08` SEED_REVEAL | both | stage, the nonce |
| `0x09` READY | guest | stage: the stage is applied to the versus core and its root is quiet |
| `0x0A` ROUND | host | stage, the lockstep tick the round starts on |
| `0x0B` ROUND_ACK | guest | stage, the tick, 1 = it starts there too, 0 = too late |
| `0x0C` RESULT | both | round, winner, how, both scores (u32), the state hash at the round's end (u64) |
| `0x0D` REMATCH | either | wants a rematch with the same rules |
| `0x0E` NEW_RULES | host | back to the rules screen |

**Commit-reveal (multiplayer-plan.md section 5).** A player's Lock in sends the commitment; the reveal follows only once the other
side's commitment is here (or the other side does not pick in this stage). A reveal that comes before this side has committed, one that
does not hash to its commitment, or a team that `port_vs_team_validate` refuses under the agreed rules ends the session with the
reason. The seed works the same way, automatically, after the teams: the stage's seed is the first four bytes of SHA-256(host nonce ‖
guest nonce), little-endian (`port_vso_seed`). The first stage of a series sets the session seed (OV1: the stat rolls and round 1's
random states); every later stage's seed sets only that round's random states (`port_vs_set_round_seed`), so nobody knows a round's
rolls before both have committed to their teams for it.

**Round start.** Round 1 starts with the lockstep: once the guest is READY and the round trip is measured (OV2's READY state), the host
calls `port_net_lockstep_start`, and both PCs call `port_vs_request_round` before lockstep tick 0 (`port_vso_tick`, right before
`port_vs_frame` in the loop). A later round: the lockstep is running, so the host proposes tick T = now + 2 x delay + 12 and **holds**
it (`port_net_lockstep_hold`: the host does not run T until the answer is here, a held tick waits like a missing input); the guest
agrees when its next tick is not past T (it can be at most the delay ahead of the host) and both start the round on T; "too late" makes
the host release and propose again. The guest never has to guess, and the host never runs T without knowing.

**Results.** At every round's end (OV1's observer) both send RESULT with OV1's state hash (`port_state_hash_get`) of that tick; a
difference ends the session ("the two games disagree on the result of round N"). The lockstep's own check every 30 ticks now uses
`port_state_hash` too (the battle's logic, both random states and the scene: `port_net_set_hash_fn`).

## During a battle

- **Waiting for <name>...**: while a lockstep wait is longer than OV2's notice time (500 ms) the loop's stall path shows a frame about
  30 times a second: Aurora's frame with only the menu's overlays (no game code runs, so this PC's state does not move), over the picture
  Aurora still has (the last tick's: checked in the stall test's screenshot). After OV2's stall timeout (30 s) the line adds "<name> is
  not responding".
- **Disconnect**: OV2's timeout is the grace timer (10 s; `timeout =` in the test hooks). Then (owner answer 5) the series is forfeited
  by the player who went away; leaving does the same. During a battle `port_vs_forfeit` hands the gone player's side to the computer
  (`battle_side_set_cpu`, read every turn and in the command menu) and the stalemate hook answers 1, so the battle ends through its own
  result path before the next turn (`battle_queue_next` asks `battle_can_continue` first); the round is not scored, the end screen says
  "<name> left: you win the series".
- **The other side's menu** (owner answer 3): OV1's `hide_menu` is set for the remote player on each PC (draw only: the decomp's hook
  guards the rows, target markers and formation window, their state still updates; the two PCs' records differ only there), and
  "<name> is choosing..." is drawn while that side's command menu phases run.
- **Turn timer** (owner answer 4): the host's `turn_time`, OV1's hook (logic ticks, the same on both PCs).
- **Banner**: the guest sees "You are the top side" for the battle intro's first 5 seconds (section 6, version 1).

## Locks for the session

- Cheats: locked from the start of the session process (the menu's switch is greyed out, "off in online versus").
- Fast forward: `port_ff_tick_begin` is blocked for the whole session (before the lockstep too).
- `PORT_TURBO`: held off for the session (`port_vso_locks_pacing`); the test hooks may keep it (`turbo = 1`), which the lockstep
  handles (OV2's unpaced tests).
- `input.card_jumps`: off while any lockstep runs and in a session process.

## Settings

`versus.name` (up to 23 bytes, "Player" when empty), `versus.port` (7777), `versus.delay` (0 = Auto, 1-8 ticks; OV2's
`PortNetConfig.delay`), `versus.address` (the last address joined).

## Test hooks

`--vs-auto <file>` (implies `--versus-lobby`) plays one side by itself with the same calls as the tab's buttons. It always binds
127.0.0.1 (never the all-interfaces Host path). Keys (`key = value`):

| Key | |
|---|---|
| `role` | `host` or `join` |
| `port`, `address`, `code`, `name` | the connection (default port 47821, address `127.0.0.1:<port>`, code `TESTCODE`) |
| `session` | a versus session file (versus-core.md): the host's rules, and this side's team (its player's) |
| `computer` | 1: this side's monsters are played by the computer (the flag travels in the team record) |
| `change_after`, `change_team` | after round N this side locks in another team |
| `leave` | `rules`: the guest leaves at the rules screen; `pick`: at the picks |
| `rematch` | rematches to ask for at the end |
| `stall_tick`, `stall_ms` | this side stops the whole program for that long at that lockstep tick |
| `timeout` | the disconnect timeout in ms (the grace) |
| `turbo` | 1: `PORT_TURBO` stays on |
| `shots` | a folder: an in-app screenshot (`port_screenshot_png`) of every new screen and of the overlays |
| `expect_closed` | 1: ending in `closed` is the expected end (exit status 0 instead of 3) |
| `seeds` | hex, comma-separated: stage N's agreed seed is replaced by the Nth (both sides need the same list; the commitments are still checked). Replays a logged run: its `[vso] stage N: the seed is X` lines. Test only |

The run ends after the end screen (Leave), a closed session or a mismatch; the exit status is 0 for the expected end. `--menu-script
"N:versus=start"` presses the normal game's Start online versus.

`python tools/vs_online_test.py --exe <build>/yugioh_fk.exe --disc <image> --work <scratch> [--shots <dir>] [--paced] [--rematch N]
[--seeds X,Y,...] [--timeout S] CASE...` (cases `series`, `mismatch`, `leave_rules`, `disconnect`, `stall`, `turn_timer`, or `all`) starts
the host, waits until it listens, starts the guest, and checks both logs. Windows on monitor 2 (2080,100 and 2500,300), no focus, muted,
every folder under `--work` (card, cache, `PORT_USER_DIR`, settings, mods). It stops only the programs it started. `--seeds` passes
the `seeds` test hook to both sides. A side still running after `--timeout` seconds (default 1500) is stopped with where it was ("stopped
(round 2, 2080 ticks in: phase 1A, ...)", from the battle-state lines). The `[port] frame N` lines count frames from the program's boot,
not from the round: they are not a battle's length.

## Results (2026-11-02, Windows, both programs on one PC, unpaced unless said)

| Case | Run | Result |
|---|---|---|
| `--selftest` | the whole self test | 2,320 PASS, 0 FAIL; new: 6 network checks (a 5,000-byte session message whole, order, both directions; the hold stops the host at its tick, the guest at most the delay past it, the release lets both on) and 10 lobby checks (the rules and team wire formats, out-of-range rules refused, the commitment is SHA-256(record ‖ nonce) and a changed team fails it, the seed depends on both nonces in order, the pick lists follow the Gods and fusion toggles: 162 monsters, 177 with both, 57 marshals, 59 cards) |
| `--selftest-versus` | OV1's soak | 9 / 9 |
| `series` with `--rematch 1` and `--shots` | best of 3, cap 40, 2 cards, arenas 3 and 5 in turn, evening, cap 6; both sides computer; the host changes its team after round 1; then a rematch | 156 s. Both: rules offered and accepted, picks locked and revealed, round 1 on lockstep tick 0, round 2 on the host's proposed tick (5588, proposed at 5572, the guest agreed), the end screen, the rematch (stage 3, a new series), rounds on proposed ticks 14313 and later. 5 round results compared equal on both (state hashes 1D987AE721DB251F, 9588F5336B9CEA08, C20FFE15758AA7A7, 42CE5C505D08946C, 9A8529EF77E565F7), the same series line on both ("player 1 wins; 2-1"), **1,162 hash checks equal over 34,870 ticks** on each |
| `mismatch` | a throwaway mod only in the guest's mods folder | both reach OV3's panel ("Mod "Throwaway" is enabled only on Bob's side"), no rules are offered, both end at their Back |
| `leave_rules` | the guest leaves at the rules screen | the guest leaves (exit 0), the host ends in `closed` with "Bob left the game", no lockstep ran |
| `disconnect` | the guest's process is killed 8 s into round 1, grace 4 s | the host waits ("Waiting for Bob..." over the last picture), the connection is lost after the grace, "Bob lost the connection: you win the series", the battle ends before the next turn, the series is a forfeit (player 2), the end screen; 10-11 s from the kill to the host's end |
| `stall` | the guest stops its program for 4 s at lockstep tick 400 of a single round | the host waits 4.1-4.4 s in all (48-68 waits), shows "Waiting for Bob..." over the last picture, both go on; the round's result and hash equal on both; 185-218 hash checks equal |
| `turn_timer` | both sides human (nobody presses anything), turn time 2 s, cap 2, one draw replay | 24 turn timeouts in the host's log (each monster waits after 2 s), round 1 a 0-0 draw played again, round 2 a 0-0 draw that counts for nobody: "drawn; 0-0, 1 for nobody, 2 rounds played" on both; "<name> is choosing..." on each side over the other's hidden menu; 133-136 hash checks equal |
| Start online versus (`--menu-script 300:versus=start`) | the normal game | the program ends and starts again (the new process's command line ends in `--versus-lobby`); its Host / Join panel at frame 700 |
| Back to the game (`--versus-lobby --menu-script 900:versus=back`) | a session process | "session ended: on to the title", the title's movie; no file in the memory card folder |

No test run wrote a file to its memory card folder. **The "long battle" was a run stopped early (lane VSHANG, 2026-11-02):** in one
`series` run (arenas 3 and 5, both computers, Dragon Treasure on the host's changed team, stalemate cap 6) round 2 seemed not to end.
It had not hung: both programs were stopped (exit status 0xFFFFFFFF on both, 82 s into the case) about 5,400 ticks into
round 2, which takes 6,957 ticks to end by itself. The "about 25,000 ticks" was the guest's last `[port] frame 25020` line, which counts
frames from the boot (the guest's round 2 started at its frame ~19,600, the host's at ~31,300; the host's log ends at frame 36,660).
Replayed with that run's seeds (`--seeds 4AE01DC3,2A1E0882`, from its `[vso] stage N: the seed is X` lines), with screenshots as there:
round 1 gave the same result and state hash as the logged run (4528-6022, `B8E47EB1EF390AED`), and round 2 ended normally after 6,957
ticks (6 queue rounds, no monster able to act, 7501-5114, both standing 2-1) in three online replays (with and without screenshots,
round 2 proposed on ticks 6431, 6960 and 6958; the logged run's was 6923) and in a local `--versus` session of a scratch build with
the same seeds, team change and arena (0 to 512 root ticks between the rounds: the same 6,957 ticks). Dragon Treasure's turns (phase 0x60, `battle_run_buff` waiting for module z261, which ends by its frame 300 at the latest)
come and go within the round. The battle-state lines of a replay show the round moving through queue rounds 1 to 6 as usual. Nothing in
the port or the game was wrong; `tools/vs_online_test.py` now says where a side was when it stops one (above).

## Not done here

- Two real PCs, real hosting through a router (all-interfaces bind, the firewall prompt, port forwarding), a VPN: not tried (tests are
  127.0.0.1 only).
- Linux: not built in this lane (`port_net_local_addresses` and `port_relaunch` have their POSIX paths).
- UPnP (OV4U; marked places on the Host panel), replays and [Save replay] (OV5), the win screen with names in place of the exp windows
  and the mirrored guest view (OV6).
- "<name> is not responding" has no [Keep waiting] / [Claim the win] buttons: a dead connection ends after the grace timer by itself; a
  live one that never sends (a hung program) waits until its player leaves.
- A disconnect while the gone player's side is in a command sub-menu (cards, target choice) may leave that side waiting there: the
  computer takes over only from the command menu (phase 5) and the next turn. The program's Leave (the Versus tab, then a fresh start)
  is the way out then. Not seen in the tests (the disconnect test's sides are computers).
- The rules screen picks arenas by number (no names or previews).
- The guest's camera and plates are not mirrored (owner answer 8, OV6).
