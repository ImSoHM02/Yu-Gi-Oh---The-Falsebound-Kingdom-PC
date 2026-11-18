# Online 1v1 versus: design (2026-11-02, lane ONLINEVS)

The versus core of lane OV1 (session file, team build, round loop, result capture, the hooks, the state hash, MSL's `rand`) is in [versus-core.md](versus-core.md).

Design study with a determinism probe; nothing here is a feature yet. The rules (R1-R12), the team build, the round loop, the
result fields and the decomp changes D1-D5 come from the local study, [versus-mode.md](versus-mode.md); the session, team-build,
round and result layers it describes are shared by both modes. This document replaces the parked plan of 2026-10-23.

**Verdict: feasible, with per-tick input lockstep.** The battle is deterministic on the PC port: the same start state and the
same pad input give a bit-identical battle on every tick, across processes, window sizes, aspect modes, frame rates with frame
generation, D3D12 and Vulkan, real-time and unpaced runs, and the settings menu open. It is *not* deterministic per decision: the
time a player spends in the command menu changes the next damage roll (two random draws per tick from the retrace callback), so
sending one decision per monster turn, as the parked plan had it, would desync. Both PCs therefore run every tick with both
players' pad input, a few ticks late. The guest plays side 1 through the game's own menu with its own pad, routed by D1, the
same change local versus needs. Both PCs must also start every round from the same history: state left by an earlier battle shortens
the next battle's intro wait, which shifts the stream. A fresh session process gives that. Version 1
needs no relay: the host opens a UDP port (port forwarding or UPnP), ENet carries the inputs, and Monocypher encrypts and
authenticates them with a join code. Both games compare a manifest (build, disc, mods, settings) before the match and a state
hash every second during it.

## 1. Determinism (question 1)

### The probe

`PORT_DETPROBE=<log>` (on `parked/onlinevs-probe` only, `src/port_detprobe.c`, marked "probe") on a versus probe run (`PORT_VERSUS_PROBE` and
`PORT_VERSUS_TEAMS` of the local study, a `--start-battle` run from the debug-menu root). At every round start it sets both random
states from `PORT_DETPROBE_SEED`, before the teams are rolled. Every completed tick it then writes:

- **L**: a hash of the battle's logic, pointer-free: both `BattleSide`s (monsters, rosters, summon, marshal, score, the switches),
  the army slots' `MonsterStats`, the turn queue, the acting and target masks, the phase, the timers and the winner;
- **C**: a hash of the camera part of `BattleState`;
- **H**: a hash of its HUD part (popups, fades, banner);
- **G**: a hash of the whole `GameData`;
- both random states, `HSD_Rand` and `rand()`, with the number of draws since the last tick (found by stepping the generator);
- the retrace count.

A turn log (`P` lines) records every phase change with the acting and target masks, the roll mask and the HP and energy of all six
monsters. `rand()`/`srand()` of all C code go through `src/port_game_rand.c` (via `port_prelude.h`). Under the probe this is
MSL's own generator, so its state can be read and set; otherwise it is the host's `rand`, as before.

Teams: marshal 1 with monsters 1, 2, 3 against marshal 2 with 4, 5, 6, all at level 30, on arena 3, by day. AI against AI unless
said otherwise. The battle lasts 5,022 ticks (2 min 47 s): about 4,900 ticks in scene 3, won by side 0 on score (6326 to 2459).
Scripts: `decomp/build/cw/worker_tools/onlinevs/` (`run.sh`, `cmp.py`, `turns.py`, the batches).

### Results

| Run (against the unpaced baseline) | Ticks compared | Result |
|---|---|---|
| the same settings, a second process | 4,000 | identical: L, C, H, G and both random states on every tick |
| `--window 1600x900 --aspect wide` (Hor+ 3D, widened culling) | 5,200 | identical |
| `--gpu-backend vulkan` | 5,200 | identical |
| settings menu open from tick 300 to 2,000 (`--menu-script`) | 5,200 | identical (the menu blocks the pad; AI turns need none) |
| `graphics.fps=unlimited` (frame generation, interpolation) | 5,200 | identical |
| `rand()` seeded differently, `HSD_Rand` the same | 9,000 (includes the title demo's battle, where effects drew `rand` 33 times, up to 1,198 values in a tick) | identical in everything but `rand`'s state |
| `--effects stub` | 5,200 | **differs** at tick 279 (phase 0x1A, the first attack): the effect modules decide how long an action lasts, so they decide the battle |
| another `HSD_Rand` seed | 5,200 | differs at tick 0 (the stat rolls of the team build), as it should |
| two humans, both sides commanded by a script pressing A every 8 ticks, run twice | 7,000 | identical |
| the same with A every 20 and every 45 ticks | turn log | **the same decisions, different outcomes**: the first attack (side 1 monster 1 on side 0 monster 0, same target, same hit roll) leaves 1415 HP with A every 8 ticks, 1400 every 20, 1392 every 45; the menu took 6 and 36 ticks longer |
| real-time pacing at 30 Hz (`PORT_TURBO` off) | 5,200 | identical in L, C, H and both random states (G: see the note below the table) |
| real-time, Vulkan, 1280x720 wide, unlimited fps, menu open 900-1,400 | 5,200 | identical in L, C, H and both random states |
| GameData dumped at t 200, real-time against unpaced | 1 dump | byte-identical (482,456 bytes) |
| idle 600 against 1,200 ticks at the debug-menu root before round 1 | 5,300 | identical |
| idle 0 against 600 ticks (round 1 pushed while the boot's own loads still run) | 5,300 | **differs** at t 30: the transition to the battle takes 105 ticks instead of 30 |
| two rounds in one process from the same seeds, both after the boot's loads | 5,064 | **differs** at t 64: round 2's intro (phase 0) ends 97 ticks earlier. In round 1 the six monsters fade in one after the other, 16 ticks each (`model_get_alpha` 0 to 128 by 8), and the intro waits for every one; in round 2 the wait ends 2 ticks after the first fade starts. The AI then rolls differently (6014 to 2824 against 7417 to 2712) |
| the same with the six monster sound groups released before each round | 5,064 | the same difference: the sound groups were loaded in 5 ticks either way; the cause is the fade-in state |
| the same with both random states set again at the battle's first tick | 4,778 | still **differs** (t 33): the intro's load wait itself is shorter |

### Why it is deterministic

- **One tick is one fixed sequence.** `port_loop.c` runs the scene update, the 3D passes and the HUD pass once per tick, whatever
  the frame rate. Frame generation presents the tick's recorded commands again with interpolated matrices and never runs game
  code. Fast-forward runs every tick and only drops the commands of the silent ones.
- **The virtual retrace clock counts calls, not time.** `sdk_vi.c` delivers exactly one retrace per `VIWaitForRetrace`, and
  `vi_wait_frame` waits for `min_retraces` (2) of them. A slow host frame delays the clock but never adds or drops a retrace, so the
  random draws of `vi_retrace_callback` are exactly two per tick, in real time and unpaced alike.
- **Loading is tick-exact, but depends on what is resident.** The port's reads are synchronous, one loader request per tick
  (`dvd_host.c`), so a load takes the same number of ticks on every run *from the same history*: paced and unpaced runs agree.
  But the battle's intro waits (`battle_update`, `fl.wait_load`) until no request is queued, every living monster's model has faded
  in and its sound group is loaded (`snd_group_loaded(side * 3 + mon + 1)`). State left by an earlier battle in the same process
  (round 2's monsters skip the one-by-one fade-in; the boot's own loads in its first ~100 ticks) shortens that wait, and every
  tick less shifts the stream by two draws. **The two PCs must therefore enter every round from the same history** (section 2,
  "Round start").
- **G and pointers.** `GameData` holds the army slots, whose `def`/`roster`/`marshal_def` members are pointers. The raw G hash was the
  same for every run of one build and different between builds, so the hash that is exchanged must use the pointer-free view (as L
  does), never raw memory.
- **Window minimised, Aurora paused, the game's own pause:** the loop does not run a tick at all (the game's pause, on the map
  only, runs no logic). Nothing advances, so a pause cannot shift the stream. Online, it stalls the other player (section 2).

### The random generators

| Generator | Who draws it | Per tick or per frame |
|---|---|---|
| `HSD_Rand` (`random.c`: `x = x * 214013 + 2531011`, never seeded, starts at 1) | `vi_retrace_callback` once per retrace (2 per tick); every battle roll (hit, dodge, damage spread, specials, status, flee, the AI's 1-in-N choices, the queue); `battle_mon_anim` (an idle animation's frame, per tick while a monster stands); `battle_setup_models`, `battle_cam_setup`, `battle_build_arena` at set-up; HSD's particle bytecode and generator (`bytecode.c`, `generator.c`); the stat growth of the team build (`roster_grow`, 524 draws for the two teams plus the load) | per logic tick only |
| `rand()` (MSL: `x = x * 1103515245 + 12345`) | `vi_retrace_callback` once per retrace; the effect modules (981 call sites, the only generator they use); the map's sparks (`map.c`) | per logic tick only (effects update and draw inside the tick) |
| the sound driver's `sd_rand` (seeded from `OSGetTick()` in `sd_init`) | sound only | the audio clock |

Measured draws per tick of `HSD_Rand` in the baseline battle: 2 in 8,900 of its ticks; 3 in 795 ticks of phase 0x1A (an attack running:
the animation roll); 4 to 9 at turn starts and decisions (the AI's rolls, the hit roll, the damage). **No draw comes from the
renderer, the HUD or the camera outside the tick**, and the effect modules never touch `HSD_Rand`.

`rand()` matters only through the effects: the seed test shows that the stream does not reach the battle's logic in the battles
tried. The host's `rand` is per thread in the Windows CRT and global in glibc (any library on another thread could advance it), and
its algorithm differs between Windows and Linux. **Online play should always use the MSL generator** (`port_game_rand.c` as on the
probe, without the environment switch): it is the console's own, the same on both systems, and nothing outside the game shares it.

### What must be identical, what may differ

| Must be identical | Why |
|---|---|
| the program (one release build; same compiler output) | float code, effect timing; the build id goes into the manifest |
| the operating system family, until a Windows-Linux test passes | host `sinf`/`cosf`/`atan2f`/`powf` (UCRT against glibc) can differ in the last bit; animation and camera floats feed the timing of actions and the animation roll. The decomp's own fdlibm (`src/MSL`) is not compiled for PC; compiling it in (or `_set_FMA3_enable(0)` on Windows) is the fix if cross-play is wanted |
| the disc's game content (main.dol tables, models, animations, effect data, arenas) | any of them changes stats or the length of an action |
| the active mods, in order, and their files | the same |
| `effects.mode` | stub shortens every action (measured) |
| the cheats (all off), fast-forward off, the turbo and test hooks off | cheats change HP and rolls; fast-forward would leave the other player behind |
| the session's `GameData` (both teams, both switches, the arena, the time of day, the terrain bonus) and both random states at the round start | the start state |
| the history of the process before the round (earlier battles, the boot's loads) | the battle's intro waits on state an earlier battle leaves (measured: 97 ticks shorter in round 2) |

| May differ (measured identical) | |
|---|---|
| window size, fullscreen, aspect (4:3, wide, stretch), HUD anchoring | |
| frame rate, VSync, interpolation | |
| graphics backend (D3D12, Vulkan; D3D11 untested) | |
| the settings menu open or closed (it blocks the local pad: the lockstep sends a neutral pad) | |
| sound volume and mute | the sound driver runs on the virtual clock either way (untested online: see Risks) |
| key and controller bindings, deadzones (the clamped `PADStatus` is what is sent) | |
| the mouse (in battle it only adds buttons and sticks to port 0 in `port_PADRead`; its hover writes game state only on the title) | |

## 2. Sync model (question 2): per-tick input lockstep

**Chosen: input lockstep with a fixed input delay.** Both PCs run tick N with the host's and the guest's pad status for tick N.
Each PC sends its own pad for tick N + D while it runs tick N (D = the input delay, 3 ticks = 100 ms by default; set at the session
start from the measured round-trip time, `D = ceil((RTT / 2 + jitter) / 33 ms) + 1`, at most 8). When the other player's pad for the
next tick has not arrived, the PC does not run the tick: it waits, like the suspended path of `port_loop.c`, and shows "Waiting
for <name>…" after half a second.

**Rejected: one decision per monster turn** (the parked plan).

- The probe's three cadences took the same decisions and got three different damage rolls (1415, 1400, 1392). Every tick in
  the menu advances `HSD_Rand` by two.
- The waiting PC cannot reproduce the decider's ticks either. The HUD fades run differently for a computer side and a human side
  (`battle_update`: `hud_hold = 0xA` only when `ai != 0`), phase 0x12 waits on those fades, and phase 0x17 places the camera only
  for a human. Treating the remote side as "computer" with D5 would change the timing, and so the stream.
- Patching the random state into every decision (the parked plan's "host sends its RNG state") lets the host steer the rolls, and it
  still leaves the HUD, camera and animation state apart.

**What lockstep gives:**

- **Exact replay of the game's own rules.** Every decision is made with pad presses through the game's own menu, so a disabled
  command, a used-up card or an invalid target is refused by the game itself (`snd_play(0x900A)`), on both PCs.
- **No decision format to define and validate.** A complete decision is all the presses between phase 5 and the action: the
  command button (A attack, Z special, X cards, Y information, L flee, R guard, B wait), the card row in phase 8, the target or the
  target side in phases 0x13-0x16, and the camera steps on the way, which are part of the state.
- **Latency.** 100 ms on menu cursors; nothing else is affected (the battle has no real-time input). Traffic is about 1 KB/s.
- **The menu cursor and the info screens of the acting player are seen by both** (as in local play); see section 6.

**Where the input enters:**

- In `port_PADRead`, under the game's `PADRead` (`src/port_input.c`), after the local pad was read, clamped, blocked by the menu and
  combined with the mouse.
- The local `PADStatus` of port 0 is queued for tick N + D and sent. What the game reads for tick N is replaced on both PCs by the
  lockstep buffer: port 0 = the host's stream, port 1 = the guest's stream, ports 2-3 empty.
- These are the two players' real pads, a few ticks late, not synthesised input.
- HSD then derives the edges (`pressed`, repeat) from identical statuses on both PCs.

**How the guest commands side 1:**

- D1 (versus-mode.md section 7): `battle_turn_step` reads `game_pad_query(BATTLE_PAD(side), ...)`. The port answers port 0 for side 0
  and port 1 for side 1.
- Both PCs then run side 1's menu from the guest's stream. **D1 is needed online too**, so local and online versus share it, and D5
  is not needed.
- `battle_update`'s three shared reads (the shoulder buttons' plate toggle and the START summary) should read both versus ports
  (`game_pad_query_ports`) so the guest has them as well. They are state, identical in lockstep.

**Round start (the same history on both PCs):**

Lockstep keeps the two PCs together from the round start on. The round start must then be the same on both, and the probe shows
that this takes more than the same teams and seeds: state left by an earlier battle shortens the next intro.

1. **A fresh session process.** "Online versus" restarts the program into a session (`--versus-online`; the same kind of boot
   as `--start-battle`: straight to the debug-menu root behind the versus screen, no title, no save loaded). The lobby, the picks
   and every round run in that process. Both PCs then share their whole history:
   - the boot, whose own loads end within the first ~600 ticks (the lobby waits for "no request queued" before it offers Start);
   - the same rounds in the same order.

   Idle time at the root does not matter (measured: 600 against 1,200 ticks, identical; confirmed by OV5's playbacks, which start at
   the first quiet root, boot frame 120, against the recorders' 7,400 and 8,232, and at 9,132: every hash equal). The process never touches the player's
   save, so the `g_game` snapshot and restore become a safety net only.
2. **A reset before every round (optional, to find in OV1).** If the state that shortens round 2's intro can be reset with the
   game's own calls (the battle's model slots and their fade, found with the probe's `W` lines), every round starts the same and a
   replay file does not depend on the rounds before it. Releasing the sound groups alone did not do it (measured). Without the
   reset, the fresh process is enough: both PCs run the same rounds in the same order, so their histories stay equal.
3. **At lockstep tick T** (agreed by both PCs), both write the session `GameData`, set both random states from the shared seed,
   build both teams (the stat rolls come from the seed) and push scene 3. Every tick after that is in lockstep, including the
   battle's loading.

**Desync check:**

- Every 30 ticks each PC sends the L hash of that tick (the probe's pointer-free view, plus `HSD_Rand` and `rand`). A different hash
  stops the round with "The games went out of step at tick N".
- Both keep the last 10 seconds of the input log and the hashes for a report. (OV5: each PC also keeps the whole match as a replay and
  writes a desync report next to it.)
- C and H are left out of the check so a later presentation option (section 6) cannot trip it.

## 3. Hosting and connection (question 3)

| Option | What it needs | Works for | Owner's cost |
|---|---|---|---|
| **Direct IP and UDP port** | the host forwards one UDP port on their router (or both are on a VPN: Tailscale, ZeroTier, Radmin) and gives the guest the address | everyone who can forward a port; behind CGNAT (some mobile and fibre ISPs) only through a VPN | none |
| **UPnP IGD / NAT-PMP** (miniupnpc, BSD-3; libnatpmp, BSD-3) | the host's router allows it (on by default on many home routers) | adds the port mapping automatically; fails silently on many routers and never behind CGNAT | none |
| **UDP hole punching via a rendezvous server** | a small server both connect to first; it exchanges their public addresses and the join code | most home NATs (not symmetric NATs, about 10-20% of pairs) | runs a small server (a $5 VPS or a free tier), its domain, updates, logs that hold IP addresses (a privacy note) |
| **Relay** (TURN-like) | the same server forwards all game traffic | everyone | the bandwidth (1 KB/s a match: small), the uptime, and being in the path of every match |

**Version 1: direct UDP with UPnP as a convenience, and the VPN route documented.** It needs nothing from the owner and works for the
owner's own matches. The rendezvous with relay fallback is version 2, only if the owner wants to run a server. The protocol below
does not change for it.

**Library: ENet** (MIT; plain C; Windows and Linux; used by many ports). It gives reliable ordered channels over UDP, connection
set-up, timeouts and RTT measurement, and adds about 3,500 lines of C as a CMake `FetchContent`. A UDP input stream with redundancy
(the last 8 ticks in every packet) could run on an unreliable channel, but the reliable channel is simpler and 1 KB/s does not need
anything better.

**Encryption and authentication: Monocypher** (BSD-2 or CC0; one C file). X25519 key exchange, XChaCha20-Poly1305 per packet,
Argon2i to stretch the join code. Every packet is sealed with a counter as the nonce, so replays and edits are refused.

**Rejected:**

| Option | Why |
|---|---|
| Valve's GameNetworkingSockets (BSD-3) | encryption and ICE are built in, but it needs protobuf and OpenSSL or libsodium, a heavy C++ build on both systems |
| libjuice / libdatachannel | MPL-2.0 or LGPL, not permissive |
| SDL3_net | not released at the pinned SDL; TCP head-of-line blocking |
| plain sockets | the connection management would have to be written from scratch |

**Join code.** The host's screen shows `address:port` and a join code (8 letters from a 32-letter alphabet, 40 bits, new each session).
The guest types both. The code authenticates the handshake: each side proves it with an HMAC of the key exchange under
`Argon2i(code)`, so a third party on the path cannot sit in the middle without the code, and guessing it offline costs 2^40 Argon2
runs. Binding: the host listens on all interfaces only when hosting is chosen (Windows will ask about the firewall once, for the
program); tests bind to 127.0.0.1.

**Network layer (built by lane OV2, 2026-11-02): [netcore.md](netcore.md)** has the protocol as built (the handshake's proofs and
keys, the sealed frames, the messages), the lockstep's details, the API for the session and the Versus tab, the `--net-*` test hooks
and the loopback results.

**Router port mapping (built by lane OV4U, 2026-11-02): [upnp.md](upnp.md)** has the UPnP module the Host panel calls
(`port_upnp_start`/`_poll`/`_stop`, miniupnpc 2.3.3), its failure reasons (no router, port taken, refused, double NAT and
carrier-grade NAT) and its mock-router tests. The player's help for forwarding a port, double NAT and the VPN route is
[online-connect.md](online-connect.md).

## 4. Same game, same mods (question 4)

The owner asked for MD5 at first. **Ruling (owner, 2026-11-02): SHA-256.** It costs the same here and has no known collisions, so a
"same hash" is never in doubt. MD5 collisions are cheap to make, which matters for files a player could prepare. The port already has
SHA-1 (`port_dol_data.c`); SHA-256 is about 120 lines next to it.

**What is hashed (the session manifest)**, exchanged right after the handshake. Each line is compared and named on a mismatch:

| Line | Content | Source today |
|---|---|---|
| program | version string and a build id (the SHA-256 of the executable, computed once at start) | `--version`; new |
| disc | SHA-256 of the whole decoded image, cached in the user folder by path, size and modification time (the first time takes a few seconds, like `--verify-disc`); also "retail" when it matches the redump hash | `port_disc.c` already hashes the whole image with SHA-1 for `--verify-disc`; `port_dol_data.c` hashes main.dol and every table (`port_doldata_sha1`, `changed`) |
| tables | the per-table hashes of the decoded main.dol tables, after the mods' data (a toolkit disc and a data mod that give the same tables still differ in `disc` and `mods`, which is fine: a stricter check never lets a different game through) | `port_dol_data.c` |
| mods | for each enabled mod in load order: name, version, and the SHA-256 of every file under its folder (sorted relative paths), cached the same way | `port_mods.c` scan and index (`port_mods_index_info`) |
| settings | `effects.mode`; mods enabled; the cheats (versus forces them off; the line says so); the session's own rules (R1-R12) | `port_settings.c` |
| platform | `windows` / `linux` (refused when different, until cross-play is tested) | |

**Mismatch message** (both PCs, before any team is picked):

```
Cannot start: the two games are not the same.
  Mods: "Dark Duel Pack" 1.2 on Host, 1.1 on Guest (files/Model/MONSTER.MRG/042.dat differs)
  Mods: "New Arenas" is on Guest only
  Effects: Host runs the effect modules, Guest has them stubbed (Settings > Enhancements > Effects)
  Disc: the same retail disc (USA, GYFEA4)
[Copy details]   [Back]
```

The "Copy details" text holds both manifests, so the players can compare them in a chat.

### Manifest (built 2026-11-02, lane OV3)

Code: `src/port_sha256.c/h`, `src/port_manifest.c/h` (build, cache, message), `src/port_manifest_compare.c` (comparison, Copy details
text), `src/port_menu_versus_check.cpp/h` (the panel), the cheat lock in `src/port_cheats.c/h`; self test
`src/port_selftest_manifest.c` (60 checks; the disc line's two whole-disc reads, about 18 s, run only with
`PORT_SELFTEST_MANIFEST_DISC=1`).

**SHA-256.** FIPS 180-4, init/update/final, one call, hex. On x86-64 CPUs with the SHA extensions (CPUID 7:EBX bit 29; AMD Zen,
Intel Goldmont and Ice Lake on) the block function uses them: 1,470 MB/s against 268 MB/s for the portable code on a Ryzen 7 5700X3D.
The self test runs the NIST vectors through both paths and compares them on 64 MB. The lobby's commit-reveal (section 5) can use the
same calls.

**Lines** (each compared on its own and named on a mismatch):

| Line | Value | Notes |
|---|---|---|
| program | `PORT_VERSION_STRING` (`git describe`) and the SHA-256 of the running executable | the executable's hash goes through the cache |
| platform | `windows` / `linux` / `macos` | refused when different (cross-play not in version 1) |
| disc | SHA-256 of the whole decoded image, its decoded size, `retail` or `other` | retail = the redump.org SHA-1 and size of `--verify-disc`, computed in the same pass. The owner's own image is `other` (its main.dol is retail, its SHA-1 is not redump's). A toolkit-edited image is fine as long as both players have the same one |
| table | per table of the disc's main.dol (`port_dol_data.h`, 17): the SHA-256 of the bytes the decoder reads, `retail` or `changed` | covered by the disc line; they say *which* table differs |
| mods | the mod loader on or off, and the number of enabled mods | `off` only changes the wording of a mod line (no mods on both sides is the same game, loader on or off) |
| mod | per enabled mod of the live set, in load order: folder name, title, version, the SHA-256 over its files, file count and bytes | matched by folder name |
| file | (detailed form only) per file of the mod before it: SHA-256, size, relative path | for "files/... differs" lines |
| setting | key, label, value | see below; the session layer adds its own rules with `port_manifest_set_setting` |

**Mod digest.** For every file under the mod's folder, in byte order of the relative path (`/` separators): the path, a NUL, the size
as 8 bytes big-endian, the file's own 32-byte SHA-256. Left out: names starting with a dot (the loader skips them too), `Thumbs.db` and
`desktop.ini` (the system writes them, the game never reads them). A file that cannot be read hashes as zeros and the build reports it.

**Gameplay settings in the manifest:**

| Key | Why |
|---|---|
| `effects.mode` (`c` / `stub`) | stub ends every effect at once and shortens every action (section 1, measured) |
| `effects.stub_list` (`PORT_EFFECT_STUB`) | modules forced back to the stub change the timing of those actions the same way |
| `effects.force_b` (`PORT_FX_FORCE_B`) | draws one module in place of another: another module's length |
| `cheats` (`off`, `off (locked)`, `on`) | cheats change hit points, energy, experience and the map clock; only `on` on either side is a mismatch |

Left out, with the reason: everything presentation-only (window, fullscreen, aspect, HUD anchoring, backend, frame rate, VSync,
interpolation, frame generation, MSAA, filter, volume, mute: section 1 measured them identical), key and pad bindings and deadzones (the
clamped `PADStatus` is what the lockstep sends), the mouse, the menu's own settings, `mods.*` (the mod lines cover the result),
`card.dir` and `disc.path` (the disc line covers the image). **Not in the manifest, for OV1/OV4:** fast forward and `PORT_TURBO` change
how many ticks run per frame, not what a tick does; the lockstep has to hold them off during a session (a tick cannot run before the
other side's input). `input.card_jumps` moves the Team Make Up grid directly from the keyboard (not through the pad): harmless while
teams are picked locally and exchanged by commit-reveal, but it must not act on a screen that runs in lockstep.

**Message.** UTF-8 text, one line per entry, fields separated by tabs (a tab, CR or LF inside a value becomes a space), lines in this
order: `FKMANIFEST 1`, `program`, `platform`, `disc`, `table` x17, `mods`, `mod` (each followed by its `file` lines in the detailed form),
`setting` x n, and last `end <SHA-256 of every byte before this line>`. A damaged or cut message is refused; a message of another
format (`FKMANIFEST 2`) parses to its format alone, and the comparison then says only "different releases". Sizes measured: compact
2,141 bytes with two small mods (about 1.9 KB plus about 160 bytes per mod); detailed 2,671 bytes (plus about 100 bytes per file).
Parsing limits: 4 MB per message, 128 mods, 100,000 files per mod.

**Cache.** `hash_cache.txt` in the cache folder (`port_paths_own_cache_dir()`: `cache/` in the game's folder since 2026-11-18, the per-user
folder when that cannot be written; `--cache-dir` / `PORT_CACHE_DIR` move only the shader caches), tab separated: `F` entries
(a file: SHA-256, size, modification time in ns, path) and `D` entries (a disc image: SHA-256, size and time of the image file, decoded
size, retail flag, SHA-1, path). An entry counts only when path, size and time all match; written whole to `.tmp` and renamed. A
`--verify-disc` run stores its result there too. Measured on the owner's image (1.46 GB ISO on F:): the first disc line 9.4 s (the
SHA-1 at 185 MB/s is now the slow half; the SHA-256 alone would be about 1 s), from the cache 0.4 ms; two small mods and the
executable 18 ms the first time, nothing read the second time.

**Comparison** (`port_manifest_compare(mine, theirs, other_name, &diff)`): one sentence per difference, grouped by area (Release,
Program, System, Disc, Mods, Settings), at most 48 lines plus a count. Examples from the self test: "The other player's mod "Test ModA"
is version 1.2, yours is 1.1.", "Mod "Test ModB" is enabled only on your side.", "Mod "Test ModA": files/Model/042.dat differs (21 bytes
on your side, 12 on the other player's).", "The mods are in a different load order: yours "A", "B"; the other player's "B", "A"
(Settings > Mods).", "Battle effects: you run the effect modules (c), the other player has them turned off (stub) (Settings >
Enhancements > Battle effects).", "The disc's Monsters table differs (retail on your side, edited on the other player's)."

**API for OV2 (the handshake).**

- After the version/build-id handshake, each side sends its compact manifest (`port_manifest_serialize(m, 0, &size)`, about 2 KB plus
  160 bytes per mod; a reliable message, fragmented by the transport if it is bigger than one datagram) and parses the other's with
  `port_manifest_parse` (untrusted input: it checks the closing hash and every field).
- Compare with `port_manifest_compare`. Same: go on to the lobby. Not same: both sides show the panel, nothing else happens. If a line
  is in the Mods area and both sides want the file names, either side may send the detailed form (`port_manifest_serialize(m, 1, ...)`)
  once on request; the comparison then names the files. A side that cannot parse the other's message reports "different releases".
- The manifest goes again whenever either side changes a mod or a setting while in the lobby (rebuild, then re-send; the cache makes a
  rebuild cheap).

**API for OV4 (the Versus tab) and OV1 (the session).**

- `port_manifest_local_begin()` when the Versus tab opens (builds on a thread of its own: the disc and the mods; the setting lines are
  read on the main thread). `port_manifest_local_poll(&m, &progress, msg, size)` each frame: 0 while building (progress 0..1, the disc is
  0..0.9), 1 ready (the setting lines refreshed at this call), -1 failed. `port_manifest_shutdown()` at exit (pc_main.c calls it).
- `port_menu_versus_check_draw(mine, theirs, &diff)` draws the panel inside the caller's window; it returns 1 on the frame Back was
  pressed. Copy details puts `port_manifest_report` (the lines and both detailed manifests) on the clipboard.
- `port_manifest_set_setting(m, key, label, value)` for the session's own rules (rounds, timer, ...).
- `port_cheats_lock("off in online versus")` when the session starts, `port_cheats_unlock()` when it ends (calls nest). Locking turns
  every cheat off; while locked, turning them on is refused, the Cheats tab shows the reason and greys the switch, the menu bar's item is
  greyed, and the manifest's line reads `off (locked)`. Unlocking leaves them off.
- Developer test: the Developer tab's "Online versus: game check (test)" section (only with `--developer`) builds this game's check and
  shows the panel against a simulated other player (11 cases); `--menu-script vscheck=<case>` does the same from a script.

## 5. Anti-cheat (question 5)

Both PCs simulate the whole battle and compare state hashes, and every decision goes through the game's own menu. That leaves
little to cheat with, but a peer-to-peer game cannot prove the other program is honest: **a modified client can send the right
hashes for the manifest and the state while it shows its own player more than the game would.** The defences below catch
accidents and casual cheating. They do not stop a determined one; kernel anti-cheat is out of scope.

| Threat | Defence | Cost | What remains |
|---|---|---|---|
| Memory editing (HP, cards, energy, rolls) | the L hash every 30 ticks: an edit on one PC desyncs at once; the round stops, the log is kept | small (lane OV2) | none for edits that change the battle |
| A modified exe, disc or mods | the manifest; the state hash catches any difference that changes the battle | small | a client that lies about its manifest but simulates honestly gains nothing; one that simulates dishonestly desyncs |
| Steering the random numbers | commit-reveal seed: each side sends `SHA-256(nonce)`, then both reveal; the seed is `SHA-256(host nonce ‖ guest nonce)` and sets both generators at the round start. Neither player picks it, and the host cannot re-roll | tiny | a modified client could predict the rolls (it knows the seed and the state), for example to choose the turn with the best roll. That is inherent in any game where both machines simulate |
| Illegal decisions (a disabled command, a used-up card, a bad target) | impossible by construction: decisions are pad input through the game's own menu on both PCs | none | none |
| Peeking at the other team before both are locked in | commit-reveal team picks: each sends `SHA-256(team record ‖ nonce)`, the teams are revealed only after both commits | tiny | none (R10's between-round changes use the same commit) |
| Seeing the other's menu browsing during a battle | (option) hide the remote side's menu rows (section 6) | small | a modified client sees everything: the state is on both PCs |
| Stalling | per-turn timer (option, for example 60 s in the menu; at expiry the game's own Wait command is entered as that player's pad) and a lockstep stall timer: "Waiting for <name>…" after 0.5 s, "<name> is not responding" with [Keep waiting] [Claim the win] after 30 s | small | |
| Disconnect abuse (quit when losing) | disconnect = forfeit of the round in progress after the stall timer; the series result is recorded locally with "disconnected" | small | the series record is local; nothing stops a player lying about it to others |
| Packet tampering or injection by a third party | the encrypted, authenticated transport (section 3) | small | none |
| Replays and disputes | the input log (both pads per tick, 1 KB/s) plus the seeds and the manifest are a complete replay: a "save replay" button and a `--replay <file>` run that plays the match back on the same build | medium (lane OV5) | built (OV5, versus-online.md "Replays"): 85 B/s for two computers, every hash reproduced |
| The Cheats tab | forced off for the session and shown greyed out with "off in online versus"; the manifest says so | tiny | |

## 6. The guest's view (question 6)

The simulation is the same on both PCs: side 0 is the host and side 1 the guest. What the guest sees:

- **HP plates:** side 0's at the bottom, the guest's own at the top.
- **The camera grid** is fixed in the world, and the command camera frames the acting monster from side 0's end of the arena.
- **The result windows and jingles** are player 1's (R9, D4).
- **The menu** is drawn for `menu_actor`, whoever it is. The guest sees its own menu correctly, and each player sees the other's
  cursor during the other's turn.

**Version 1: accept it as is** (as the local study does for player 2), with a "You are the top side" banner at the battle intro.
The pad works the same for both: D-pad steps, A picks.

**Later, presentation only.** None of this may touch the simulation or the L hash:

1. **Plates swapped** for the guest: a draw-time side swap in the HUD draw (a decomp hook in `battle_draw_hud`'s plate placement,
   D7). The HUD draw functions read state and must not write it; check each one before the hook.
2. **The camera mirrored** for the guest: the 3D pass with the view turned 180 degrees about the arena centre, at draw time in the
   port's display layer (as frame generation already edits matrices).
   - Risk: the arenas may be built for one viewing direction (back walls or sky missing); check each of the 19 arenas.
   - The cursor directions would then be reversed for the guest: the port would have to swap left and right in the guest's
     pad *before* it is sent, which is input remapping, allowed.
3. **The remote menu hidden** (option, R-question 3): draw "<name> is choosing…" instead of the remote side's menu rows. This is
   a draw-time skip in `battle_draw_action_hud` for the remote side (D8).
4. **The win screen with names** (R9, D4) replaces player 1's exp windows for both.

**Status (lane OV6, 2026-11-03; details in [versus-online.md](versus-online.md) "The view"):**
1. Done: the decomp's `battle_view_side_hook` (D7, DVSVIEW) and the Versus setting **Show my side at the bottom** (on by default):
   the guest's plates, status icons, command banner and START summary are drawn in side 0's places.
2. Done, a setting (**Turn the arena for the guest**, on by default): the 3D pass is turned by the GX wrappers (W = V R V^-1 on
   every model-view and normal matrix and light under the 3D camera, the shadow lookup corrected), and the guest's left and right
   are swapped before its pad is sent in the camera-grid and target phases. All 19 arenas look right from the other end (no missing
   wall, sky or face). The damage numbers, the GUARD/WIN/LOSE popups and the target markers, which the game projects to 2D from its
   own camera, follow the turned view through the decomp hook D9 (`battle_screen_view_hook`, decomp d724e027). Left as they are:
   the model and shadow-caster culling and the depth sort still use the unturned view (nothing seen missing), and the effect
   modules' own projections were checked only by the survey's attack pictures.
3. Done (OV4, and DVSVIEW for the pointing hand: hidden while the remote side chooses, shown during its action).
4. Done: D4 (`battle_skip_results_hook`, 1 in every online battle on both PCs) and the port's Player 1 / Player 2 win screen. There
   is no name hook: in scene 3 a marshal's name appears only in side 0's experience window, which D4 removes, so the players' names
   are on the port's own screens.

## 7. Session flow (question 7)

**Built (lane OV4, 2026-11-02): [versus-online.md](versus-online.md)** has the session process, the Versus tab, the session messages,
the commit-reveal picks and seeds, the agreed round-start ticks, the disconnect and stall handling, the test hooks and the loopback
results. Differences from the sketch below: [Save replay] came with OV5 (versus-online.md "Replays"); the end screen is the Versus tab's panel; a round's own random
states come from that round's seed commit-reveal (the stat rolls from the series' first one). Lane OV4W (2026-11-02) wired the Try
UPnP checkbox (OV4U's module; the router's internet address is listed first once mapped) and added [Keep waiting] / [Claim the win]
after the 30 s stall timeout (step 9).

```
Settings > Versus > Online -------------------------------------------------
 (o) Host a match     ( ) Join a match
 Host:  Port [7777]  [x] Try UPnP      Your address: 203.0.113.7:7777 (UPnP ok)
        Join code: KQ7M-XR2D            [Start hosting]        Waiting for a guest…
 Join:  Address [________________:____]  Join code [____-____]  [Connect]
 Your name [Yugi______]   Input delay [Auto v] (now 3 ticks, 62 ms)
---------------------------------------------------------------------------
```

0. **Session process.** Choosing Online versus restarts the program into a clean session (section 2, "Round start"); the screen
   above is the first thing it shows.
1. **Connect.** Handshake: key exchange and join code, then the manifests. A mismatch shows the message of section 4; then the RTT
   is measured and the input delay set.
2. **Rules (host).** The rules screen of versus-mode.md section 4 with R1-R12: monsters, Gods and fusions toggles, the levels, the
   cards, the series format, the arena rule, the time of day, the stalemate cap, who may change between rounds, the per-turn timer.
   The guest sees them read-only and presses [Accept] or [Leave].
3. **Blind team picks.**
   - Both pick a marshal, three monsters and up to three cards each in the same ImGui team panel.
   - [Lock in] sends the commitment, and "Opponent: locked in" shows when theirs arrives. Then both teams are revealed.
   - The stat rolls are made once with the shared seed. Both PCs roll both teams in the same order, so they get the same
     `MonsterRoster`s. In a mirror match the same roll is copied to both sides.
4. **Round start.**
   - The host proposes "round K starts at lockstep tick T" and the guest acknowledges; the seed reveal happens here.
   - At tick T both PCs, from the debug-menu root, snapshot `g_game` (first round only) and write the canonical session `GameData`
     (both teams, the switches 0/0, the arena, the time).
   - They set `HSD_Rand` and `rand` from the seed and push scene 3.
   - From here every tick is in lockstep, including the battle's loading and the results.
5. **Battle.** Each player commands their own monsters with their own pad. Flee concedes the round (R7). The stalemate cap (R8, D3)
   ends a battle after N queue rounds by score. The desync check runs every 30 ticks.
6. **Round end.** `battle_get_winner`, the scores, fled and out are read at the root (as the local probe does). A draw is replayed
   once and then counts for nobody (R4).
7. **Between rounds** (R10): the team panel again for both players, or the loser only, with commit-reveal again.
   ```
   Round 2 of best of 3 -- Yugi leads 1-0 (round 1: 2862-2112, both alive)
    Your team: [Change monsters]   Opponent: changing…          [Ready]
   ```
8. **The end.**
   ```
   ===================  Yugi wins 2-1  ===================
     Round 1  Yugi   2862 - 2112  Kaiba  (score)
     Round 2  Kaiba  KO               (all of Yugi's monsters down)
     Round 3  Yugi   fled              (Kaiba fled)
   [Rematch]   [Change rules]   [Save replay]   [Leave]
   ```
   Rematch keeps the connection and goes back to step 2 (the host) or step 3.
9. **Disconnect.**
   - During a battle: the stall timer, then forfeit of the round. (Built: a lost connection forfeits the series after the 10 s grace
     timer; a live connection that sends nothing for 30 s shows [Keep waiting] / [Claim the win], and a claim forfeits the series for
     the silent player, owner answer 2026-11-02; versus-online.md "During a battle".)
   - Between rounds: the series ends ("<name> left").
   - The session layer restores the snapshot of `g_game` and goes back to the title in every case. Nothing on the path can save
     (versus-mode.md section 1).

## 8. Decomp changes (question 8)

All `#ifdef TARGET_PC`, with the console build keeping its literal code, so matching is unchanged. Each is described here, not made:
the orchestrator makes them in the decomp repository and moves the port's pin.

| # | Where | Change | For |
|---|---|---|---|
| D1 | `battle.c` `battle_turn_step` (4 reads), `battle_update` (3 reads) | `BATTLE_PAD(side)` = `port_battle_pad(side)`; the shared reads through `game_pad_query_ports(port_battle_pad_mask(), …)` (versus-mode.md section 7) | local and online |
| D3 | `battle.c` `battle_can_continue` | `if (port_battle_force_end()) return 0;` | stalemate cap R8 |
| D4 | `battle.c` phases 0x81-0x82 | `if (port_battle_skip_exp_windows()) { … go to 0x83 }` and no side-0 jingle | R9 win screen |
| D6 | none needed | the per-tick input enters below `PADRead` in the port | |
| D7 (later) | `battle.c` HUD plate placement in `battle_draw_hud` | `side ^ port_battle_view_side()` for the plates only | mirrored guest view |
| D8 (option) | `battle.c` `battle_draw_action_hud` / the menu rows | `if (port_battle_hide_menu(side)) { draw nothing }` | hidden remote menu |
| D9 (OV6; decomp d724e027) | `battle.c` `battle_popups_draw` and the target markers of `battle_draw_hud` (phases 0x13-0x16): the two `view = HSD_CObjGetViewingMtxPtrDirect(cam_get_cobj(0))` | `view = battle_screen_view_hook != NULL ? battle_screen_view_hook(view) : view` (the port answers V R, its own copy, on the turned guest) | turned guest view: the popups and markers over the turned monsters |

D2 (Team Make Up pads) is local only. D5 (the decision hook before `battle_ai_choose`) is **not needed** with lockstep, and is dropped.

## 9. Lane plan, online first (question 9)

| Lane | Kind | Content | Size |
|---|---|---|---|
| OV1 VSCORE | port + D1, D3 | the shared core of versus-mode.md L1: the session (`g_game` snapshot and restore), the team build from a record with one shared roll, the computer switches, the round loop from the debug-menu root behind an opaque backdrop, result capture, `port_battle_pad`, the stalemate cap; `port_game_rand.c` as MSL's generator for good; the session process (`--versus-online`); the per-round reset of what an earlier battle leaves (optional, item 2 of section 2's round start); the determinism self test (round 1 against round 2 from one seed, and the L hashes of a fixed AI battle against stored values) | medium |
| OV2 NETCORE (built, [netcore.md](netcore.md)) | port | ENet and Monocypher in CMake (Windows and Linux); handshake with join code; the lockstep loop in `port_loop.c` (stall, input delay, the buffer under `port_PADRead`); the hash exchange and the desync stop; the stall and disconnect timers; `--net-host`/`--net-join` test hooks on 127.0.0.1; a self test with two instances on loopback (AI vs AI and scripted pads, hashes compared) | medium-large |
| OV3 MANIFEST | port | SHA-256; the program, disc (cached), tables, mods and settings lines; the mismatch screen; Cheats forced off in the session | small-medium |
| OV4 VSONLINE | port (ImGui) | the Versus tab's online part: host and join, the rules screen (R1-R12), blind picks with commit-reveal, between rounds (R10), draws (R4), the end screen with names (R9), rematch; UPnP (miniupnpc) | medium-large |
| OV5 REPLAY (built, versus-online.md "Replays") | port | input log and seeds to a file, `--replay`, the desync report | small-medium |
| OV6 VIEW (later) | port + D4, D7, D8 | the win screen instead of the exp windows, swapped plates for the guest, the hidden remote menu, the mirrored camera study | medium, some risk |
| OV7 RENDEZVOUS (optional) | port + a server | hole punching and relay fallback; only if the owner will run a server | medium |
| OV8 CROSSPLAY (optional) | port | fdlibm from the decomp for the game's float functions; a Windows-against-Linux lockstep test | small-medium |

Order: OV1 first (it is also local versus' L1), then OV2 and OV3 in parallel, then OV4. Local versus (L2-L5) can follow on the same
layers, because D1 serves both. D1 and D3 go to the decomp repository before OV1 merges.

## 10. Risks

- **Divergence in code not exercised by the probe:** summons, God arenas, cards with random effects, status effects, fusion, every
  effect module. The probe battles used basic attacks and a few specials. OV2's loopback self test should soak AI-vs-AI series on
  every arena with many teams, comparing hashes.
- **History in the process:** state an earlier battle leaves changes the length of the next intro (measured). The fresh session
  process (section 2) must cover every such state; anything missed shows as a desync at the first round, so
  OV1's self test runs round 1 against round 2 from one seed.
- **Floats across machines:** the same exe on different x86-64 CPUs gives the same IEEE results for `+ - * / sqrt`. The host math
  library's transcendental functions may pick CPU-specific code paths (the Windows CRT has FMA3 paths; `_set_FMA3_enable(0)` turns
  them off). Untested on two different PCs. The hash check would detect it, and OV8's fdlibm removes it.
- **The sound driver:** if a sound's end ever gates a battle phase, its own `sd_rand` (seeded from the host clock) could change a
  length. Not seen in the probe (muted and unmuted runs were not compared); check in OV2.
- **Port layers that write game state at tick time:** today the props (map only), the card-menu jumps (card menu only), the cheats
  (forced off) and the mouse hover (title only). Any new one must be covered by the lockstep (driven by input) or off in a session.
- **NAT:** direct connections fail behind CGNAT without a VPN; only a relay solves that for everyone.
- **A lost packet stalls both games** (reliable channel). At 30 ticks per second and 3 ticks of delay a short loss is invisible;
  a bad line shows "Waiting…" often.
- **The guest's view is player 1's.** Acceptable for version 1 by R9 and R11's spirit, but it is the first thing a guest will notice.
- **The debug menu as the root:** as in the local study, it must stay hidden and unreachable during a session.

## 11. Open questions for the owner

1. ~~MD5 or SHA-256~~ **Answered (owner, 2026-11-02): SHA-256** for the manifest and the commit-reveal hashes.
**Answered (owner, 2026-11-02: "use your recommendations"):**

2. **Version 1 connection:** direct IP with UPnP (OV4) and the VPN route documented; a rendezvous and relay server (OV7) only later, if
   the owner will run one.
3. **The remote player's menu:** hidden behind "choosing…" (D8, `battle_hide_menu_hook`).
4. **Per-turn time limit:** set by the host in seconds (0 = off), counted in logic ticks from the moment the command menu opens; when
   it runs out the monster takes Wait through the game's own path (D9, `battle_turn_timeout_hook`).
5. **Disconnect rule:** after a short grace timer, a disconnect forfeits the series.
6. **Cross-play Windows-Linux:** not in version 1 (OV8 later).
7. **Replays:** saved by default for every online match, the last few kept (OV5: built; `versus.replays_kept` 20, [Save replay] keeps one).
8. **The guest's camera and plates:** unmirrored in version 1; OV6 later.

## Probe (not merged: kept on the local branch `parked/onlinevs-probe`, commits marked "probe")

- `src/port_detprobe.c`, `src/port_detprobe.h`: the per-tick hashes and the turn log, `PORT_DETPROBE=<log>`,
  `PORT_DETPROBE_SEED=<hex>`, `PORT_DETPROBE_RSEED=<hex>` (`rand`'s seed alone), `PORT_DETPROBE_SAMESEED=1` (every round from
  the same seeds), `PORT_DETPROBE_SEEDAT=battle` (seeds set again at the battle's first tick), `PORT_DETPROBE_FLUSH=1` (the monster
  sound groups released before each round), `PORT_DETPROBE_DUMPG=<t>` (`GameData` to a file), `PORT_DETPROBE_IDLE=<n>` (idle n
  frames at the debug-menu root before the first battle; in `port_mission_select.c`). `W` lines log the intro's load wait (queued
  requests, the sound groups, each monster's fade).
- `src/port_game_rand.c` with the rename in `include/port_prelude.h`: `rand`/`srand` of C code, MSL's generator under the probe,
  the host's otherwise.
- The local study's probe (`port_versus_probe*.c`, cherry-picked from `parked/versus-probe`) builds the teams and runs the rounds.
- Scripts: `decomp/build/cw/worker_tools/onlinevs/` (`run.sh NAME FRAMES [args]`; `cmp.py A B [--self]` compares per tick, `--self`
  round 1 against round 2 of one log; `turns.py A B [--attacks]` compares the turn logs without timing; the batches of this study).
