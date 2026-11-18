# Online 1v1 versus: design

The design of online versus: why it works by per-tick input lockstep, how the two programs connect and check that they run the same
game, and what each player sees. The built layers are documented with their code: the versus core (session file, team build, round
loop, result capture, the hooks, the state hash, MSL's `rand`) in [versus-core.md](versus-core.md), the network layer in
[netcore.md](netcore.md), the lobby, the Versus tab and replays in [versus-online.md](versus-online.md), router port mapping in
[upnp.md](upnp.md). The rules (R1-R12) and the decomp hooks D1-D4 come from [versus-mode.md](versus-mode.md).

**In short: per-tick input lockstep.** The battle is deterministic on the PC port: the same start state and the
same pad input give a bit-identical battle on every tick, across processes, window sizes, aspect modes, frame rates with frame
generation, D3D12 and Vulkan, real-time and unpaced runs, and the settings menu open. It is *not* deterministic per decision: the
time a player spends in the command menu changes the next damage roll (two random draws per tick from the retrace callback), so
sending one decision per monster turn would desync. Both PCs therefore run every tick with both
players' pad input, a few ticks late. The guest plays side 1 through the game's own menu with its own pad, routed by D1, the
same change local versus needs. Both PCs must also start every round from the same history: state left by an earlier battle shortens
the next battle's intro wait, which shifts the stream. A fresh session process gives that. Version 1 needs no relay: the host opens a UDP port (port forwarding or UPnP), ENet carries the inputs, and Monocypher encrypts and
authenticates them with a join code. Both games compare a manifest (build, disc, mods, settings) before the match and a state
hash every second during it.

## 1. Determinism

A per-tick probe (hashes of the battle's logic, of the camera and HUD parts of `BattleState`, of `GameData`, and both random states,
written every tick of AI-against-AI and scripted two-human battles) compared runs against an unpaced baseline. What it showed:

- **Identical on every tick:** a second process; another window size and aspect (Hor+ 3D, widened culling); Vulkan against D3D12;
  the settings menu open for most of the battle (it blocks the pad; AI turns need none); unlimited frame rate with frame generation;
  real-time pacing against unpaced; a different `rand()` seed with the same `HSD_Rand` (everything but `rand`'s own state); two
  humans commanded by the same script, run twice; 600 against 1,200 idle ticks at the debug-menu root before round 1.
- **Different, as expected:** another `HSD_Rand` seed (from tick 0, the stat rolls of the team build); `--effects stub` (from the
  first attack: the effect modules decide how long an action lasts, so they decide the battle).
- **Different, and why lockstep is needed:** the same decisions made with different menu timings (A every 8, 20 or 45 ticks) give
  different damage rolls for the same attack, because every tick in the menu advances `HSD_Rand` by two.
- **Different, and why each round needs the same history:** round 1 pushed while the boot's own loads still run (the transition
  takes 105 ticks instead of 30); two rounds in one process from the same seeds (round 2's intro ends 97 ticks earlier: in round 1
  the six monsters fade in one after the other, 16 ticks each, and the intro waits for every one; in round 2 the models are resident
  and the wait ends almost at once). Releasing the monsters' sound groups or setting the random states again at the battle's first
  tick does not remove it.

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
  "Round start"; the versus core also empties the battle's model slots before every round, versus-core.md "The per-round reset").
- **Pointers.** `GameData` holds the army slots, whose `def`/`roster`/`marshal_def` members are pointers. A raw hash of it is the
  same for every run of one build and different between builds, so the hash that is exchanged uses a pointer-free view
  (`port_state_hash.c`), never raw memory.
- **Window minimised, Aurora paused, the game's own pause:** the loop does not run a tick at all (the game's pause, on the map
  only, runs no logic). Nothing advances, so a pause cannot shift the stream. Online, it stalls the other player (section 2).

### The random generators

