# The glitch bot (lane GLITCH2, 2026-10-30, dev tool)

Phase 2 of the glitch hunt: replays, an invariant checker and frame-offset searches on the PC build, driven through `--autoplay`
([input.md](input.md), "Autoplay"). Game facts found with it are in `decomp/docs/speedrun-notes.md` section 6 and the handbook; this page
is the tool. Everything is in `tools/glitchbot/` (Python, no game data in the repository; the tables it needs are read from the
user's disc at run time).

| File | What |
|---|---|
| `glitchbot.py` | `record`, `replay`, `compare`, `console`, `invariants` |
| `gb_common.py` | starts the game in a scratch folder, records the tape and the trace, the replay format |
| `invariants.py` | the invariant checker over any `--autoplay` log (also `--selftest`) |
| `search.py` | `newgame`, `enemy`, `battle` frame-offset searches |
| `gb_sim.py` | the stat rolls (`roster_grow`, `game_data_init`, `mission_setup_enemy`) replayed in Python from main.dol's tables |
| `gb_dolphin.py` | a replay on the console in Dolphin (pad table and RNG logger caves) |

Runs: `GLITCHBOT_EXE` (default `<scratch>/review5/yugioh_fk.exe`), `GLITCHBOT_WORK` (default `<scratch>/work/glitch2`), `YUGIOH_DISC` (default:
the `.iso` in the main checkout's `game/`). Each process gets `<work>/runs/<name>/` with its own card, settings, mods and crash folders,
`--disc`, `--windowed`, `--mute`, unpaced (`PORT_TURBO=1`), window at `PORT_WINDOW_POS=2080,100` (`GLITCHBOT_WINDOW_POS`).

## Port changes (all in `port_autoplay.c`, active only under `--autoplay`)

* `ROSTER` command: one line `@R side.team:marshal:level/id:level:hp:atk:def:energy:initiative/... g0=id:level:hp:atk:def,... g1=...`,
  the formations of both sides and every roster entry above level 1 (read only). `autoplay.py` keeps the last answer in `Game.roster`.
* `uwall=side.unit,...` in the map scene's state line: the switched-on units whose centre the game's own `map_terrain_at` puts in a 0x63
  cell (only present when there is one). The positions in `u0=`/`u1=` are rounded to 0.1, which cannot tell a centre on a cell edge.

## Replays

    python glitchbot.py record --driver newgame|load|mission:y01|title|slow|slowfight --out run.fkr [--frames N] [--movie] [--card DIR]
    python glitchbot.py replay run.fkr [--runs 2] [--paced]
    python glitchbot.py compare a.trace b.trace

A replay starts at the process start (power-on); the start kind is part of its header: the game arguments (`--start-mission`), the card
folder copied in before the run (a save to load), the movie. Format:

    FKREPLAY 1
    meta {"args": [...], "card": "<folder>|null", "movie": "on|none", "driver": "...", "rec_name": "...", "clamp": "sdk"}
    <frames> TAB <pad> TAB <command>|<command>      one line per run of identical frames (the pad as in a PAD line: "A", "LX=100 LY=-20")

Commands are the state-changing autoplay lines (`CHEAT`, `MOUSE`, `MBTN`, `WHEEL`); `SHOT`, `LOG`, `TERRAIN`, `ROSTER`, `QUIT` and `FF`
are not recorded. `clamp` (2026-10-31, lane STICKCLAMP) is the stick clamp the tape's sticks were recorded with: `sdk`, the console's,
for every tape recorded since (the game's default for injected input, [input.md](input.md) "The stick clamp"); a tape without it was
recorded with Aurora's rescaling clamp, and `replay` starts the game with `--scripted-clamp aurora` for it (`gb_common.replay_args`), so
old tapes still give their recording's trace. The `.trace` next to it has one line per frame: `f scene rng retraces gd digest`, the digest an MD5 of the whole state
line. `replay` starts a fresh process per run and compares every frame with the recording's trace (first difference and the state-line
fields that differ). Drivers: `newgame` (story_play.py's boot, the first story segment, mission 1 with team 0 sent to Makhad and the
battles played with A), `load` (LOAD GAME of `--card`, START, the map), `mission:XNN` (`--start-mission`), `title` (no input), `slow` and
`slowfight` (NEW GAME with idle margins after every screen, for the console; see below).

Results (2026-10-30): every replay gave the recording's state line on every frame: NEW GAME to mission 1's third battle (21,326 frames,
two runs unpaced, one paced at 60 retraces a second taking 712 s), a LOAD GAME of mission 4's start save (15,000 frames), and
`--start-mission y01` (12,000 frames). The digest covers every field, the sound voices included: no field depends on host timing.

## PC and console

    python gb_dolphin.py run.fkr --name N [--seconds S] [--frames F] [--speed 0] [--dump K]
    python glitchbot.py console run.trace <work>/dol/out_N/console.trace [--frames F]

`gb_dolphin.py` runs only through the guard launcher `build/cw/worker_tools/dolphin_userdir/launch.ps1` (main checkout; scratch user
folder copied from its template, render window on monitor 2, muted, stopped by PID; `--speed 0` = unthrottled, about 300 frames a second).
Its patches are Dolphin `[OnFrame]` writes in the scratch folder (nothing on the disc image):

* GLITCH1's RNG logger: `dbg_nop3` (0x8009D9A4) branches to a cave at 0x80002A00 that counts the frame and OSReports the HSD_Rand
  state, libc `next`, the retrace count, the frame, `g_sys.cur_scene`, the title state, the hub script's pc (low byte) and the pad value;
* the pad: `bl PADRead` in `HSD_PadRenewRawStatus` (0x8007D07C) calls a cave at 0x80002B00 that runs `PADRead` and then writes port 0's
  status from a table at 0x80001800 (entries: first frame, end frame, buttons/stick, period/hold; up to 287), keyed by the same counter,
  which equals the PC's frame number `f`. Buttons and the main stick only.

`console` prints the frames with the same RNG state, the scene and title-state changes of both with their lag, and the draw events of
both matched in order. Results are in `decomp/docs/speedrun-notes.md` 6.1: in step through the title, NEW GAME, the hub, the world map, START,
the map entry and the map play when every press lands after both builds are ready (driver `slow`: movie skip at frame 600, margins);
the console's movie starts about 60 frames later, the hub's event script and the battle start take longer, so a tape made with the
PC's tight timing (`newgame`) is lost on the console at the Team Make Up menu.

## Invariants

    python glitchbot.py invariants LOG [LOG ...] [--json out.json]      (or invariants.py; --selftest LOG LOG)

Logs of one story run are given in order (`story_run.py`'s `logs/s<story>_m<NN>.log`), so a save at the end of one process is compared
with the load in the next. Rules (each from the code; the docstring of `invariants.py` names the lines):

| Rule | Holds when |
|---|---|
| gold | `mgold` changes only by +573 (button code), a capture prize (a base becomes the player's within 3 frames), the reward window (popup 0), or a decrease in the base menu (mode 2); `gold` only at a map's end (to the map's gold), at NEW GAME (1000), at a load, or after a `CHEAT` |
| wall | no switched-on unit has `uwall=` set; for logs without it, no centre whose every candidate cell (0.05 around the rounded position) is 0x63 in the disc's grid of the stage |
| arena | the `arena=` of the last map line before each battle is 0..19 |
| clock | `day=` moves only between two map lines when either is in play (mode not 3, 4, 9, 0x3E7, `mflags` bit 0 clear, not paused); a step back (opcode 19) is a note |
| voices | `snd=` running and acquired voices stay at 64 or fewer |
| load | the `gd=` after a LOAD GAME (the first frame out of the title, unless the hero select was seen) equals the `gd=` after the last save of the previous log |
| mission | `mission` goes up by one at most once per map session; other changes only at the title or within 300 frames after it |

A failure prints the rule, the log, the frame and the values. `--selftest` writes one violation per rule into copies of real logs and
checks that exactly that rule fires (7/7, and the unchanged logs have none). Result over Yugi's whole story and GLITCH1's runs: section 6.4 of the speedrun notes.

## Searches

    python search.py newgame [--hero 0] [--predict 900] [--sample 0-59] [--jobs 3]
    python search.py enemy --mission y03 [--predict 900] [--sample 0-29]
    python search.py battle --mission y01 --action attack|flee [--sample 0-44] [--predict 900]

Each varies only the wait D before one action, plays a sample of offsets (one process each, 2 to 20 s), and predicts every offset from
the RNG state: `newgame` and `enemy` replay the rolls with `gb_sim.py` (state = the menu frame's state stepped twice per waited frame,
checked in every sample) and compare every grown monster with `ROSTER`; `battle attack` predicts the dodge, critical and damage-factor
rolls from the D = 0 sample's states and fits the damage as `trunc(P j / 10000) + P / 10`. Output: a table on stdout and
`<work>/search/<kind>.json`. Results: speedrun notes 6.2 and 6.3.

## Not done / limits

* Save loads were not compared with the console (a console save needs a console memory card; the PC's saves are PC-native).
* `gb_dolphin.py` drives buttons and the main stick only; the pad table holds 287 entries (a periodic press is one entry).
  `--dump-range A-B` (CONSOLE34) keeps only the frame dumps A..B; dumping slows Dolphin to about 25 frames a second.
* A diagonal stick was not the same on both (CONSOLE34, 2026-10-30): Aurora's `PADClamp` rescales the stick before the SDK's clamp, so
  some diagonal inputs came out one unit different (`LX=127 LY=83`: PC 49,28, console 48,28) and the map pointer and the camera drifted
  (mission 1: 7.7 world units after one order). **Fixed 2026-10-31 (STICKCLAMP):** injected input takes the SDK's own clamp
  ([input.md](input.md) "The stick clamp"); the `slowfight` tape gives the console's clamped stick on every stick frame and the
  console's pointer and camera to a few thousandths of a unit ([lighting.md](lighting.md) "Mission 1 against the console", item 4).
  Tapes recorded before replay with the old clamp (`"clamp"` above); replayed with the new one they part from their trace at the first
  diagonal stick frame: the order's target moves 0.3 units, the marching team's path and the map clock's display fields follow, and
  `gd` differs for 7 to 11 frames (the `mission:y01`, `newgame` and `slowfight` drivers, 12,000 to 21,326 frames); the RNG, the scenes
  and the battles stay the same.
* The `enemy` search uses `--start-mission`, so the cleared-story bonus is 0.
