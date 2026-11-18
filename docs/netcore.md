# The network layer of online versus (lane OV2, 2026-11-02)

The transport and the input lockstep that online 1v1 versus runs on, as designed in [multiplayer-plan.md](multiplayer-plan.md)
sections 2, 3 and 5. The session (team records, the round loop, results) is lane OV1, the manifest lane OV3, the Versus tab lane OV4;
this layer only connects two programs, keeps them in lockstep and says when they are not.

| File | What |
|---|---|
| `src/port_net.h` | the API (plain C, no game types) |
| `src/port_net.c` | ENet, the handshake, the sealed messages, the round-trip time and the delay, the timers, the test-only latency/jitter/loss |
| `src/port_net_lockstep.c` | the input ring, the exchange, the hash check, the history and the report |
| `src/port_net_selftest.c` | `--selftest` part: two sessions in one process on 127.0.0.1 |
| `src/port_net_game.c/.h` | the game side: the pad hook under `port_PADRead`, the stall path, the default hash, the `--net-*` test hooks |
| `cmake/NetLibs.cmake` | ENet 1.3.18 and Monocypher 4.0.2, pinned tarballs with SHA-256 |
| `tools/checks/net_loopback_test.py` | two programs on 127.0.0.1 (the loopback test below) |

`port_net` is its own library without the decomp prelude (like the menu); `port_net_game.c` is in `port_runtime`.

## Libraries

- **ENet 1.3.18** (MIT): UDP with connection set-up, one reliable ordered channel, acknowledgements, retransmission and timeouts.
  Built from its own CMakeLists.txt (its configure checks pick the socket calls of the system). Windows: `ws2_32`, `winmm`.
- **Monocypher 4.0.2** (BSD-2 or CC0, used under BSD-2): X25519, XChaCha20-Poly1305 (`crypto_aead_lock`), BLAKE2b, Argon2i. One C
  file, compiled as the `monocypher` library.
- The system's random source: `BCryptGenRandom` (Windows, `bcrypt`), `getrandom` (Linux).
- Licence texts: `dist/THIRD_PARTY_NOTICES.txt` entries `[enet]` and `[monocypher]` (`tools/gen_notices.py`); `tools/package.py` knows
  both libraries and `bcrypt.lib`.

## Protocol (version 1)

Every packet is one ENet packet. Channel 0 is reliable and ordered and carries everything; channel 1 is unreliable and carries only
a fast copy of the inputs (below). Byte 0 is the frame kind.

**Handshake (in the clear):**

| Frame | Sender | Content |
|---|---|---|
| `0x01` HOST_HELLO | host, on connect | `FBKN`, protocol version (u16), build id (length + text), salt (16), host X25519 public key (32) |
| `0x02` GUEST_HELLO | guest | `FBKN`, protocol version, build id, guest public key (32), proof_g (32) |
| `0x03` HOST_OK | host | proof_h (32) |
| `0x04` REJECT | either | the reason as text (version, build, "wrong join code", "another guest is already connected") |

- K = Argon2i(join code, salt), 16 MB, 3 passes, 1 lane (about 50-150 ms; the host computes it once when it starts hosting).
- T = BLAKE2b(HOST_HELLO ‖ GUEST_HELLO without its proof): both public keys, both builds and the salt.
- proof_g = BLAKE2b-keyed(K, "FBKN guest" ‖ T); proof_h = BLAKE2b-keyed(K, "FBKN host" ‖ T). Each side proves the code, bound to both
  public keys: a third party on the path without the code cannot replace a key. Guessing the code from a recorded handshake costs one
  Argon2i run per guess (2^40 codes).
- Keys: BLAKE2b-keyed(K, "FBKN keys" ‖ X25519(own secret, peer public) ‖ T), 64 bytes; the first 32 seal host to guest, the rest guest
  to host. The secrets are wiped when the session ends.
- A wrong code, another version or another build: the guest's session ends with the reason (`PORT_NET_END_REFUSED`); the host goes on
  listening. A second guest while one is connected is refused.

**Sealed frames** (`0x10`): counter (u64, little-endian), Poly1305 MAC (16), XChaCha20 cipher text. The nonce is the counter (24
bytes, zero-padded); the kind byte and the counter are authenticated. Each direction counts from 0 and a frame must carry exactly
the next counter: a replayed, dropped or reordered frame, a changed byte or an unsealed frame after the handshake ends the session
(`PORT_NET_END_PROTOCOL`). Overhead: 25 bytes a frame.

**Fast frames** (`0x11`, channel 1, unreliable): the same sealing with a counter of their own (the nonce's byte 8 is 1, so the two
streams never share a nonce under the key). They may be lost or come out of order: one with a counter not above the newest taken is
dropped (no replays), a changed one ends the session. They carry only INPUTS.