| Generator | Who draws it | Per tick or per frame |
|---|---|---|
| `HSD_Rand` (`random.c`: `x = x * 214013 + 2531011`, never seeded, starts at 1) | `vi_retrace_callback` once per retrace (2 per tick); every battle roll (hit, dodge, damage spread, specials, status, flee, the AI's 1-in-N choices, the queue); `battle_mon_anim` (an idle animation's frame, per tick while a monster stands); `battle_setup_models`, `battle_cam_setup`, `battle_build_arena` at set-up; HSD's particle bytecode and generator (`bytecode.c`, `generator.c`); the stat growth of the team build (`roster_grow`, 524 draws for the two teams plus the load) | per logic tick only |
| `rand()` (MSL: `x = x * 1103515245 + 12345`) | `vi_retrace_callback` once per retrace; the effect modules (981 call sites, the only generator they use); the map's sparks (`map.c`) | per logic tick only (effects update and draw inside the tick) |
| the sound driver's `sd_rand` (seeded from `OSGetTick()` in `sd_init`) | sound only | the audio clock |

`HSD_Rand` is drawn twice in most ticks, three times while an attack runs (phase 0x1A: the animation roll) and 4 to 9 times at turn
starts and decisions (the AI's rolls, the hit roll, the damage). **No draw comes from the renderer, the HUD or the camera outside the
tick**, and the effect modules never touch `HSD_Rand`.

`rand()` matters only through the effects: the seed test shows that the stream does not reach the battle's logic in the battles
tried. The host's `rand` is per thread in the Windows CRT and global in glibc (any library on another thread could advance it), and
its algorithm differs between Windows and Linux. So all C code's `rand` is the MSL generator (`port_game_rand.c`): the console's
own, the same on both systems, and nothing outside the game shares it.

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

## 2. Sync model: per-tick input lockstep

**Chosen: input lockstep with a fixed input delay.** Both PCs run tick N with the host's and the guest's pad status for tick N.
Each PC sends its own pad for tick N + D while it runs tick N (D = the input delay, 3 ticks = 100 ms by default; set at the session
start from the measured round-trip time, `D = ceil((RTT / 2 + jitter) / 33 ms) + 1`, at most 8). When the other player's pad for the
next tick has not arrived, the PC does not run the tick: it waits, like the suspended path of `port_loop.c`, and shows "Waiting
for <name>…" after half a second.

**Rejected: one decision per monster turn.**

- The same decisions taken at three menu cadences got three different damage rolls. Every tick in the menu advances `HSD_Rand`
  by two.
- The waiting PC cannot reproduce the decider's ticks either. The HUD fades run differently for a computer side and a human side
  (`battle_update`: `hud_hold = 0xA` only when `ai != 0`), phase 0x12 waits on those fades, and phase 0x17 places the camera only
  for a human. Treating the remote side as "computer" with D5 would change the timing, and so the stream.
- Patching the random state into every decision (the host sends its RNG state) lets the host steer the rolls, and it still leaves
  the HUD, camera and animation state apart.

**What lockstep gives:**

- **Exact replay of the game's own rules.** Every decision is made with pad presses through the game's own menu, so a disabled
  command, a used-up card or an invalid target is refused by the game itself (`snd_play(0x900A)`), on both PCs.
- **No decision format to define and validate.** A complete decision is all the presses between phase 5 and the action: the
  command button (A attack, Z special, X cards, Y information, L flee, R guard, B wait), the card row in phase 8, the target or the
  target side in phases 0x13-0x16, and the camera steps on the way, which are part of the state.
- **Latency.** 100 ms on menu cursors; nothing else is affected (the battle has no real-time input). Traffic is a few KB/s
  (netcore.md).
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

Lockstep keeps the two PCs together from the round start on. The round start must then be the same on both, and section 1 shows
that this takes more than the same teams and seeds: state left by an earlier battle shortens the next intro.

1. **A fresh session process.** "Online versus" restarts the program into a session (`--versus-online`; the same kind of boot
   as `--start-battle`: straight to the debug-menu root behind the versus screen, no title, no save loaded). The lobby, the picks
   and every round run in that process. Both PCs then share their whole history:
   - the boot, whose own loads end within the first ~600 ticks (the lobby waits for "no request queued" before it offers Start);
   - the same rounds in the same order.

   Idle time at the root does not matter (replays start at the first quiet root and reproduce every hash of matches whose
   lobbies idled for thousands of ticks). The process never touches the player's save, so the `g_game` snapshot and restore are a
   safety net only.
2. **A reset before every round.** The versus core empties the battle's model slots before every round after the first
   (versus-core.md "The per-round reset"), so every round loads and fades in its monsters as the first did.
3. **At lockstep tick T** (agreed by both PCs), both write the session `GameData`, set both random states from the shared seed,
   build both teams (the stat rolls come from the seed) and push scene 3. Every tick after that is in lockstep, including the
   battle's loading.

**Desync check:**

- Every 30 ticks each PC sends the logic hash of that tick (`port_state_hash`, a pointer-free view, plus `HSD_Rand` and `rand`). A
  different hash stops the round with "The games went out of step at tick N".
- Both keep the last 10 seconds of the input log and the hashes for a report; each PC also keeps the whole match as a replay and
  writes a desync report next to it (versus-online.md "Replays").
- The camera and the HUD are left out of the hash so a presentation option (section 6) cannot trip it.

## 3. Hosting and connection

| Option | What it needs | Works for | Running cost |
|---|---|---|---|
| **Direct IP and UDP port** | the host forwards one UDP port on their router (or both are on a VPN: Tailscale, ZeroTier, Radmin) and gives the guest the address | everyone who can forward a port; behind CGNAT (some mobile and fibre ISPs) only through a VPN | none |
| **UPnP IGD / NAT-PMP** (miniupnpc, BSD-3; libnatpmp, BSD-3) | the host's router allows it (on by default on many home routers) | adds the port mapping automatically; fails silently on many routers and never behind CGNAT | none |
| **UDP hole punching via a rendezvous server** | a small server both connect to first; it exchanges their public addresses and the join code | most home NATs (not symmetric NATs, about 10-20% of pairs) | runs a small server (a $5 VPS or a free tier), its domain, updates, logs that hold IP addresses (a privacy note) |
| **Relay** (TURN-like) | the same server forwards all game traffic | everyone | the bandwidth (1 KB/s a match: small), the uptime, and being in the path of every match |

**Version 1: direct UDP with UPnP as a convenience, and the VPN route documented.** It needs no server. A rendezvous with relay
fallback would be a version 2, only with someone to run the server; the protocol does not change for it.

**Library: ENet** (MIT; plain C; Windows and Linux; used by many ports). It gives reliable ordered channels over UDP, connection
set-up, timeouts and RTT measurement, and adds about 3,500 lines of C. The inputs go on the reliable channel, with a fast copy of the
last 8 ticks on an unreliable one so a lost datagram does not stall the lockstep (netcore.md).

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

**Built:** [netcore.md](netcore.md) has the protocol (the handshake's proofs and keys, the sealed frames, the messages), the
lockstep's details, the API and the `--net-*` test hooks. [upnp.md](upnp.md) has the UPnP module the Host panel calls, its failure
reasons and its mock-router tests. The player's help for forwarding a port, double NAT and the VPN route is
[online-connect.md](online-connect.md).

## 4. Same game, same mods

Right after the handshake both programs exchange a manifest (build, disc, tables, mods, gameplay settings), compare it line by line
and refuse the match with a message naming every difference. The hashes are SHA-256: MD5 collisions are cheap to make, which matters
for files a player could prepare. The comparison shows on both PCs before any team is picked, with a "Copy details" button whose text
holds both manifests, so the players can compare them in a chat.

### Manifest

Code: `src/port_sha256.c/h`, `src/port_manifest.c/h` (build, cache, message), `src/port_manifest_compare.c` (comparison, Copy details
text), `src/port_menu_versus_check.cpp/h` (the panel), the cheat lock in `src/port_cheats.c/h`; self test
`src/port_selftest_manifest.c` (the disc line's two whole-disc reads, about 18 s, run only with `PORT_SELFTEST_MANIFEST_DISC=1`).

**SHA-256.** FIPS 180-4, init/update/final, one call, hex. On x86-64 CPUs with the SHA extensions (CPUID 7:EBX bit 29; AMD Zen,
Intel Goldmont and Ice Lake on) the block function uses them, about five times faster than the portable code. The self test runs the
NIST vectors through both paths and compares them on 64 MB. The lobby's commit-reveal (section 5) can use the
same calls.

**Lines** (each compared on its own and named on a mismatch):

| Line | Value | Notes |
|---|---|---|
| program | `PORT_VERSION_STRING` (`git describe`) and the SHA-256 of the running executable | the executable's hash goes through the cache |
| platform | `windows` / `linux` / `macos` | refused when different (cross-play not in version 1) |
| disc | SHA-256 of the whole decoded image, its decoded size, `retail` or `other` | retail = the redump.org SHA-1 and size of `--verify-disc`, computed in the same pass. An image whose main.dol is retail but whose whole-image SHA-1 is not redump's is `other`. A toolkit-edited image is fine as long as both players have the same one |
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
`card.dir` and `disc.path` (the disc line covers the image). **Not in the manifest:** fast forward and `PORT_TURBO` change how many ticks
run per frame, not what a tick does; the lockstep holds them off during a session (a tick cannot run before the other side's input). `input.card_jumps` moves the Team Make Up grid directly from the keyboard (not through the pad): harmless while
teams are picked locally and exchanged by commit-reveal, but it must not act on a screen that runs in lockstep.

**Message.** UTF-8 text, one line per entry, fields separated by tabs (a tab, CR or LF inside a value becomes a space), lines in this
order: `FKMANIFEST 1`, `program`, `platform`, `disc`, `table` x17, `mods`, `mod` (each followed by its `file` lines in the detailed form),
`setting` x n, and last `end <SHA-256 of every byte before this line>`. A damaged or cut message is refused; a message of another
format (`FKMANIFEST 2`) parses to its format alone, and the comparison then says only "different releases". Sizes: compact about
1.9 KB plus about 160 bytes per mod; detailed about 100 bytes more per file.
Parsing limits: 4 MB per message, 128 mods, 100,000 files per mod.

**Cache.** `hash_cache.txt` in the cache folder (`port_paths_own_cache_dir()`: `cache/` in the game's folder, the per-user
folder when that cannot be written; `--cache-dir` / `PORT_CACHE_DIR` move only the shader caches), tab separated: `F` entries
(a file: SHA-256, size, modification time in ns, path) and `D` entries (a disc image: SHA-256, size and time of the image file, decoded
size, retail flag, SHA-1, path). An entry counts only when path, size and time all match; written whole to `.tmp` and renamed. A
`--verify-disc` run stores its result there too. The first disc line of a 1.46 GB image takes about 10 s (the SHA-1 is the slow
half), from the cache under a millisecond.

**Comparison** (`port_manifest_compare(mine, theirs, other_name, &diff)`): one sentence per difference, grouped by area (Release,
Program, System, Disc, Mods, Settings), at most 48 lines plus a count. Examples from the self test: "The other player's mod "Test ModA"
is version 1.2, yours is 1.1.", "Mod "Test ModB" is enabled only on your side.", "Mod "Test ModA": files/Model/042.dat differs (21 bytes
on your side, 12 on the other player's).", "The mods are in a different load order: yours "A", "B"; the other player's "B", "A"
(Settings > Mods).", "Battle effects: you run the effect modules (c), the other player has them turned off (stub) (Settings >
Enhancements > Battle effects).", "The disc's Monsters table differs (retail on your side, edited on the other player's)."

**In the handshake.**

- After the version/build-id handshake, each side sends its compact manifest (`port_manifest_serialize(m, 0, &size)`, about 2 KB plus
  160 bytes per mod; a reliable message, fragmented by the transport if it is bigger than one datagram) and parses the other's with
  `port_manifest_parse` (untrusted input: it checks the closing hash and every field).
- Compare with `port_manifest_compare`. Same: go on to the lobby. Not same: both sides show the panel, nothing else happens. If a line
  is in the Mods area and both sides want the file names, either side may send the detailed form (`port_manifest_serialize(m, 1, ...)`)
  once on request; the comparison then names the files. A side that cannot parse the other's message reports "different releases".
- The manifest goes again whenever either side changes a mod or a setting while in the lobby (rebuild, then re-send; the cache makes a
  rebuild cheap).

**API for the Versus tab and the session.**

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

## 5. Anti-cheat

Both PCs simulate the whole battle and compare state hashes, and every decision goes through the game's own menu. That leaves
little to cheat with, but a peer-to-peer game cannot prove the other program is honest: **a modified client can send the right
hashes for the manifest and the state while it shows its own player more than the game would.** The defences below catch
accidents and casual cheating. They do not stop a determined one; kernel anti-cheat is out of scope.

| Threat | Defence | Cost | What remains |
|---|---|---|---|
| Memory editing (HP, cards, energy, rolls) | the logic hash every 30 ticks: an edit on one PC desyncs at once; the round stops, the log is kept | small | none for edits that change the battle |
| A modified exe, disc or mods | the manifest; the state hash catches any difference that changes the battle | small | a client that lies about its manifest but simulates honestly gains nothing; one that simulates dishonestly desyncs |
| Steering the random numbers | commit-reveal seed: each side sends `SHA-256(nonce)`, then both reveal; the seed is `SHA-256(host nonce ‖ guest nonce)` and sets both generators at the round start. Neither player picks it, and the host cannot re-roll | tiny | a modified client could predict the rolls (it knows the seed and the state), for example to choose the turn with the best roll. That is inherent in any game where both machines simulate |
| Illegal decisions (a disabled command, a used-up card, a bad target) | impossible by construction: decisions are pad input through the game's own menu on both PCs | none | none |
| Peeking at the other team before both are locked in | commit-reveal team picks: each sends `SHA-256(team record ‖ nonce)`, the teams are revealed only after both commits | tiny | none (R10's between-round changes use the same commit) |
| Seeing the other's menu browsing during a battle | (option) hide the remote side's menu rows (section 6) | small | a modified client sees everything: the state is on both PCs |
| Stalling | per-turn timer (option, for example 60 s in the menu; at expiry the game's own Wait command is entered as that player's pad) and a lockstep stall timer: "Waiting for <name>…" after 0.5 s, "<name> is not responding" with [Keep waiting] [Claim the win] after 30 s | small | |
| Disconnect abuse (quit when losing) | disconnect = forfeit of the round in progress after the stall timer; the series result is recorded locally with "disconnected" | small | the series record is local; nothing stops a player lying about it to others |
| Packet tampering or injection by a third party | the encrypted, authenticated transport (section 3) | small | none |
| Replays and disputes | the input log (both pads per tick) plus the seeds and the manifest are a complete replay: a "save replay" button and a `--replay <file>` run that plays the match back on the same build (versus-online.md "Replays") | medium | |
| The Cheats tab | forced off for the session and shown greyed out with "off in online versus"; the manifest says so | tiny | |

## 6. The guest's view

The simulation is the same on both PCs: side 0 is the host and side 1 the guest. Without any presentation option the guest sees
player 1's battle: side 0's HP plates at the bottom and its own at the top, the camera grid fixed in the world and the command
camera framing the acting monster from side 0's end of the arena, the menu drawn for `menu_actor` (so each player sees the other's
cursor during the other's turn), and player 1's result windows and jingles.

The options below are presentation only: none of them may touch the simulation or the logic hash. Details in
[versus-online.md](versus-online.md) "The view".

1. **Plates swapped** for the guest (setting **Show my side at the bottom**, on by default): the decomp's `battle_view_side_hook`
   (D7) draws the guest's plates, status icons, command banner and START summary in side 0's places. The HUD draw functions read
   state and do not write it.
2. **The arena turned** for the guest (setting **Turn the arena for the guest**, on by default): the 3D pass is turned 180 degrees
   about the arena centre by the GX wrappers (W = V R V^-1 on every model-view and normal matrix and light under the 3D camera, the
   shadow lookup corrected), and the guest's left and right are swapped before its pad is sent in the camera-grid and target phases
   (input remapping before the send, so both PCs still run the same pads). All 19 arenas look right from the other end. The damage
   numbers, the GUARD/WIN/LOSE popups and the target markers, which the game projects to 2D from its own camera, follow the turned
   view through the hook D9 (`battle_screen_view_hook`). Left as they are: the model and shadow-caster culling and the depth sort
   still use the unturned view (nothing seen missing), and the effect modules' own projections are checked only by attack
   pictures.
3. **The remote menu hidden** (D8, `battle_hide_menu_hook`): the remote side's menu rows are not drawn while it chooses; the
   pointing hand is hidden while the remote side chooses and shown during its action.
4. **The win screen** (D4, `battle_skip_results_hook`, on in every online battle on both PCs): the port's Player 1 / Player 2
   win screen replaces player 1's experience windows. There is no name hook: in scene 3 a marshal's name appears only in side 0's
   experience window, which D4 removes, so the players' names are on the port's own screens.

## 7. Session flow## 7. Session flow

The built flow, with the Versus tab's screens, the session messages and the test hooks, is in [versus-online.md](versus-online.md).
The steps:

0. **Session process.** Choosing Online versus restarts the program into a clean session (section 2, "Round start"); the screen
   above is the first thing it shows.
1. **Connect.** Handshake: key exchange and join code, then the manifests. A mismatch shows the message of section 4; then the RTT
   is measured and the input delay set.
2. **Rules (host).** The rules of versus-mode.md section 9 (R1-R12): monsters, Gods and fusions toggles, the levels, the
   cards, the series format, the arena rule, the time of day, the stalemate cap, who may change between rounds, the per-turn timer.
   The guest sees them read-only and presses [Accept] or [Leave].
3. **Blind team picks.**
   - Both pick a marshal, three monsters and up to three cards each in the same team panel.
   - [Lock in] sends the commitment, and "Opponent: locked in" shows when theirs arrives. Then both teams are revealed.
   - The stat rolls are made once with the shared seed. Both PCs roll both teams in the same order, so they get the same
     `MonsterRoster`s. In a mirror match the same roll is copied to both sides.
4. **Round start.**
   - The host proposes "round K starts at lockstep tick T" and the guest acknowledges; the round's seed reveal happens here (the
     stat rolls come from the series' first seed).
   - At tick T both PCs, from the debug-menu root, snapshot `g_game` (first round only) and write the canonical session `GameData`
     (both teams, the switches 0/0, the arena, the time).
   - They set `HSD_Rand` and `rand` from the round's seed and push scene 3.
   - From here every tick is in lockstep, including the battle's loading and the results.
5. **Battle.** Each player commands their own monsters with their own pad. Flee concedes the round (R7). The stalemate cap (R8, D3)
   ends a battle after N queue rounds by score. The desync check runs every 30 ticks.
6. **Round end.** `battle_get_winner`, the scores, fled and out are read at the root. A draw is replayed
   once and then counts for nobody (R4).
7. **Between rounds** (R10): the team panel again for both players, or the loser only, with commit-reveal again.
8. **The end.** The series result per round (score, KO, fled), with Rematch, Change rules, Save replay and Leave. Rematch keeps
   the connection and goes back to step 2 (the host) or step 3.
9. **Disconnect.**
   - During a battle: a lost connection forfeits the series after the 10 s grace timer; a live connection that sends nothing for
     30 s shows [Keep waiting] / [Claim the win], and a claim forfeits the series for the silent player (versus-online.md "During a
     battle").
   - Between rounds: the series ends ("<name> left").
   - The session layer restores the snapshot of `g_game` and goes back to the title in every case. Nothing on the path can save
     (versus-mode.md section 1).

## 8. Decomp hooks

All `#ifdef TARGET_PC`, with the console build keeping its literal code, so matching is unchanged. Each is a hook pointer the port
sets for a versus session and clears after it (versus-core.md "The battle hooks").

| # | Where | Hook | For |
|---|---|---|---|
| D1 | `battle.c` `battle_turn_step` (4 reads), `battle_update` (3 reads) | `battle_pad_port_hook(side)`, `battle_pad_mask_hook()` (versus-mode.md section 7) | local and online |
| D3 | `battle.c` `battle_can_continue` | `battle_force_end_hook()` | stalemate cap R8 |
| D4 | `battle.c` phases 0x81-0x82 | `battle_skip_results_hook()`: go to 0x83, no side-0 jingle | the win screen (R9) |
| D7 | `battle.c` HUD plate placement in `battle_draw_hud` | `battle_view_side_hook()` | the guest's plates at the bottom |
| D8 | `battle.c` `battle_draw_action_hud` / the menu rows | `battle_hide_menu_hook(side)` | hidden remote menu |
| D9 | `battle.c` `battle_popups_draw` and the target markers of `battle_draw_hud` (phases 0x13-0x16): the two `view = HSD_CObjGetViewingMtxPtrDirect(cam_get_cobj(0))` | `battle_screen_view_hook(view)` (the port answers V R on the turned guest) | the popups and markers over the turned monsters |
| | `battle.c`, phase 5 | `battle_turn_timeout_hook(side)` | the per-turn time limit |

The per-tick input enters below `PADRead` in the port and needs no hook. D2 (Team Make Up pads) is local only. A decision hook before
`battle_ai_choose` (D5) is not needed with lockstep.

Not built: a rendezvous and relay server (only with someone to run it) and Windows-Linux cross-play (fdlibm from the decomp for the
game's float functions, and a Windows-against-Linux lockstep test).

## 9. Risks## 10. Risks

- **Divergence in code the tests do not exercise:** summons, God arenas, cards with random effects, status effects, fusion, most
  effect modules (the loopback soak's scripted pad mostly attacks; netcore.md "Loopback test").
- **History in the process:** state an earlier battle leaves changes the length of the next intro. The fresh session process
  (section 2) and the per-round reset must cover every such state; anything missed shows as a desync, so the versus soak
  (`--selftest-versus`) runs round 2 against round 1 from one seed.
- **Floats across machines:** the same exe on different x86-64 CPUs gives the same IEEE results for `+ - * / sqrt`. The host math
  library's transcendental functions may pick CPU-specific code paths (the Windows CRT has FMA3 paths; `_set_FMA3_enable(0)` turns
  them off). The hash check would detect it, and the decomp's fdlibm would remove it.
- **The sound driver:** if a sound's end ever gates a battle phase, its own `sd_rand` (seeded from the host clock) could change a
  length. Not seen; muted and unmuted runs have not been compared.
- **Port layers that write game state at tick time:** today the props (map only), the card-menu jumps (card menu only), the cheats
  (forced off) and the mouse hover (title only). Any new one must be covered by the lockstep (driven by input) or off in a session.
- **NAT:** direct connections fail behind CGNAT without a VPN; only a relay solves that for everyone.
- **A lost packet can stall both games** (reliable channel; the fast copy on the unreliable channel covers most losses). At 30 ticks
  per second and 3 ticks of delay a short loss is invisible; a bad line shows "Waiting…" often.
- **The debug menu as the root:** it must stay hidden and unreachable during a session (the versus core blocks the local pad there).

