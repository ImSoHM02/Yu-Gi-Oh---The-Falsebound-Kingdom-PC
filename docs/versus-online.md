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
| `tools/checks/vs_online_test.py` | the two-program tests on 127.0.0.1 |
| `tools/checks/upnp_mock.py` | a mock UPnP router on 127.0.0.1 (OV4U's; the `upnp` test case starts it) |

Lane OV4W (2026-11-02) added the Host panel's **Try UPnP** (OV4U's `port_upnp.c`), **[Keep waiting] / [Claim the win]** on the stall
frame, the guest's own pad after a forfeit (`port_vs_set_local_side`), and the test hooks and cases for them.

Lane OV4X (2026-11-02) answers the decomp's `battle_cpu_menu_back_hook` (DVSBACK) for a side whose player went inside a command
sub-menu, makes the forfeit's end screen and backdrop say why the player went, adds the test hooks `presses`, `stall_tick =
SIDE:PHASE` and `leave = battle` with the cases `forfeit_submenu`, `guest_pad` and `leave_battle`, and ships `online-connect.md` in
the release folder (`tools/package.py`).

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

Every lobby screen opens the Versus tab by itself (`port_menu_open_tab`), and a tab opened that way takes the keyboard and gamepad
navigation (SMALLFIX, 2026-11-03): the frame goes on the screen's main button (`take_open_focus` in `port_menu.cpp`, as a click on it
does, with the frame shown), so Enter, Space or A presses it at once: Start hosting or Connect, Cancel, Offer these rules or Accept,
Lock in, Rematch (Leave when there is no rematch, as after a forfeit), Back to Host / Join or Back to the game on the closed screen,
Back on the game check. A screen without one (the guest waiting for the rules) gets its first item. Tabs the player opens (a click,
F1) keep the navigation where it was.

**Leaving** (Leave, Back to the game, the end screen's Leave) says goodbye to the other player, puts `GameData` back (OV1's
snapshot), removes the hooks and replaces the root with the title: the normal game, in the same process. From the middle of a battle
(the session ended there) the program starts again without `--versus-lobby` instead. Nothing on any path loads or writes a save.

## The flow (multiplayer-plan.md section 7)

| Screen (phase) | Host | Guest |
|---|---|---|
| Host / Join (`start`) | name, input delay, port (default 7777), **Try UPnP** (off by default), **Start hosting**: binds all interfaces (the Windows firewall asks once) | name, input delay, address, join code, **Connect** |
| `hosting` / `joining` | this PC's IPv4 addresses with the port and the join code (`KQ7M-XR2D`), "Waiting for a guest..."; with Try UPnP the router's answer (below) | "Connecting...", "Checking the join code..." |
| `check` | both games' checks are exchanged right after the handshake; "Comparing the two games" | the same |
| `mismatch` | OV3's panel (`port_menu_versus_check_draw`); Back returns to Host / Join; nothing goes further | the same |
| `rules` | edits R1-R12 (series, levels, Gods, fusions, cards, changes between rounds, draw replays, time, stalemate cap, turn time, arena order and up to 8 arenas); **Offer these rules**, then "Waiting for <name> to accept" | the rules read-only; **Accept** or **Leave** |
| `pick` | marshal and level, three monsters with levels and up to `cards` cards (lists under the rules: the Gods and fusion toggles); **Lock in**; "<name>: locked in / choosing..." | the same |
| `starting` | the seed's commit-reveal, the round start agreed | the same |
| `battle` | the game's battle; the menu closes itself | the same, with the "You are the top side" banner for 5 s |
| `pick` again | "Round 2, best of 3. Alice 0 - 1 Bob", the last round's line; the panel for whoever R10 lets change, else "Your team stays" | the same |
| `end` | "Bob wins 2-0", one line per round (winner, scores, how, "played again"); **Rematch**, **Change rules**, **Leave** | **Rematch**, **Leave** |
| `closed` | why it ended; Back to Host / Join (before any lockstep) or Back to the game | the same |

The tab opens by itself on every lobby screen (`port_menu_open_tab("versus")`); after a round it waits until the win screen has gone
(OV6, "The view" below). [Save replay] (OV5) is on the end and closed screens ("Replays" below).

**Try UPnP** (OV4W; the module is OV4U's, [upnp.md](upnp.md); player help [online-connect.md](online-connect.md)). A checkbox on the Host
panel, kept in `versus.upnp`, off by default (a VPN or a forwarding made by hand needs nothing from the router). Start hosting with
the box ticked calls `port_upnp_start(port, NULL)` with the port `port_net_host` listens on (`port_vso_host`, so the test hooks take
the same path); the lobby polls it every pass and the hosting screen shows the answer under the addresses:

- SEARCHING: "UPnP: asking the router to forward UDP port 7777..." (greyed);
- MAPPED: the router's internet address and the port come first ("Your address: 203.0.113.7:7777 (internet)"), this PC's own
  addresses after them ("On your network: ..."), and "UPnP: the router forwards UDP port 7777 to this PC until you stop hosting."
  (a router that refused leases: "a permanent forwarding: it is removed when you stop hosting"; one that did not say its address:
  "search "what is my IP"");
- FAILED: "UPnP did not work: <the module's sentence> Hosting goes on; online-connect.md has the other ways (forwarding the port by
  hand, a VPN)." in orange; hosting itself goes on.

`port_upnp_stop` runs whenever hosting ends: Cancel, a mismatch's Back (both through `port_vso_cancel`), a closed session, a lost
connection, Claim the win, Leave and Back to the game; at exit OV4U's `atexit` waits for the removal. Under the test hooks the module's
SSDP discovery is always forbidden (`port_upnp_forbid_discovery(1)`): a test reaches only the router of `PORT_UPNP_IGD_URL`.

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
| `0x04` LEAVE | either | why (0 left, 1 game check, 2 set-up, 3 a broken rule, 4 an unexpected message, 5 claimed the win: the receiver did not answer for the stall timeout), a sentence |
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

Reason 5 (OV4W) is a new value in the same format, so the protocol stays version 2; a program that does not know it takes it as a
plain leave.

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
`port_state_hash` too (the battle's logic, both random states and the scene: `port_net_set_hash_fn`). A rematch's new series
numbers its rounds from 1 again, so its first stage clears the last series' compare counters (SMALLFIX): before, the other side's
result for round N of the new series, arriving before this side's own, was compared with this side's round N of the old series
and closed the session as out of step (seen after a single-round series, where N is 1 on both).

## During a battle

- **Waiting for <name>...**: while a lockstep wait is longer than OV2's notice time (500 ms) the loop's stall path shows a frame about
  30 times a second: Aurora's frame with only the menu's overlays (no game code runs, so this PC's state does not move), over the picture
  Aurora still has (the last tick's: checked in the stall test's screenshot). After the stall timeout (30 s, `PORT_VSO_STALL_TIMEOUT_MS`;
  the lobby sets OV2's `stall_timeout_ms` to it) the line becomes "<name> is not responding (31 s)" with two buttons under it.
- **[Keep waiting] / [Claim the win]** (owner answer 2026-11-02, "yes"; lane OV4W). Offered while a series is being played (a battle,
  or the lockstep at the root between rounds: the picks, the round start), not at the end screen. A small ImGui window under the notice,
  focused when it appears, Keep waiting the default; it is drawn by the stall path's frames, which run Aurora and the menu only (no game
  code), so the mouse, the keyboard (arrows, Space) and the gamepad's navigation (D-pad, A) reach it as they reach the menu; after a
  press the pads and the mouse stay blocked for 0.5 s, so a held button does not reach the battle when it goes on.
  - **Keep waiting** hides the buttons until the wait is another full stall timeout longer (they come back at 60 s, 90 s, ...); the wait
    itself never ends by this side's choice. When the other side answers the round goes on as after any wait.
  - **Claim the win** ends the session as a forfeit by the silent player, the same way as a disconnect after the grace timer: LEAVE
    reason 5, the connection closed (OV2's goodbye), and during a battle `port_vs_forfeit` hands the silent side to the computer so the
    battle ends through its own result path before the next turn; between rounds the series is forfeited at once. The end screen says
    "<name> was not responding: you win the series." under the heading "<winner> wins: <name> was not responding" (OV4X).
  - **The silent program, if it comes back** (it was minimised or stopped and its connection stayed up, so the LEAVE reaches it), runs
    up to the tick the claimer stopped at (OV2's goodbye carries it) and ends in the closed screen: "<name> claimed the win: this game
    stopped responding for over 30 s." During a battle its only way out is Back to the game, which starts the program again into the
    normal game (owner answer 2026-11-02: leaving during a battle restarts; kept).
  - **Both claim at once** (each waited for the other: both programs stalled, each pressed Claim): each sends its LEAVE and closes its
    connection before the other's LEAVE is read, so each PC ends with its own win ("<name> was not responding: you win the series").
    Neither can tell which press was first; the records of the two PCs disagree on the winner, and nothing is saved in a session.
- **A frozen program** (no events and no network for longer than the grace timer: a hang, a debugger) is not a silent one: the other
  side's connection times out first (10 s, before the 30 s stall timeout) and wins by the disconnect rule below. When the frozen program
  runs again it finds its connection lost; the lobby sees that it did not run itself for longer than the grace timer and says "This game
  stopped responding for 12 s and lost the connection to <name>: <name> wins the series." instead of giving itself the win too.
- **Disconnect**: OV2's timeout is the grace timer (10 s; `timeout =` in the test hooks). Then (owner answer 5) the series is forfeited
  by the player who went away; leaving does the same. During a battle `port_vs_forfeit` hands the gone player's side to the computer
  (`battle_side_set_cpu`, read every turn and in the command menu) and the stalemate hook answers 1, so the battle ends through its own
  result path before the next turn (`battle_queue_next` asks `battle_can_continue` first); the round is not scored, the end screen says
  "<name> lost the connection: you win the series" (a Leave: "<name> left: ...").
  **When the battle ends** (OV4X, from the logs of the new cases and `battle_update`): `battle_update` calls `battle_queue_next` on
  every tick, and with the forfeit's force-end it returns 0, so the battle ends (phase 0x7F, then the result windows 0x80-0x83) on the
  first tick its phase is 2 to 5: at once when the forfeit lands while a turn waits in the command menu, after the attack when it
  lands during one (0x17 ... 0x1B, then 2, then 0x80), and as soon as a sub-menu has gone back to 4 or 5. The computer never takes the
  gone side's turn (phase 0x10 is not reached).
  **A forfeit while a computer side decides** (fixed in OV6): `battle_update` takes `acting` from `battle_queue_next` on every tick,
  so the force-end made it 0 at once, and phase 0x12 (the computer's command banner) waits until `banner_fade` reaches 0x80, which
  rises only while `acting` is set: the battle stayed in 0x12 for ever (OV6's `disconnect` run, both sides computers, the guest
  killed in its own 0x12; the host never ended). The forfeit's force-end now waits while the phase is 0x10-0x12 (a few ticks) and
  then ends the battle as during any action.
- **The forfeit's wording** (OV4X, owner's brief 2026-11-02): the end screen's heading and the backdrop's line say why the player went
  (`port_vs_forfeit_why`, `PortVsGone`): a claim "Alice wins: Bob was not responding", a lost connection "Alice wins: Bob lost the connection", a real
  Leave "Alice wins: Bob left". Since RESTYLE the end screen's heading and the backdrop say the same verdict, built in one place
  (`port_vs_forfeit_verdict`; the backdrop shows it alone, without a score; before, the backdrop turned it round: "Bob gave up: Alice
  wins"). The versus core logs the pair (`[versus] forfeit wording: heading "...", backdrop "..."`).
- **A gone side inside a sub-menu** (OV4X, the decomp's `battle_cpu_menu_back_hook`, DVSBACK): `port_vs_forfeit` hands the side to the
  computer (`battle_side_set_cpu`), but the sub-menus never read that flag; they wait for the side's pad. The decomp now asks the hook
  each tick a computer side is in `battle_turn_step`, and the versus core (`port_vs_battle_cpu_menu_back`, installed and removed with
  the other versus hooks, so the normal game never has it) answers 1 only for the side whose forfeit is pending (`forfeit_pending`:
  Leave, a lost connection, a claim) and only in the phases 8 (the card list), 0x13-0x16 (the target choice), 0x7D (the information
  window) and 0x7E (its detail page); never in 5, where B is Wait. That tick's buttons read as B, which each sub-menu's own handler
  takes one step back (8 to 5; 0x16 to `after_phase`, 4 or 0xD then 8; 0x7E to 0x7D to 5): at most three B frames. 0x7D and 0x7E read
  their buttons only while no window is moving, so the hook may answer on more ticks than steps are taken. The battle then ends as
  above. The core logs the gone side's phases (`[versus] round N: side S (handed to the computer) in phase 7E: the frame reads as B`)
  and the count (`round N ended after player P left (lost the connection; the menu-back hook answered B on 2 frames)`).
- **The pads after a forfeit** (OV4W): once the lockstep has ended the game reads this PC's own pads again. Before OV4W the battle still
  read side 1 from port 1, so on the guest's PC its own player (local port 0) could no longer command its monster: a turn of theirs in
  progress at the forfeit waited for ever and the battle never reached "the next turn". Now the versus core knows the local side
  (`port_vs_set_local_side`, set by the lobby) and, on the guest's PC after the lockstep, reads side 1 from port 0 and the gone host's
  side from port 1 (no controller, or a second local one). The host's PC needs no change (side 0 is port 0 in both cases). Tested by
  OV4X's `guest_pad` case: the host goes while the guest's human side chooses its target (phase 0x16); the guest's own pad then
  confirms the attack, which runs, and the battle ends. (A turn waiting in the command menu itself needs no press: the battle ends on
  the next tick, see "When the battle ends" below. What needs the guest's pad is a sub-menu it was in.)
- **The other side's menu** (owner answer 3): OV1's `hide_menu` is set for the remote player on each PC (draw only: the decomp's hook
  guards the rows, target markers and formation window, their state still updates; the two PCs' records differ only there), and
  "<name> is choosing..." is drawn while that side's command menu phases run.
- **Turn timer** (owner answer 4): the host's `turn_time`, OV1's hook (logic ticks, the same on both PCs).
- **Banner**: the guest sees "You are the top side" for the battle intro's first 5 seconds (section 6, version 1).

## The view (lane OV6, 2026-11-03)

How a match looks to each player: presentation only. Nothing here writes game state or changes a tick the game sees, so the lockstep
and the state hashes are the same with any of it on or off (tested: the `view` case below). Files: `src/port_vs_view.c/.h` (state,
settings, the turned view, the pad swap), `src/port_vs_view_ui.cpp` (the win screen, the tab's View section); small hooks in
`port_versus.c` (the DVSVIEW answers, `port_vs_round_preview`), `port_vs_online.c` (the tab waits for the win screen),
`port_net_game.c` (the pad swap), `port_shadow_gx.c` (the shadow lookup) and `include/port_gx3d.h` (the matrices and lights).

**The decomp's DVSVIEW hooks** (decomp 3575c796, `battle.h`; set with the other versus hooks, `port_versus.c` `install_hooks`):

| Hook | Port answer |
|---|---|
| `battle_skip_results_hook()` (D4) | 1 in every online versus battle (`port_vs_battle_skip_results`: a session process's battle), the same on both PCs and constant for the battle: phase 0x81 goes to 0x83 once the WIN/LOSE/DRAW popups end; no side-0 jingle, experience windows or level-ups. What the skip keeps (the winner, `phase_scratch`, the scores, the music fade, the army-slot experience, the 0x7F affinity drift) and drops (the save records' experience and level-ups with their `HSD_Rand` draws, the hand's result animation) follows from the result phases in handbook section 3.6, "How a battle ends"; the pointing hand is also hidden from phase 0x7F on. Local `--versus` sessions keep the game's windows (the determinism soak's recorded hashes stay valid) |
| `battle_view_side_hook()` (D7) | `port_vs_view_side()`: 1 on the guest with **Show my side at the bottom** on, else 0; set once per tick (the hook is asked many times per draw). Draw only: the two PCs answer differently. Nonzero swaps the two sides' places in every by-side HUD piece (plates, status strip, banner, START summary columns), so the second player sees its own plates at the bottom; which pieces are placed by side and how: handbook section 3.6, "Presentation" |
| `battle_screen_view_hook(view)` (D9, decomp d724e027) | `port_vs_view_screen_view`: on the turned guest V R (a copy), else `view`; draw only |
| `battle_hide_menu_hook(side)` (now also the pointing hand, model slot 0x27: hidden when the monster it points at belongs to the hidden side; the hand itself: handbook section 3.6, "Presentation") | the side's `hide_menu`, but only while that side is choosing (phases 5-9, 0xD, 0x13-0x16, 0x7D, 0x7E) or its command block is still fading out (`info_fade`/`info_detail_fade`): the rows, target markers and formation window draw only then, and during the side's action the hand shows as for a computer side |

**Names:** there is no name hook. In scene 3 a marshal's name is drawn only in side 0's experience window
(`battle_draw_marshal_result`, phase 0x82), which D4 removes; the intro's team plates (`battle_draw_intro`) belong to the map and
challenge scenes (`intro_frame` stays 0 in the versus battles: the survey's shots of every arena show none). So the players' names
appear only on the port's own screens: the win screen, the "is choosing" note, the backdrop and the lobby.

**The win screen (R9).** After each round both PCs draw a Player 1 / Player 2 panel (`port_vs_view_ui.cpp`, ImGui's background list
right after the versus backdrop, so the settings menu and the other overlays draw over it): the round and its winner in one headline
("Bob wins round 2"; "Round 2 is a draw, played again" / "Round 2 is a draw (it counts for nobody)"; the log and the self test keep
`port_vs_view_win_lines`' "Round 2: Bob wins"), how it ended ("Alice's monsters are all down",
"Bob fled", "Time: the limit of 6 rounds of turns was reached, so the higher score wins", "No monster can act any more, so the higher
score wins", "Every monster is down on both sides, ..."), both names (the lobby names, "(you)" on this PC's player), both scores, the
monsters standing, the series line ("Alice 1–1 Bob, best of 3", "Bob wins the series 2–1": the menu's score spelling, settings-menu.md
"Overlays"), and a last row with the time left and, once a skip is allowed, the prompt to continue at its right end ("A Continue" or
"Enter Continue", for the device used last). Since RESTYLE (2026-11-05) it is drawn in the settings menu's design: the panel's ground
with one card for the two players, the menu's fonts at their exact sizes (the scores in the Figure role), 620 px wide at the menu's
size (the menu panel's width) and at most 92 % of the game's part of the window, centred there, its height from its content; over the
battle it is at 96% on a 45% black scrim, at the root opaque. It appears at once (no fade).
- **When:** from the battle's phase 0x82 or 0x83, after the WIN/LOSE/DRAW popups (`port_vs_round_preview` reads the result the
  versus core will record, without recording anything), with the battle dimmed under it; then at the root, where the recorded
  result replaces the preview (they are the same); a round whose result phases were not seen starts it at the root. The lobby's
  tab waits until it has gone (`set_phase` asks `port_vs_view_win_up`), then opens.
- **How long, and the skip:** 8 s (`PORT_VS_WIN_SHOW_MS`). The evidence: the game's own result sequence (phase 0x81 to the pop) lasted
  125 ticks in 14 of the survey's 16 local rounds and 191 and 206 in the other two (4.2-6.9 s); with D4 the same sequence is 113 ticks
  (the popups, then 0x83's 60 ticks), so the win screen covers those 2 s and about 6 s more, about the time the original kept a
  result up plus the time to read two scores. It ends at its time, by a skip, or when the next round's battle reaches its command
  phases (2 and on; it stays over the next round's loading and intro when nobody picks between rounds, since the host then
  proposes the next round within a second). **A skip** (A, B, START, Enter, Space, Escape or a click, `ImGui` input) is taken only at
  the root after 1.5 s: there the versus core blocks the pads, so the press reaches no tick of the game; over the battle a press is
  the player's own pad, so the panel does not take it there. A skip hides the panel on this PC only. Nothing else depends on it.
  The press that skips never reaches the lobby screen under the panel: the panel opens the Versus tab, the tab takes the
  navigation a frame later, and ImGui activates a button only on the frame a key goes down. A second press soon after would
  (OVFOCUS: a second Enter or A 200 ms after the skip asked the rematch), so for 500 ms after a skip (`PORT_VS_WIN_GUARD_MS`) the
  end and closed screens' buttons ignore a press (`[menu] versus: Rematch ignored (pressed right after the win screen's skip)`).
- **The jingle** is not replaced: the sound driver has its own generator (`sd_rand`) and state outside the hash, and playing a different
  jingle on each PC (each player's own win or loss) is not proven to leave the battle's logic alone.

**Show my side at the bottom** (`versus.bottom_side`, on by default; the Versus tab's View section): D7 above. The guest's banner then
reads "Your side is at the bottom" instead of "You are the top side".

**The turned arena for the guest** (`versus.mirror`, on by default since D9; multiplayer-plan.md section 6, item 2):
- **The view:** the GX wrappers of `include/port_gx3d.h` (every `GXLoadPosMtxImm`, `GXLoadNrmMtxImm`, `GXInitLightPos`,
  `GXInitLightDir` of the decomp sources and the effect modules) multiply, while `port_vs_mirror_on` is set and the current camera is
  the battle's 3D camera (`HSD_CObjGetCurrent() == cam_get_cobj(0)`), by W = V R V^-1 (R the half turn about the world's y axis
  through the origin, where `battle_mon_place` mirrors the sides: x and z negated). Copies only: the game's matrices, its camera and
  its lights are never written. The shadow map pass (its own camera) and the HUD (the ortho camera) are left as they are; the shadow
  receivers' matrix, built by tobj.c from the camera's inverse view (`port_shadow_inv_view`), gets V^-1 W so that the turned
  view-space positions read the map where the unturned ones did (W is its own inverse; without it every shadow sat on the near
  ground). A model-view matrix whose z axis is the view's (a billboard) would keep its turn and only move; none was seen in a battle
  (0 of 9.0 million loads in the `view` case's round 1).
- **The screen-space prims are not turned** (lane FLASH144, 2026-11-03, the owner's report "the background arena flashed black at
  the start"): `gfx_begin_frame` (gxstate.c) fills the prim system's matrix slots with the camera's view (slot 0), the identity
  (slot 1, prims placed in view space) and a y and z flip (slot 2, `PNMTX` id 6), and the screen-space prims use slot 2
  (`gfx_draw_screen_copy`, `gfx_draw_main_tex_fullscreen`, `gfx_fill_backdrop`, the HUD's and some effects' full-screen layers).
  `gfx_set_2d_state` loads the slots while the battle camera is current, so the wrappers turned slot 2 too and those quads left the
  screen. Seen at every battle's start: while the monsters come in (about three seconds after the fade-in, arena 3), model.c's
  capture pass (`model_pass_capture`) copies the picture and the depth into textures (`efb_tex_capture`, clear on) on 15 of every 16
  ticks, and slot 2's quads draw the copy back; turned, they drew nowhere, so the guest saw a black arena with the HUD and the
  entering monsters over it, right only on every 16th tick (local and online, 30, 60 and 144 fps, frame generation on and off, MSAA 8x; 177 of 248 recorded
  frames after the fade-in over half black on the guest, 0 on the host). `port_vs_mirror_screen_mtx` now leaves that exact matrix
  (and its slot's normal matrix) as it is: 0 such frames on either side. The `view` case checks the guest's count of them
  (`[vsview] battle over: ..., N screen-space left as they are`).
- **The controls:** while the guest sees the turned arena and the battle is in phase 4, 5, 8 (the camera grid) or 0x13-0x16 (the
  target choice), `port_net_game_pad_read` swaps its D-pad's left and right and negates the main stick's x before the pad is sent
  (`port_vs_view_pad_local`), so both PCs run the swapped input. The information window's tiles (9, 0x7D, 0x7E) are a flat row on
  the screen and keep their directions; up and down (the grid's rows, the depth, the lists) are not affected by a half turn.
- **The arenas:** all 19 retail arenas (0-18), checked from both ends with in-app screenshots (local sessions, the turn on every
  other 10 ticks, `PORT_VS_VIEW_TEST=alternate`), at three moments of a battle each: no missing back wall, sky or culled face in any of
  them; the walled arenas (6, 7, 13) have their far walls, the God arenas (14, 17, 18) their sky and crystals, the effects (Dark
  Fireball in arenas 1 and 8) draw turned with the scene.
- **The pictures the game places in 2D** (the damage numbers, the GUARD / WIN / LOSE popups of `battle_popups_draw`, the target
  markers of `battle_draw_hud` in phases 0x13-0x16) project with camera slot 0's view and `math_world_to_view` and draw 2D, so
  before D9 they stayed where the unturned view has them (the first survey's "327" and "GUARD"). The display layer cannot tell
  those quads from the rest of the HUD, so the decomp got **D9** (decomp d724e027): `battle_screen_view_hook(view)` at both
  places, which the port answers (`port_vs_view_screen_view`) with V R = W V, its own copy, while the guest's view is turned, and
  with `view` itself otherwise. With it every popup of the second survey sits on its monster (GUARD, 96, 102, 138 in arenas 1,
  3, 13, 16, 17 and the `view` case), and the guest's target markers (the A / Y / X glyphs) sit over the monsters they pick. The
  mouse's target click (`port_mouse_ui.c`) takes the markers' positions from the same projection (`port_battle_marker_note`) and
  presses the glyph's own button (A, Y, X for monster 0, 1, 2), not a direction, so the pad swap leaves it alone and a click on a
  turned marker picks that marker's monster (by construction; not clicked in a test: the mouse is off by default).
- **Left as they are (minor; measured and given a proposed hook by VSCAM, "The free camera" below):** (a) `light_shadow_prepass` culls shadow casters with `model_is_in_view` on slot 0's unturned view,
  and the model slots are culled and depth-sorted on it too (`model_is_in_view`, `math_view_depth`): an object inside the turned
  view but outside the unturned one could be left out or lose its shadow, and translucent models are sorted for the other end. No
  survey picture shows a missing model or shadow (the monsters stand in the middle, the arenas are whole-room meshes). (b) The
  effect modules project their own geometry (about 470 `math_world_to_view` calls on views copied with `cam_copy_view_mtx`); what
  they submit in view space is turned by W with everything else. The survey's attack pictures (`PORT_VS_VIEW_TEST=alternate`, a
  shot every 10 ticks of phase 0x1A, so each attack both ways: arenas 0-13, 112 shots; Dark Fireball's sparkles and blast,
  Shatter's lightning, Shadow Flame's breath, Flame Gale) show each effect on its turned target; quads placed at 633 / z on a
  plane in front of the camera (z298's twisted screen, flares) would be turned too and were not caught in a picture. If one of
  them is seen in the wrong place, the fix is another hook like D9 for that module's copied view.
- **The recommendation, now the default:** on for the guest, all 19 arenas (no per-arena list is needed). The setting stays.

## The free camera (lane VSCAM, 2026-11-05)

Owner's request ("do the versus", 2026-11-05): each player can look around the battle on their own screen. Files: `src/port_vs_cam.c/.h`
(the input, the orbit, its limits and rules), `src/port_vs_cam_ui.cpp` (the hint line), and in `src/port_vs_view.c` the composition
with the turn; a row on the Versus tab's View section (`port_vs_view_ui.cpp`), one call in `port_menu.cpp`.

**Where the battle camera lives, who moves it, who reads it** (the investigation; decomp sources):
- **State:** camera slot 0's `HSD_CObj` (`g_cam_slots[0]`: its eye and interest `HSD_WObj`s, the view matrix HSD builds from them);
  the eight timed moves `g_cam_effects` (eased eye / interest moves, stepped by `cam_fx_update` in `battle_update`); the camera stack
  `g_cam_stack` (event scripts, four effect modules); `g_cur_model_cam` (a model archive's animated camera: another `HSD_CObj`). The
  battle's own camera data is in `BattleState`: the grid cell `cam_pos_idx[4]`, the depth per cell `cam[10][3]`, `cam_min`,
  `cam_center` (the centre of the region the camera keeps to, radius `ArenaDef.cam_max`) and `look_dir`; the cells' eyes are
  `ArenaDef.cam_pos_a/b/c`.
- **Writers:** `battle_cam_setup` (the start cell, drawn with two `HSD_Rand` calls at the battle's start), `battle_cam_cursor_step` (the
  grid's D-pad in phases 5 and 8), `battle_cam_push_out` (the stick's depth), `battle_cam_place` (27 call sites: the framing of the
  acting monster and its targets, by eased moves of 20 or more ticks or `cam_set_eye_interest` at once), `battle_cam_fit_positions`;
  and 20 effect modules (`cam_set_eye` / `cam_set_interest`: shakes and moves; four push and pop the stack or start a model camera).
- **Readers in the game's logic:** `battle_cam_push_out` builds the image plane from the camera's inverse view
  (`cam_get_inv_view_mtx_ptr`) and stores the result in `BattleState.cam`; `battle_cam_place` reads the eye vector
  (`cam_get_eye_distance`) for a move's length; `battle_cam_fit_positions` reads and restores eye and interest; the effect modules
  copy the view (`cam_copy_view_mtx`, about 470 `math_world_to_view` calls) to place their geometry. Draw-time readers: the popups
  and target markers (D9), culling and depth sorting (`model_is_in_view`, `math_view_depth`), the shadow pre-pass.
- **Hash and replay:** the state hash leaves the camera and the HUD out on purpose (`port_state_hash.h`), but since the game's logic
  reads the camera, the camera must be the same on both PCs anyway: it is, because nothing of the port writes it. The replay holds
  pads, records and hashes only. So the free camera has to be what the turn is: **copies of the matrices at the GX wrappers**, the
  game's camera never written, its input kept off the game.

**How it is drawn.** The GX wrappers of `include/port_gx3d.h` (unchanged) multiply the battle camera's model-view matrices, normal
matrices, light positions and directions by a view-space transform `O T` (`view_transform` in `port_vs_view.c`, kept for the last view):
`T` the guest's half turn W (or nothing), `O` the free camera's orbit about the result. `O` is rigid: in the drawn base view `T V` the
camera orbits the pivot (0, 0, -d), the game camera's interest at its own distance d, by a yaw about the world's up (the base view's y
column, which the half turn leaves alone) and a tilt about its own horizontal x axis, at the distance d e^zoom. So everything that
already follows the turn follows the orbit: the popups and target markers through D9 (`port_vs_view_screen_view` returns `O T V`), the
mouse's target clicks through them (`port_battle_marker_note`), the shadow receivers (`port_vs_mirror_inv_view` now uses the rigid
inverse of `O T`), billboards (they keep their rotation and only move), the screen-space prim slot (FLASH144: left as it is), the
frame generation's interpolation (it interpolates the loaded matrices: the orbit moves at most 4 degrees a tick, under its scene-cut
limits). The model camera of a cut-in is another CObj, which the wrappers already leave alone. The game's own trail blur (the
target choice and slow moments blend the last picture back over the new one) smears more while the free camera moves, as it does
under the game's own camera moves; it clears as soon as the view rests (`markers/` in the lane's screenshots).

**The limits** (`port_vs_cam_orbit`): the camera stays 5 to 80 degrees above the interest (never under the floor; when the game's own
camera is outside that range the orbit may only move towards it), at 0.35 to 2 times the game's distance, and inside the sphere the
game keeps its own framing in (`battle_cam_frame`: `BattleState.cam_center`, radius `ArenaDef.cam_max`; the radius grows to the game
camera's own distance from the centre when that is larger, so the game's view is always allowed). For the guest the region is the
turned one (in the base view's space both are `V c`). The stored orbit is clamped every tick, so a stick held at a limit does not wind
it up.

**The controls** (pad map checked in the decomp: the battle never reads Z; the C-stick's up and down toggle the HP plates in
`battle_update`, its left and right are read nowhere in battle; L and R are read in some phases; the main stick is the camera grid's
depth in phases 5 and 8; the mouse's wheel and middle drag are the stick and the D-pad there, `mouse.md`): **hold Z** (keyboard Tab)
**and move the C-stick** (I J K L): left and right orbit (120 degrees a second), up and down tilt (60 a second); **L and R** (Q and
E) zoom out and in. While Z is held this PC's pad goes out with Z, the C-stick, L, R and both analog triggers taken off
(`port_vs_cam_pad_local`, in `port_net_game_pad_read` before the guest's left/right swap and before the pad is sent): the game, the
other PC and the replay see no camera input at all; with Z up the C-stick toggles the plates and L and R reach the game as before.
The input is read from this PC's own pad (and keyboard, through the bindings), so it works in a replay's playback, whose logged pads
replace the local ones after it. Not given a mouse binding: the mouse is off by default and its middle drag and wheel already are the
game's camera in battle.

**When it goes back:** in a live battle the view **eases back** to the game's when Z is let go (about a quarter of a second): the
command menu, the camera grid and the guest's swapped left/right all assume the game's own view, so a view left turned away would make
them confusing. In a replay's playback, where nobody gives commands, the view **stays** where it is put until Z is **tapped** (pressed
and let go within 9 ticks without moving anything), which eases it back there and in a battle alike. It **snaps** back when the game
cuts (its eye jumps more than a quarter of its distance, at least 40 units, or it turns more than 30 degrees in one tick) and when a
model camera starts. In every battle of this lane's runs the game's own camera never cut or played a model camera (arenas 1, 3, 5, 6, 7, 13
and 17, over 60,000 battle ticks): its framing moves are eased, and the orbit follows them, since it is defined relative to the game's camera.

**The setting** `versus.free_camera` (the Versus tab's View section, **on** by default): "original behaviour by default where it
changes the game" does not apply, since nothing changes until a player holds Z, which the battle never reads; off, Z and the C-stick
go to the game as they are. It works for the host and the guest online, in local `--versus` sessions (port 0's pad) and in `--replay`
playbacks. **The hint:** a line at the bottom edge, under the bottom plates (the one strip of the battle screen the game leaves empty), the menu theme's small font and secondary text on the ground colour, from 5 s
to 12 s into the first versus battle of a run (after the guest's banner), naming the keys of the bindings or the GameCube buttons when
a controller is connected; in a playback "Free camera: tap Z to go back to the game's view" while the view stays moved.

**Culling and depth sort (the turn's leftover (a), worse with the free camera): needs a decomp hook.** `model_is_in_view` and
`math_view_depth` take the current camera's view from `cam_get_view_mtx_ptr()` (the CObj's own matrix) when called with none, and
`light_shadow_prepass` passes slot 0's; the port cannot reach those reads without writing the camera. Measured with
`cull_count` (`[vsview] culling: ...` at each battle's end: `model_is_in_view`, a pure test, with the game's view and with the drawn
one, for all 40 model slots every tick the view is turned or moved). **Measured: no picture lost a model.** Arena 3 with the free
camera, the turn, and both: 0 slot-ticks culled though inside the drawn view (529 kept though outside it: only overdraw); five arenas
(1, 6, 7, 13, 17) with the free camera and the turn every other 10 ticks, 21,900 ticks: 0, 0, 0, 59 and 0. The 59 are model slot 19
from tick 545 of the arena-13 battle, during Shatter; that tick's picture with the prototype hook below (`PORT_VS_VIEW_SHOT_AT=545`) is
byte-identical to the one without it, so slot 19 drew nothing visible there. The hook is still the right fix (the translucent sort
for the camera actually drawn, mods' arenas and camera paths not seen here), but nothing is missing today. **Proposed hook
(`model_view_hook`, draw only), prototyped in a scratch copy of the decomp (never committed; the same six round results and lengths
as without it, every count 0 by construction):**
in `include/game/model.h` under `TARGET_PC`, `extern MtxPtr (*model_view_hook)(MtxPtr view);` defined in `model.c`; in
`model_is_in_view` just before its `math_world_to_view` call, `if (model_view_hook != NULL) view = model_view_hook(view != NULL ? view :
cam_get_view_mtx_ptr());`; in `math_view_depth` (math.c, after its NULL branch) `if (model_view_hook != NULL) view =
model_view_hook(view);`. That covers the model slots' culling, the shadow pre-pass's casters (it calls `model_is_in_view` with
slot 0's view) and the translucent sort. The port's answer is ready (`port_vs_view_cull_view`: the drawn view `O T V`, a copy, when the
view passed is the battle camera's, else the view as it is), and is installed with the other versus hooks once the decomp has it
(`model_view_hook = on ? hook : NULL` in `port_versus.c`'s `install_hooks`). Culling and sorting are draw only (the model slots'
drawing, the afterimages' drawing, the shadow camera's aim), so the two PCs may cull differently, as they may draw differently.

**Screen-plane effect quads (the turn's leftover (b)): seen, and they need a decomp hook too.** z298 (the whirling screen) draws its
fade, disc, swirl and sparks as prims in view space (prim matrix slot 1, the identity) on the plane z = -633 in front of the camera; the
flares (`fx_flare_draw`, 15 modules) put theirs on the same plane. Slot 1 is shared with every prim the effects place in view space from
their own projection (869 `prim_set_mtx(.., 1)` sites), which must follow the view, so the wrappers cannot tell the two apart. In the
effect gallery inside a versus battle (`PORT_FX_GALLERY_MODS=z298,b179,b035,b096`, `gallery.sh` in the lane's tools) z298's white
whirl covers the screen in the plain view, is **missing entirely in the turned view** (the half turn puts its plane behind the camera)
and is drawn as a skewed smear in a moved free view. The world-space effects of the same run (b035, b096, b179's dark dome) are right
in all three views. **Proposed hook:** in `gxstate.c`'s prim draw, right after `gxcache_current_mtx((flags >> 4) & 7)`, a draw-only
notification `if (gfx_prim_draw_hook != NULL) gfx_prim_draw_hook(prim, s_gx_pos_mtx_ids[(flags >> 4) & 7]);` (declared in the gfx
header under `TARGET_PC`), before the prim's vertices go out. The port would then load the plain identity into slot 1's matrix for a
prim whose every position lies on z = -633 (and the turned one back for the next slot-1 prim that does not), so screen-plane quads stay
on the screen. Not prototyped in this lane; z298's sphere of 48 points round the screen centre (its ball) is not on the plane and
would still be turned, so the per-prim rule may want a per-module list instead (`effect_module_host` knows the running modules).

**Results** (VSCAM, `<scratch>/review3`, Windows, unpaced, 127.0.0.1, base port 49030):
- `--selftest` 2,381 PASS / 0 FAIL (5 new: the orbit at rest is nothing; rigid and the interest stays at the picture's centre; 5-80
  degrees above the interest; inside the camera region; on by default and nothing changed outside a versus battle). `--selftest-versus`
  9 / 9.
- `free_camera` (new case): best of 3, both sides computers, the guest turned, both sides moving their camera all through
  (`PORT_VS_CAM_TEST=sweep`): the views moved on 4,966 and 4,410 ticks of the two battles on each PC, the camera input taken off the pad
  on 4,325 and 3,864 reads, 517 hash checks equal over 15,530 ticks, round hashes `68652FB3DAADC79D`, `8BB29451B7EAF355`; the same series
  with the same seeds and nobody touching the camera gave the same two results and hashes.
- `replay`: a fifth playback of the host's replay with the camera moved and kept (`=hold`) all through: the view moved on 4,412, 4,003
  and 4,264 ticks of the three battles, "replay OK: 3 rounds, 521 hash checks equal", round hashes equal to the series.
- `view` with both sides' cameras moving (the guest human, presses in the camera grid and the target choice): PASS, 277 hash checks
  equal; the target markers and damage numbers sit on their monsters in the moved views.
- `all`: 20 of 21 PASS; `desync` failed once (the extra draw was made, yet both games agreed: the case's known flake, also seen in
  SIDEMENU's run) and passed twice alone right after.

## Locks for the session

- Cheats: locked from the start of the session process (the menu's switch is greyed out, "off in online versus").
- Fast forward: `port_ff_tick_begin` is blocked for the whole session (before the lockstep too).
- `PORT_TURBO`: held off for the session (`port_vso_locks_pacing`); the test hooks may keep it (`turbo = 1`), which the lockstep
  handles (OV2's unpaced tests).
- `input.card_jumps`: off while any lockstep runs and in a session process.

## Replays (lane OV5, 2026-11-03)

Owner answer 7 (2026-11-02): every online match is recorded, the last few are kept. `src/port_vs_replay.c/.h` (the file, the recorder,
the playback), `src/port_menu_replay.cpp/.hpp` (the list and the buttons), `tools/checks/vs_replay_test.py` (the test cases).

**What is recorded.** Each PC writes its own replay for every session process that ran the lockstep, from lockstep tick 0 to the
session's end: both pads of every tick (the network's 12-byte pad form, in side order), the session records as the lobby applied them
to the versus core (a new series: the canonical session text, `port_vs_session_write`; between rounds: the teams that change and the
round's seed), the tick of every round start, the manifest (OV3's compact text), the build (`PORT_VERSION_STRING`), the state hash every
30 ticks with its parts (logic, `HSD_Rand`, `rand`, the scene), each round's result and its state hash, the forfeits, the lockstep's
end, the series' outcome, and per round the answer of the decomp's `battle_skip_results_hook` (OV6's; it changes the battle's end).
Ticks run on past the lockstep's end while a forfeit's battle runs out locally (the guest's own controller then drives side 1, so its
recorder swaps the pads into side order). The file is written as the match goes (flushed every second and at every event), so a crash
or a desync still leaves one. No game content: inputs, seeds, hashes, names and the game check.

**The file** (`replays/` in the user folder, `2026-11-03 14-05-22 Alice vs Bob.fkreplay`, host first; ` (2)` on a clash):

| Part | Content (little-endian) |
|---|---|
| header (16 bytes) | `FKREPLAY`, u16 format version (1), u16 header size (16), u32 0 |
| record | u8 type, u16 length, the payload, u32 CRC-32 (zlib's) of the type, the length and the payload |
| 1 INFO | u8 recorder's side, u8 input delay, u16 net protocol, u32 boot frame at tick 0, i64 start (unix s), the build, both names (u8-length strings) |
| 2 MANIFEST | the game check's compact text |
| 3 STAGE | u32 tick, u16 stage, u8 new series, u32 seed, u8 who changes; a new series: u16 + the session text; else each changed team as text |
| 4 ROUND | u32 tick, u16 round: `port_vs_request_round` on that tick |
| 5 PADS | u32 first tick, u16 count, 2 x 12 bytes: the same pads for count ticks (a new record when a pad changes, and at every hash) |
| 6 HASH | u32 tick, u64 the lockstep's hash (`port_vso_state_hash`), u64 logic, u32 `HSD_Rand`, u32 `rand`, i32 scene, u8 in lockstep |
| 7 RESULT | u32 tick, u16 round, winner, how, counted, arena, both scores (u32), the lobby's result hash (u64) |
| 8 FORFEIT, 9 NETEND, 10 DESYNC, 11 SERIES, 12 END, 13 HOOKS | the forfeit (player, why); the lockstep's end (`PortNetEnd`, the text); the desync (tick, both hashes, the report's name); the series' outcome and its line ("Alice wins 2-1"); the ticks recorded and why it stopped; `battle_skip_results_hook`'s answer |

Loading checks the magic, the format version ("This replay is in format 2; this program reads format 1. It was made by a newer version
of the game."), every record's CRC ("damaged") and that the pads cover every tick. A file cut inside its last record (a crash) plays up to
there; an unknown record type with a good CRC is skipped. Size: 85 bytes per second of play for two computers (31 KB for a 6-minute
best of 3); the worst case, a pad change on every tick, is one 33-byte record per tick, about 1 KB/s.

**Rotation.** When a new replay opens, the oldest in `replays/` beyond `versus.replays_kept` (20, 1-500; on the Versus tab) are deleted
with their desync reports; `replays/saved/` is never touched.

**[Save replay]** on the end screen (after Leave) and the closed screen: moves the replay to `replays/saved/` (a recording still running,
at the end screen the lockstep goes on at the root, continues in the moved file) and shows where it is.

**The desync report.** When the hash check fails (either side found it), the recorder writes the DESYNC record and
`<replay name>.desync.txt` next to the replay: the tick, both hashes (or "the other game found the difference" with this side's), this
side's hash parts at that tick, whether the check before it was equal, then OV2's report (the last 10 s of both pads and hashes). The
closed screen names the file under the closed text. The other side's parts are in its own report and in a playback of its replay.

**Playback: `--replay <file>`** (`--replay-quit`: end the run at the end, exit status 0 OK, 4 differs, 2 refused or damaged;
`--replay-shots <dir>`: in-app screenshots of the battle and the end). No network. The run boots as the session process does (the
versus core with a placeholder session, the debug-menu root behind the backdrop, the cheats locked), checks the file's build against
this program's and then the manifest against this PC's (built in the background), waits until the root is quiet (`can_start`), and
plays: the logged pads go in at `port_net_game_pad_read`, where the lockstep puts its pads (below `port_PADRead`: the local pads are
replaced, so the viewer's own controller never reaches the game); the session records and forfeits are applied at the top of the loop
pass of their tick, the round starts inside it (after `port_vso_tick`), as in the session. Every logged hash and round result is
compared; the end says "replay OK: 2 rounds, 365 hash checks equal" or "The replay differs at tick 419: recorded ..., this playback ..."
(with both sets of parts in the log). It is watched from the host's side (local side 0; both command menus are drawn, `hide_menu` is
draw only). It runs at the normal pace; the fast-forward key works (no partner to wait for: fast forward runs every tick, measured
equal). Refusals: "This replay was recorded with another build of the game (X); this is build Y. A replay plays back only on the build
that recorded it." and "This replay was recorded with another game: <OV3's first difference> A replay plays back only with the same
program, disc, mods and settings." The Versus tab shows the playback's panel (progress, the verdict, [Watch again], [Back to the game]),
a line over the game says what plays.

**`battle_skip_results_hook`** (decomp 3575c796, OV6 answers it in versus battles): the replay keeps its answer per round (HOOKS, sampled on
the round's first battle tick). A playback on the same build normally answers the same by itself; when its own answer differs (the hook
depends on something only the session process had), the playback puts in the recorded answer for that battle and gives the hook back
after it, and says so in the log. Replays recorded before the hook was answered have answer 0 (the hook was NULL).

**The process history a playback needs** (measured, `replay` case): none beyond the session process' boot. The recorders reached
lockstep tick 0 at different boot frames (host 8232 and guest 7400 in one run, 23027 and 11587 in another: the host waits for the guest),
the playbacks started at frame 120 (the first quiet root) or 900 frames after the host's recording (9132, 23927), and every hash and
result was equal in all twelve playbacks of the three runs. This confirms multiplayer-plan.md section 2: idle time at the root does not matter, because the
round start sets both random states from the seed and `round_reset` empties the model slots; what must match is the boot itself (the
versus core's session-process boot, the same build, disc, mods and settings) and every tick from lockstep tick 0 on.

**The list** (the normal game's Versus tab, under Start online versus): saved and recent replays, newest first: the players, the date,
the result (the last series line, or "not finished (...)"), "Saved", "Other build" (since RESTYLE one row per replay as the Mods list
draws its mods: the players and [Watch] [Delete] on the first line, the date, the result and the tags in small secondary text under
it, the whole line as the row's footer help; it was a five-column table that cut its columns in the panel); **Watch** starts the program again with `--replay
<file>` (`port_relaunch`, `PORT_RELAUNCH_REPLAY`; every relaunch leaves out `--replay`, `--replay-quit` and `--replay-shots`), **Delete**
asks once more. The folder is named under the list. A playback's [Back to the game] starts the program again without `--replay`.

**Test hooks:** `save_replay = 1` in `--vs-auto`; `PORT_REPLAY_FF=1` (a playback with fast forward held throughout),
`PORT_REPLAY_START_FRAME=N` (a playback starts no earlier than boot frame N), `PORT_REPLAY_LIST_SHOT=<png>` (an in-app screenshot of the
list), `PORT_VERSUS_REPLAYS_KEPT` (the setting, as for every setting).

**Results (2026-11-03, Windows, unpaced, `tools/checks/vs_online_test.py --port 48831`):**

| Case | Run | Result |
|---|---|---|
| `replay` | best of 3 (cap 6, arenas 3 and 5, both computers, the host changes its team after round 1); the host presses [Save replay] at the end screen; four playbacks | three runs (2, 2 and 3 rounds). The last: both sides wrote a replay (54.7 KB for 20,137 ticks: 81 B/s), the host's moved to `replays/saved/` while the lockstep still ran at the root; playbacks of the host's file, the guest's file, the host's with fast forward held (8,219 of 10,958 ticks run silently in the first run) and the guest's started 900 frames later than the host's recording: each "replay OK: 3 rounds, 671 hash checks equal", every round's result and hash equal to the series' (the earlier runs: 365 and 437 checks, the same) |
| `replay_tamper` | a single round's replay, changed five ways | unchanged: "replay OK: 1 rounds, 100 hash checks equal" (156 in the second run); one hash changed: "differs at tick 629" (the changed one), exit 4; the series seed changed in the session text: "differs at tick 29" (the first check; logic, `HSD_Rand` and `rand` all differ); another build: refused ("This replay was recorded with another build of the game (0000000); this is build ..."), exit 2; `effects.mode` changed in the manifest (its end line made to fit): refused ("...another game: Battle effects: you run the effect modules (c), the replay has them turned off (stub) ..."); a damaged byte: "The replay file is damaged (a record at byte 16 does not match its check)" |
| `replay_rotate` | `versus.replays_kept = 2`, four single-round sessions, the host saves session 1's | each side's `replays/` keeps sessions 3 and 4 (1 and 2 deleted as 3 and 4 opened); the host's `replays/saved/` keeps session 1 |
| `desync` | the guest makes one extra `HSD_Rand` draw before tick 400 (`--net-test-desync 400`) | both close with "The games went out of step at tick 419" and write the report next to their replay (one run: host `7C75A7FF705F6352`, logic `D7BE7DD2D547ED12`, `HSD_Rand` `04E8290E`; guest `EA48BD64705F6352`, the same logic and `rand`, `HSD_Rand` `177FDB99`: the extra draw is all that differs; a second run the same at tick 419); the closed screen names both files; the host's replay plays back "replay OK: 0 rounds, 20 hash checks equal", the guest's "differs at tick 419: recorded EA48BD64705F6352, this playback 7C75A7FF705F6352" (the playback is the host's game) |

The replays the other cases wrote in the same run play back too (16 files, all "replay OK"): `series` (3 rounds, 595 checks),
`turn_timer` (both sides human, 2 rounds, 113), `stall`, `keep_waiting`, `claim_between`, the forfeits during a battle (`disconnect`,
`claim`, `leave_battle`, the three `forfeit_submenu` runs: the FORFEIT record applied on its tick, the battle run out locally with the
menu-back hook, every check equal), `freeze` and `claim` on the silent side, and `guest_pad`'s guest (its own press after the lockstep,
recorded in side order: equal).

`--selftest` 2,359 PASS / 0 FAIL (11 new: CRC-32, every record read back, a truncated file, a damaged byte, another file, another format
version, a gap in the inputs, the recorder's writer, the report's name). `--selftest-versus` 9 / 9. Screenshots:
`<scratch>/review/files/ov5/`.

## Settings

`versus.name` (up to 23 bytes, "Player" when empty), `versus.port` (7777), `versus.delay` (0 = Auto, 1-8 ticks; OV2's
`PortNetConfig.delay`), `versus.address` (the last address joined), `versus.upnp` (Try UPnP, 0), `versus.replays_kept` (20, OV5),
`versus.bottom_side` and `versus.mirror` (on, OV6), `versus.free_camera` (on, VSCAM).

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
| `leave` | `rules`: the guest leaves at the rules screen; `pick`: at the picks; `battle`: Leave 6 s into round 1's battle (OV4X) |
| `presses` | OV4X: this side is played by scripted presses, `[!]PHASE:BUTTON,...` (hex battle phase; A B X Y Z L R START UP DOWN LEFT RIGHT): each item once, in order, when this side's monster acts and the battle has stayed in PHASE for 20 ticks; `!` waits until the other player has gone. They go in as this PC's own pad (port 0, a virtual status as `--input-script` does, held 3 ticks), so in lockstep they travel like a player's presses. Logged: `[vso] test hooks: side 1 presses 400 in phase 05 (...)`. With `computer = 0` |
| `rematch` | rematches to ask for at the end |
| `end_press`, `closed_press` | `key` or `pad`: on the first end screen / the closed screen this side presses Enter or A once (the virtual gamepad for `pad`) without moving the navigation, instead of the action call, so the press lands on the button the opened tab focused (SMALLFIX). The press waits until the win screen has gone (a press while it shows only skips it) and the screen has been drawn twice since (OVFOCUS); the end hook's own follow-up comes 3.5 s after it |
| `stall_tick`, `stall_ms` | this side stops the whole program for that long at that lockstep tick; `stall_tick = pick`: at the first lockstep tick of the picks between rounds; `stall_tick = SIDE:PHASE` (OV4X): once that side's monster has acted in that battle phase (hex) for 30 ticks, e.g. `1:8` the guest in its card list |
| `stall_live` | 1: the stall keeps the program running (events, the connection, the lobby; no tick and no new picture), like a minimised window: the other side's connection stays up, so its stall timeout and buttons come |
| `stall_timeout` | the stall timeout in ms (default 30000): when "not responding" and the buttons show |
| `not_responding` | `wait` or `claim`: press Keep waiting or Claim the win each time the buttons show (half a second after they appear) |
| `press_via` | how, comma-separated, one per press (the last repeats): `direct` (the action call; the default), `key` (arrows and Space), `pad` (a virtual SDL gamepad: D-pad and A), `mouse` (motion and a left click on the button): SDL events into the same queue a device fills, so they take the real input path of the stall frame |
| `upnp` | 1: Try UPnP is ticked (`versus.upnp` in the run's settings file); discovery stays forbidden, so only `PORT_UPNP_IGD_URL` is used |
| `leave_hosting` | 1: the host cancels hosting once the UPnP answer is on the hosting screen (a screenshot first), then ends |
| `timeout` | the disconnect timeout in ms (the grace) |
| `turbo` | 1: `PORT_TURBO` stays on |
| `shots` | a folder: an in-app screenshot (`port_screenshot_png`) of every new screen and of the overlays |
| `expect_closed` | 1: ending in `closed` is the expected end (exit status 0 instead of 3) |
| `save_replay` | OV5: 1 = press [Save replay] at the end screen (then an in-app screenshot `replay_saved`) |
| `seeds` | hex, comma-separated: stage N's agreed seed is replaced by the Nth (both sides need the same list; the commitments are still checked). Replays a logged run: its `[vso] stage N: the seed is X` lines. Test only |

The run ends after the end screen (Leave), a closed session or a mismatch; the exit status is 0 for the expected end. `--menu-script
"N:versus=start"` presses the normal game's Start online versus.

`python tools/checks/vs_online_test.py --exe <build>/yugioh_fk.exe --disc <image> --work <scratch> [--shots <dir>] [--paced] [--rematch N]
[--seeds X,Y,...] [--timeout S] [--port P] [--pos X1,Y1,X2,Y2] CASE...` (cases `series`, `mismatch`, `leave_rules`, `disconnect`, `stall`, `turn_timer`, `claim`,
`keep_waiting`, `claim_between`, `freeze`, `upnp`, `forfeit_submenu`, `guest_pad`, `leave_battle`, `view` (OV6), OV5's `replay`, `replay_tamper`, `replay_rotate`, `desync` (in `tools/checks/vs_replay_test.py`), `menu_focus`, or `all`; `--pos` puts the host's and the guest's windows elsewhere on monitor 2) starts the host, waits until it listens, starts the guest, and checks both
logs (`upnp` runs the host alone, twice, each against its own `tools/checks/upnp_mock.py` on 127.0.0.1). Windows on monitor 2 (2080,100 and 2500,300), no focus, muted,
every folder under `--work` (card, cache, `PORT_DATA_DIR`, settings, mods). It stops only the programs it started. `--seeds` passes
the `seeds` test hook to both sides. With `--shots` the `view` case also sets `PORT_VS_VIEW_SHOTS`.

**The view's test hooks (OV6, environment):** `PORT_VS_VIEW_TEST=mirror` turns the arena in any versus battle (local sessions too),
`alternate` every other 10 ticks (the arena survey: one run gives both views of each moment, without the pad swap);
`PORT_VS_VIEW_SHOTS=<dir>` takes in-app screenshots of every battle at ticks 25, 185 and 405 (and 35, 195, 415 with `alternate`) and
of each win screen (over the battle and at the root); since VSCAM also 40 ticks into a hold of the free camera (`free_moved`) and 6 ticks
after it came back (`free_back`), and the names end in `_free` while it is moved. **The free camera's (VSCAM):** `PORT_VS_CAM_TEST=sweep`
holds Z for 90 of every 150 ticks of every versus battle and turns the C-stick round in it, L then R part of the time, and taps Z (4
ticks) at 120 of every 300 (on this PC's own pad before it is sent, so the masking is what the game and the other PC see); `=hold` the
same with the view kept where it is put (a playback's rule). The log lines `[vsview] ...` say when the turn is on, how many matrices it
turned, how many pad reads it swapped, how long the game's result phases lasted and when each win screen came and went. A side still running after `--timeout` seconds (default 1500) is stopped with where it was ("stopped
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

**Lane OV4W (2026-11-02, `<scratch>/review5`, the same cases plus five new ones, unpaced):** `--selftest` 2,344 PASS / 0 FAIL (no new
self-test checks: what is new is lobby state, tested end to end), `--selftest-versus` 9 / 9, and all eleven cases PASS in one run
(series 93 s: 2 rounds compared equal, 400 hash checks equal over 12,015 ticks on each; mismatch; leave_rules; disconnect, 10 s from the
kill to the host's end; stall, 162 waits, 4.5 s; turn_timer, 24 timeouts, a draw played again). The new cases:

| Case | Run | Result |
|---|---|---|
| `claim` | best of 3; the guest sends nothing (`stall_live`) for 20 s from tick 300 of round 1; both stall timeouts 3 s; the host presses Claim the win with the mouse | the buttons at 3.0 s, the press at 3.6 s (tick 302); host: "Bob was not responding: you win the series.", player 2 forfeits, the battle ends through its own result path, the end screen; guest: the LEAVE (reason 5) read during its stall, its goodbye run to tick 302, then "Alice claimed the win: this game stopped responding for over 3 s." in the closed screen; both exit 0 (30-50 s) |
| `keep_waiting` | single round; the guest silent for 11 s from tick 300; the host presses Keep waiting by the gamepad, then by the keyboard | Keep waiting at 4.3 s (gamepad: the virtual pad attached, D-pad, A) and at 8.0 s (keyboard: an arrow, Space): the buttons came back after another full 3 s each time; the round went on; the result and state hash equal on both, 166-167 hash checks equal over about 5,000 ticks |
| `claim_between` | best of 3; after round 1 the guest goes silent at the picks (`stall_tick = pick`) for 20 s; the host claims with the keyboard | the claim lands while the host holds the proposed start of round 2 (phase `starting`): "Bob was not responding: you win the series.", the series forfeited by player 2 at once (no battle to finish), round 1's result kept in the score; the guest closed with the claim line |
| `freeze` | the guest's whole program stops (no events, no network) for 7 s at tick 300; both grace timers 3 s | host: "Bob lost the connection: you win the series." (the old disconnect rule); guest, back: "This game stopped responding for 7 s and lost the connection to Alice: Alice wins the series." (before OV4W both claimed the win) |
| `upnp` | the host alone, Try UPnP ticked, against `tools/checks/upnp_mock.py` (first answering the description 1.5 s late, then with the port already forwarded to 192.168.1.50) | mapped: the hosting screen showed "UPnP: asking the router..." then "Your address: 203.0.113.7:<port> (internet)" first, "On your network: 127.0.0.1:<port>", the forwarding line; the mock logged the add (lease 7200, "Falsebound Kingdom versus") and its removal at Cancel. Taken: the orange line with the module's PORT_TAKEN sentence naming 192.168.1.50, nothing added; hosting went on in both |

**Lane OV4X (2026-11-02, `<scratch>/review6`, unpaced, one run of `all`):** `--selftest` 2,348 PASS / 0 FAIL (4 new: the hook's
phases, not installed outside a session, the wording), `--selftest-versus` 9 / 9, and all 14 cases PASS (series 157 s, 3 rounds equal,
618 hash checks equal over 18,564 ticks; disconnect 12 s from the kill; stall 142 waits, 4.6 s; turn_timer 24 timeouts; the OV4W cases
as before). The new cases (the guest's side human, `computer = 0`, played by `presses`; every guest monster carries Sparks, card 20):

| Case | Run | Result |
|---|---|---|
| `forfeit_submenu` cards | X in the command menu (phase 5) opens the card list (8); the guest goes silent there (`stall_tick = 1:8`, `stall_live`); the host claims by the keyboard | host: the gone side in 08, B on 1 frame, then 05 and the result windows 80-83; "Alice wins: Bob was not responding" / "Bob was not responding: Alice wins"; guest closed with the claim line |
| `forfeit_submenu` info | Y opens the information window (0x7D), A its detail page (0x7E); the guest's program stops 7 s there, both graces 3 s | host: 7E -> 7D (B on 2 frames) -> 05 -> 80; "Alice wins: Bob lost the connection" / "Bob lost the connection: Alice wins"; guest: "This game stopped responding for 7 s ..." |
| `forfeit_submenu` target | A opens the target choice (0x14, then 0x16); the guest's process is stopped there | host: 16 (B on 1 frame) -> 04 -> 80; the lost-connection wording; 114 s for the three runs |
| `guest_pad` | the host's program stops 7 s while the guest chooses its target (`stall_tick = 1:16` on the host); the guest's grace 3 s; then the guest presses A (`!16:A`) | the press went in as the guest's own pad after the lockstep; the guest's battle: 17 18 1A 1B (the attack), 02 (the next turn), 80-83; "Bob wins: Alice lost the connection" (end screen and backdrop); host closed with its stopped-responding line |
| `leave_battle` | the guest presses Leave 6 s into round 1 (both sides computers) | host: "Bob left: you win the series.", "Alice wins: Bob left" on both the end screen and the backdrop |

`tools/package.py` with `--disc`: the release folder now has 13 files with `online-connect.md` (4,070 bytes, Windows line ends);
the content scan: 0 CONTENT hits. Screenshots of each wording: `<scratch>/review/files/ov4x/` (`claim_not_responding_end`,
`lost_connection_end_freeze`, `lost_connection_end_stopped`, `guest_pad_guest_end`, `leave_left_end`).

**Lane OV6 (2026-11-03, `<scratch>/review2`, decomp pin 3575c796, `--port 48841 --pos 2900,500,2300,200`, unpaced):** `--selftest`
2,354 PASS / 0 FAIL (6 new: the half turn is its own inverse and takes each monster to its opposite number, the pad swap, the phases
it applies in, the win screen's words, the defaults), `--selftest-versus` 9 / 9 (local sessions: D4 is not set there, the stored
hashes hold). One run of `all`: 14 of 15 cases PASS (series 2 rounds equal, 478 hash checks equal over 14,370 ticks); `disconnect`
FAILED: the host stayed in phase 0x12 for ever (the forfeit bug above, older than OV6). After the fix, `disconnect` three times
(9, 11, 10 s from the kill to the host's end), `claim`, the three `forfeit_submenu` runs, `guest_pad` and `leave_battle` PASS. The
new case:

| Case | Run | Result |
|---|---|---|
| `view` | best of 3 (arenas 3 and 5, cap 4, turn time 3 s); `versus.mirror = on` in the guest's settings; the guest's side human in round 1, played by presses `5:LEFT,5:LEFT,5:RIGHT,5:A,16:RIGHT,16:LEFT,16:A` | both PCs: a win screen for every round (rounds 1 and 2), D4's result phases 113 ticks; the guest drew both battles turned (9.0 and 9.9 million model-view loads turned, 0 billboards) and swapped left and right on 15 pad reads in round 1 (the presses went in swapped and travelled in the lockstep); the host never turned. Round results and state hashes equal (`D89E8873BFC5A780`, `34E6665672012AC9`), 346 hash checks equal over 10,384 ticks on each |

**OV6 with D9 (decomp d724e027, `versus.mirror` on by default, `--port 48941`):** `--selftest` 2,354 PASS / 0 FAIL,
`--selftest-versus` 9 / 9, and all 15 cases of `all` PASS in one run (series 2 rounds equal, 489 hash checks equal over 14,695
ticks; disconnect 10 s from the kill; `view` 339 hash checks equal over 10,177 ticks, 15 swapped pad reads). With the default on,
every guest of every case drew its battles turned (17 battles in all), and every hash check stayed equal.

OV6's screenshots (paced runs of `view`, and the survey): `<scratch>/review/files/ov6/` (`win_screen/` at 1280x960 and 1920x1080, over
the battle and at the root; `guest_view/` the guest's turned view with its plates at the bottom next to the host's view of the same
tick, and arena 1 both ways with a popup left behind before D9; `survey/` contact sheets of all 19 arenas, plain and turned, at two moments;
`d9/` the guest's target markers and damage numbers with D9, the popup sheets of the 19 arenas and attack pairs from the survey).

Screenshots: `<scratch>/review/files/ov4w/` (`upnp/mapped`, `upnp/taken`, `claim`, `keep_waiting`, `claim_between`, `freeze`). No run
touched a real router (discovery forbidden under the test hooks, the mock on 127.0.0.1 only).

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
the port or the game was wrong; `tools/checks/vs_online_test.py` now says where a side was when it stops one (above).

## Not done here

- Two real PCs, real hosting through a router (all-interfaces bind, the firewall prompt, port forwarding), a VPN: not tried (tests are
  127.0.0.1 only). Try UPnP has met only the mock router (`tools/checks/upnp_mock.py`); a real router's answers and the SSDP discovery path
  are unverified (upnp.md "Not verified"). The release folder carries `online-connect.md` since OV4X (`tools/package.py`).
- Linux: not built in this lane (`port_net_local_addresses` and `port_relaunch` have their POSIX paths).
- Replays (OV5): the list's Watch, the playback's Watch again and Back to the game (all through `port_relaunch`) were not pressed in a
  test (no script op reaches them); a playback paced in real time was not timed (the tests run unpaced; the pace is the game's own);
  a replay from Linux, or played on Linux, not tried. A scripted stick on the guest's side after the lockstep would lose its SDK-clamp
  bit in a playback (the bit travels with port 0 only); the test presses are buttons.
- The stall buttons' gamepad path was tested with a virtual SDL gamepad (SDL's own virtual-joystick API, the device path ImGui's
  backend reads), not with hardware.
- **The gone side in a command sub-menu**: done in OV4X (the decomp hook DVSBACK, proposed by OV4W; "A gone side inside a
  sub-menu" above), tested by `forfeit_submenu` with the card list, the information page and the target choice. Not tried: a
  card's own target choice (phase 0x16 entered from the card list, whose B goes to 0xD and back into the list: two B frames by
  the handbook) and a forfeit by the other program's Leave while this side is in a sub-menu (the same hook path; `leave_battle`
  covers the wording, its sides are computers).
- The guest's own pad after a forfeit was tested with scripted presses (a virtual pad status at the PAD layer), not a hardware
  controller.
- The rules screen picks arenas by number (no names or previews).
- The guest's plates and the turned arena: done in OV6 ("The view"), both on by default for the guest.