**Messages** (the plain text of a sealed frame; byte 0 the type):

| Type | Content | When |
|---|---|---|
| `0x20` NAME | the player's name (up to 32 bytes) | after the handshake |
| `0x21` PING / `0x22` PONG | sequence (u32), the sender's clock (u64 ns), echoed | every 40 ms while measuring, then every second |
| `0x23` READY | the input delay (u8) | host after 24 or more round trips; the guest answers with the same value |
| `0x24` START | (none) | host: the lockstep starts at both sides' next tick |
| `0x25` INPUT | tick (u32), pad (12: buttons u16, 4 sticks s8, 2 triggers, analog A/B, err, clamp bits) | every tick, for tick + D |
| `0x26` HASH | tick (u32), hash (u64) | after ticks 29, 59, 89, ... |
| `0x27` BYE | reason (0 left, 1 desync), tick (u32) | the end: "left after tick t" or "out of step at tick t" |
| `0x28` INPUTS (fast) | first tick (u32), count (u8), count pads | every tick: the INPUT's pad and up to 7 before it |

**Version 2 (lane OV4, [versus-online.md](versus-online.md)):** `0x29` SESSION, a piece of a session message (`more` byte, up to
254 bytes); `port_net_session_send` splits a message of up to 4 MB, `PortNetCallbacks.on_session` gets it whole (the lobby's
manifests, rules, commit-reveal, round starts, results). And `port_net_lockstep_hold(tick)` / `_release()`: this side does not run
that tick until released (a round start the host proposed waits for the guest's answer). `port_net_local_addresses` lists this PC's
IPv4 addresses for the Host panel (adapters only, no traffic).

Why the fast copy: on the reliable channel a lost datagram holds back everything after it until ENet sends it again (its timeout is
the ENet round trip plus four deviations, 100 ms or more with one service a tick), longer than the input delay leaves. Each fast
frame repeats the last 8 pads, so a lost one is covered by the next tick's 33 ms later. Either copy may arrive first; the first is
taken and a second must be equal ("two different inputs for one tick" ends the session). The reliable INPUT stays: it guarantees the
stream, and its order is checked. Measured on 50 ms + 0-20 ms jitter + 5% loss each way: waits went from 9.4 s to 1.8 s in 40 s, and to 34 ms with the pace restart (below).

**Round-trip time and delay.** The host pings every 40 ms (the clock in the ping, so the time includes ENet's retransmissions and
any simulated latency). Pings sent in the first 400 ms do not count; after at least 1.2 s and 16 counted answers it sets
D = `ceil((RTT / 2 + jitter) / 33.3 ms) + 1`, at most 8, with RTT the median of the samples and jitter their 90th percentile minus
the median (the tail is what makes an input late). `--net-delay` or `PortNetConfig.delay` overrides it; 3 is the fallback when no
delay was agreed. Loopback gives 2.

Why not the mean of the first pings (the first version): it measured 897 ms on a 120 ms line and 391 ms on a 230 ms one. Right after
the connection one of the programs stalls for a few hundred milliseconds (probably its window coming up; not pinned down), and a lost
datagram holds every later message on the reliable channel, so the first answers come back in one burst (the samples fall by 40 ms,
the ping interval, one after another). The second version (median of 24 including the first ones) still gave 448 ms once.

After READY both sides keep pinging once a second (the status' RTT). In the game a ping is answered at the next poll, once a tick,
so the in-game RTT includes up to one tick of waiting on each side (the handshake's measurement is not affected: it polls every
millisecond).

## The lockstep

- `port_net_lockstep_start` (host, in READY) sends START and starts; the guest starts when START arrives. Both number the ticks from
  0 there. Ticks 0 to D-1 run with neutral pads on both PCs.
- **Exchange** (`port_net_game_pad_read`, called at the end of `port_PADRead`, after the local read, the Alt+START filter, the
  menu's block and the mouse): this PC's port-0 status is sent for tick N + D; the four statuses the game reads for tick N become
  [host's pad of N, guest's pad of N, none, none] on both PCs, with the connected bits made the same (from the pads' `err`), and the
  stick clamp of port 0 follows the host's read (its `PORT_SDK_CLAMP_*` bits travel with the pad), so both PCs clamp port 0 alike;
  port 1 always takes the device clamp. HSD derives the edges and repeats from identical statuses. A second read in one tick gets the
  same pads; a tick without a read sends a neutral pad so the stream never breaks.
- **Stall** (`port_net_game_stall`, at the top of `port_loop.c`'s loop next to the suspended path): when the other player's pad of
  the next tick is not here, the tick does not run; the loop polls, sleeps 1 ms and asks again. The picture stays as it was (no
  frame is drawn). After `stall_notice_ms` (500) the window title ends in "Waiting for <name>…", the status' `waiting` has the same
  text and `on_stall_notice` is called; after `stall_timeout_ms` (30 s) `on_stall_timeout` (the session decides: keep waiting or
  claim the win: versus-online.md's [Keep waiting] / [Claim the win], lane OV4W). Fast forward is off while the lockstep runs. When the wait ends the virtual retrace clock restarts
  (`port_vi_resync`): otherwise it would catch up on the lost time (missed retraces back to back for up to 4 periods), the PC that is
  ahead would stay ahead and wait again on every tick (measured before the change on a 230 ms line: 105 waits, 3.4 s in 40 s; after
  it: 3 waits, 77 ms). Host time only: a tick still has its two retraces, so the game's per-retrace random draws are the same on both
  PCs whatever the waits were.
- **Hash check**: after every tick N with (N + 1) % 30 == 0 the hash callback (`port_net_set_hash_fn`) is called and the value sent;
  when both of a tick are here they are compared. A difference ends the session on both with "The games went out of step at tick N"
  (`PORT_NET_END_DESYNC`, `on_desync` first; the finder sends BYE reason 1 so the other side stops at the same tick even if it has
  not compared yet). Until OV1's `port_state_hash.c` plugs in, `port_net_game.c`'s default hash covers `HSD_Rand`'s state, the scene
  and the plain fields of the battle's turn state (turn queue, acting and target masks, phase and its timers, winner, intro frame).
- **History**: the last 300 ticks (10 s) of both pads and the last hashes of both sides; `port_net_write_report(path)` writes them as
  text. The test hooks write it on a desync (`--net-report`, default `net_desync_report.txt`).
- **The end**: BYE reason 0 carries the ticks the sender ran; the other side runs up to there (the pads are all in, they came before
  the goodbye) and ends with `PORT_NET_END_PEER_LEFT`. A lost connection (ENet's timeout, `timeout_ms`, default 10 s) ends with
  `PORT_NET_END_DISCONNECT`. After any end the lockstep is off and the game reads its local pads again; what happens to the round is
  the session's call (the test hooks stop the run).

## API (for OV1 and OV4)

`port_net.h`. All calls on the main thread.

```c
PortNetConfig cfg;
port_net_config_defaults(&cfg);          /* timeouts, delay 0 = measured, PORT_NET_SIM */
cfg.name = "Yugi"; cfg.build_id = PORT_VERSION_STRING; cfg.code = NULL /* host: new code */; cfg.bind_address = NULL /* all */;
port_net_host(7777, &cfg, err, sizeof err);            /* or port_net_join("1.2.3.4:7777", &cfg, err, sizeof err) */
port_net_set_callbacks(&cb);             /* on_state, on_ended, on_desync, on_stall_notice, on_stall_timeout */
port_net_set_hash_fn(port_state_hash);   /* OV1 */
/* every frame: */ port_net_poll(); port_net_get_status(&st);
/* host, st.state == PORT_NET_READY: */ port_net_lockstep_start();
port_net_cancel();                       /* any time: goodbye, close; port_net_reset() back to IDLE */
```

`PortNetStatus` has what a tab shows: `state` (`port_net_state_name` gives words), `is_host`, `code` (the host's join code),
`peer_name`, `rtt_ms`, `jitter_ms`, `delay`, `tick`, `waiting` ("Waiting for <name>…" or ""), `stall_ms`, `stalls`,
`stalled_ms_total`, `hash_checks`, the traffic (`bytes_sent/received`, `packets_sent/received`), and on the end `end` and `error`
(a sentence for the player). `port_net_new_code` makes an 8-letter code (32-letter alphabet without I, O, 0, 1: 40 bits).
The game side needs nothing else: with a session in LOCKSTEP, `port_PADRead` and the loop do the rest. OV1 calls
`port_net_lockstep_start` at the agreed point of the session (both PCs at the same point of the same history); the guest follows.

## Test hooks and options

| Option | |
|---|---|
| `--net-host <port>` | host; binds 127.0.0.1 unless `--net-bind <address>` (for example `0.0.0.0`) is given |
| `--net-join <addr:port>` | join |
| `--net-code <code>` | the join code (the host makes one without it and prints it; spaces and dashes are ignored, case too) |
| `--net-name <name>` | this player's name |
| `--net-delay <1-8>` | a fixed input delay |
| `--net-timeout <ms>` | the disconnect timeout (default 10000) |
| `--net-stall-timeout <ms>` | when a wait is reported as "not responding" (default 30000) |
| `--net-sim lat=<ms>,jitter=<ms>,loss=<%>` | test only, on what this side receives: latency plus 0..jitter (order kept) above ENet, and the share of UDP datagrams dropped below it (ENet sends them again). Also `PORT_NET_SIM` |
| `--net-log <file>` | a line per tick: tick, frame, scene, `HSD_Rand`'s state, the default hash, both pads |
| `--net-report <file>` | the desync report's path |
| `--net-test-desync <tick>` | test only: one extra `HSD_Rand` draw before that tick on this side |

With `--net-host` or `--net-join` the program connects before its first tick (after `game_init`; the window stays responsive while
the host waits) and the whole run is in lockstep from tick 0, so the two processes share their whole history (multiplayer-plan.md,
"Round start"). A desync ends the run with status 4, a lost connection with 5; the other side leaving ends it with 0.

## Loopback test (2026-11-02)

`python tools/checks/net_loopback_test.py --exe <build>/yugioh_fk.exe --disc <image> --work <scratch> [--turbo] [--frames N] CASE...`:
two programs on 127.0.0.1:47811 run `--start-battle 3` (the player's side against the computer); the host's side is played by a
scripted pad (A every 25 frames, a few DOWNs), the guest scripts its own pad (it arrives on port 1, which the battle does not read
before D1). Both write `--net-log`; the case passes when both logs are identical line for line.

Results (Windows, both programs on one PC, D3D12; the self test and the suite after the last protocol change, the traffic figures
after the INPUT and its fast copy were put in one datagram):

| Case | Run | Result |
|---|---|---|
| `--selftest` (two sessions in one process) | 15 s for the whole self test | 19 network checks pass: handshake, names, delay, 300 ticks with the right pads, 10 hash checks, replay, edit, wrong code, other build, latency + 10% loss, desync at tick 119 on both |
| plain, paced, 3000 ticks | 103 s | logs identical on all 3000 ticks; 99 / 100 hash checks equal; no wait; D = 2 (RTT 1.0 ms) |
| sim 20 ms + 0-5 ms, no loss (each way), 1200 ticks | 43 s | identical; RTT 47 ms, D = 2, no wait |
| sim 50 ms + 0-20 ms, 5% loss | 44 s | identical; RTT 128 ms, D = 4; waits: host 12 (179 ms), guest 11 (109 ms) in 40 s |
| sim 100 ms + 0-30 ms, 2% loss | 44 s | identical; RTT 234 ms, D = 5; waits: host 3 (88 ms), guest none |
| desync (the guest draws `HSD_Rand` once more before tick 1000), unpaced | 6 s | both stop at tick 1019 (the next check) with status 4; the logs part at tick 1000 |
| kill (the guest killed at about tick 900), `--net-timeout 4000` | 40 s | the host shows "Waiting for Guest…" at tick 950, then "the connection to Guest was lost" 5.9 s after the kill, status 5 |
| soak: arenas 0-18, 2400 ticks each, unpaced | 10-16 s each | identical on every tick of every arena; 79 hash checks each (the battle is on from about tick 105) |

The whole suite (`all.sh` in `decomp/build/cw/worker_tools/ov2/`) ran in 506 s. Traffic per direction: 2.0 KB/s in 63 datagrams/s
with the reliable INPUT alone; 6.2 KB/s in 66 datagrams/s with the fast copy (the INPUT, its fast copy with 8 pads and the
acknowledgements; UDP and IP headers not counted). The per-tick logs hold the default hash, so the soak checks the turn state and both
random states at every tick, not only every 30.

Not covered by the soak: summons, God arenas, cards with random effects and most effect modules (the scripted pad mostly attacks),
battles to their end (2400 ticks are not enough with this script), the map, and a sound driver that is not muted (both programs run
`--mute`; the sound driver's own random numbers are seeded from the host clock, multiplayer-plan.md section 10).

## Not done here

- (Done by OV4, versus-online.md: the notice over a copy of the last picture, the lobby, the stall and disconnect rules.) The in-window "Waiting for <name>…" text: the stall keeps the last picture and puts the text in the window title and the status;
  the Versus tab (OV4) draws it over the game. Drawing during the wait without running a tick needs a way to show the last picture
  again (the pause screen draws its snapshot through the game's own frame and HUD calls); the title change was not looked at (no
  screen captures in this lane).
- UPnP, the lobby, the manifest (OV3 extends the handshake's build check), the session's rules for a stall or a disconnect.
- Linux: the code has its POSIX paths (`getrandom`, ENet's unix.c) but was not built on Linux in this lane.
- The traffic is about six times the design's 1 KB/s (the fast copy); `NET_FAST_INPUTS` 4 instead of 8 would cut about a quarter.
