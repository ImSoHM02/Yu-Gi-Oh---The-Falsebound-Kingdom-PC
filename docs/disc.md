# The game disc and the port's own folders (2026-10-29)

Release blockers R2 (picking the disc), R3 (the disc check), R7 (settings and mods when the executable's folder is read-only) and R13
(the Developer tab behind a flag) of `release-checklist.md`. Code: `src/port_disc.c/.h`, `src/port_paths.c/.h`,
`pc_main.c`, the Help tab in `port_menu.cpp`; self test `port_selftest_startup.c`.

## Which disc image

The first of these that names an image is used:

1. `--disc <image>` on the command line;
2. the environment variable `YUGIOH_DISC`;
3. the setting `disc.path` in `yugioh_fk.ini`;
4. a file dialog (SDL's open-file dialog, `SDL_ShowFileDialogWithProperties` for its title "Choose your Yu-Gi-Oh! The Falsebound
   Kingdom disc image (USA, GYFEA4)"; asynchronous, so start-up pumps events until it answers). Its filter lists the formats the disc
   reader opens (Aurora's DVD layer is nod: ISO/GCM, RVZ, WIA, WBFS, CISO, GCZ, NFS, TGC) and "All files"; it starts in the folder
   of the image that was refused, if any.

What happens when the image cannot be used:

| Source | The image does not open or fails a check |
|---|---|
| `--disc`, `YUGIOH_DISC` | the message on stderr (and in a message box when stderr goes nowhere, `port_console_present()`), exit status 1: scripts rely on it |
| `disc.path` | the message, then the dialog (the file no longer exists, or no longer passes) |
| the dialog | the reason, then the dialog again; **Cancel** ends the program cleanly (status 0) |
| nothing at all | the dialog |

A pick that passes every check is written to `disc.path` at once (the settings file is saved). Scripted runs never open a dialog:
`--selftest`, `--frames`, `--seconds`, `--input-script`, `--autoplay` or `PORT_NO_DIALOG=1` turn a missing or bad `disc.path` into the
message and status 1, as for `--disc`. `--dump-data` and `--verify-disc` follow the same order without the dialog.

The Help tab ("Game disc") shows the image in use, where it came from (command line, environment, setting, picked at this start), and
whether its `main.dol` is the retail one or edited (the readout of `dol-data.md`). **Change disc...** opens the dialog without stopping
the game, checks the header of the pick, writes `disc.path` and says that the change applies at the next start (`--disc` and
`YUGIOH_DISC` still come first then); its game data is checked at that start.

## The checks

Every image, whatever its source, goes through `port_disc_open`:

1. it opens as a disc image (nod; a missing file and a file that is no disc image get their own message);
2. **the header**: game id `GYFE` and maker `A4` (the six bytes at the start of the disc). Anything else is refused and named:
   "This disc is GYFPA4, the European version; only the USA version (GYFEA4) is supported.", "... the Japanese version ...", "This disc
   is GALE01 ("Super Smash Bros Melee"), not Yu-Gi-Oh! The Falsebound Kingdom; ...";
3. Aurora's DVD layer opens it;
4. **the game data**: its `main.dol` is decoded and checked table by table (`port_doldata_start_check`, `dol-data.md`). A `main.dol`
   that is not the retail one but whose tables pass runs: toolkit-edited discs are supported (the readout says "edited").

After a refusal the game data and the cut-scenes are read again for the next image (`port_doldata_reinit`, `port_events_reload`), so a
refused image leaves nothing behind.

## The whole-image check (a warning, never a refusal)

**Verify disc** on the Help tab hashes the whole decoded disc in a background thread (a progress bar; about 1.4 GB) and compares it with
the retail disc; `yugioh_fk --verify-disc [--disc <image>]` does the same, prints the result and exits: status 0 when it matches, 3 when
it differs, 1 when the image cannot be read to the end. The hash is over the decoded disc (nod's disc stream), so an RVZ and an ISO of
the same disc agree. Since 2026-11-02 the same pass also computes the image's SHA-256 (the online versus manifest's disc line,
`multiplayer-plan.md` section 4, "Manifest"); `--verify-disc` prints it and stores it in `hash_cache.txt` (in `cache/`, or the per-user folder in per-user mode), so the first
versus game need not read the image again.

The reference is redump.org's USA entry, "Yu-Gi-Oh! The Falsebound Kingdom" (disc 7562, serial DL-DOL-GYFE-USA, internal serial
GYFEA4; looked up 2026-10-29): 1,459,978,240 bytes, CRC-32 `8f1e8dca`, MD5 `343dd929ea574503b558c0ac0c1c3886`, **SHA-1
`809a89a8484e898f999e26d3927b5ad816b98cbb`** (`PORT_DISC_RETAIL_SHA1`). The European entry (disc 4969, GYFP) is
`354c4d3655a3695c95dc564cadb856bcaf45218d`.

**The owner's own image does not match.** `game/Yu-Gi-Oh! - The Forbidden Kingdom.iso` in the main checkout has the right size and
header (GYFEA4) and the retail `main.dol` (`1fad2150...`), but SHA-1 `4668698865061072a1d2dabf43ae04d2ad3b6ff1` (CRC-32 `37da5157`,
MD5 `ef771dffb846bec4ec945dcfa6796bf4`). 833 of its 1,393 MiB are all zeros; a GameCube disc's unused areas hold pseudo-random filler,
so this image looks like a dump whose filler was removed (scrubbed, or rebuilt from a format that drops it). That is an observation, not
a proof; the game data and every file the game reads are the retail ones. This is why the check only warns: such images are common and
play the same.

## Where the port's own files go (R7)

**Portable by default (2026-11-18, a request from the recomp community accepted by the owner: "do all your work in the folder your
executable lives in ... when someone deletes your folder, the game should be gone").** Chosen once at start (`port_paths.c`):

| Mode | When | Where everything goes |
|---|---|---|
| portable | the executable's folder can be written (a probe file that is removed again), or it already holds `yugioh_fk.ini` | the executable's folder, in the layout below |
| data-dir | `--data-dir <dir>` or `PORT_DATA_DIR=<dir>` (a launcher, an AppImage) | that folder, in the same layout; created if missing; status 1 with a message when it cannot be made or written |
| per-user | otherwise (an install in a read-only folder such as Program Files) | the per-user folder, as before 2026-11-18 |

The layout of the portable and data-dir modes:

| Path | What |
|---|---|
| `yugioh_fk.ini` | the settings |
| `mods/` | the mods |
| `user/` | Aurora's user folder (`AuroraConfig.userPath`): the memory card (`user/USA/Card A`), the controller mappings (`controller_ports.dat`, `keyboard_bindings.dat`) |
| `cache/` | Aurora's cache folder (`AuroraConfig.cachePath`): `dawn_cache.db`, `pipeline_cache.db`; the disc hash cache `hash_cache.txt` (`--cache-dir` moves only Aurora's two files, so a test with a fresh shader cache keeps the disc's hash) |
| `crash/` | crash reports (`crash-reports.md`) |
| `replays/` | online versus replays |
| `screenshots/`, `flight/` | the developer's screenshots and flight recordings (only when taken) |

No log file is written (the log goes to stdout and stderr; the crash report keeps its last lines). `imgui.ini` is never written (the
settings menu clears ImGui's ini file name). The self tests use the system's temporary folder for their scratch files and remove them.

**The per-user folder** is Aurora's: `SDL_GetPrefPath(NULL, "Yu-Gi-Oh! The Falsebound Kingdom")`, on Windows
`%APPDATA%\Yu-Gi-Oh! The Falsebound Kingdom\`, on Linux `~/.local/share/Yu-Gi-Oh! The Falsebound Kingdom/`. In per-user mode
`yugioh_fk.ini`, `mods/`, `crash/` and `replays/` are in it, and Aurora's own files (the memory card under `USA\Card A`, the controller
mappings, the shader caches) at its top, where Aurora has always put them. The portable and data-dir modes never create or use it;
the name is computed without SDL's call, which creates the folder (the self test compares the two when the folder already exists). One
case keeps the old split: a portable folder that holds `yugioh_fk.ini` but cannot be written keeps the settings and mods there and sends
the rest to the per-user folder.

No migration: saves, caches and controller mappings that an earlier build left in the per-user folder are not moved or read in portable
mode (owner, 2026-11-18: nothing had been released). To keep them, copy the per-user folder's `USA` folder into `user/`.

Overrides, each winning over the mode for its part: `--settings` / `PORT_SETTINGS` (the settings file), `mods.dir` / `--mods-dir` /
`PORT_MODS_DIR`, `card.dir` / `--card-dir` / `PORT_CARD_DIR` (the memory card and Aurora's other user files), `--cache-dir` /
`PORT_CACHE_DIR` (the caches), `PORT_CRASH_DIR` (crash reports). The settings file is opened with its UTF-8 path (`port_fopen_utf8`), so
a user folder outside the ANSI code page works.

`--print-paths` prints the mode and every folder and file in force (after the settings file, the `PORT_*` variables and the flags) and
exits with status 0 without creating anything (no folder, no settings file, no window):

```
mode: portable (everything in the program's folder)
program: F:\games\fk\
root: F:\games\fk\
settings: F:\games\fk\yugioh_fk.ini
mods: F:/games/fk/mods
user: F:\games\fk\user\
saves: F:\games\fk\user\USA\Card A
cache: F:\games\fk\cache\
disc hash cache: F:\games\fk\cache\hash_cache.txt
crash: F:\games\fk\crash
replays: F:\games\fk\replays
screenshots: F:\games\fk\screenshots
flight: F:\games\fk\flight
```

The Help tab ("Files") names the mode and lists the settings file, the mods folder, the saves (memory card slot A), the controller
mappings, the shader caches, the crash folder and the versus replays.

Checked 2026-11-18 (review build, windowed, minimized, muted; the per-user folder listed read-only with sizes and modification times
before and after each step, unchanged every time):

| Case | Result |
|---|---|
| release folder from `tools/package.py` in a scratch folder: its self test, then a 45 s run from the start | 0 failures; new files only inside it (`cache\dawn_cache.db`, `cache\pipeline_cache.db`, `user\USA\Card A\`); after deleting the folder nothing of the game is anywhere else |
| `--data-dir <scratch>` from the build folder: a 25 s run, `--verify-disc`, `PORT_CRASH_TEST=av` | `cache\` (with `hash_cache.txt`), `user\`, `crash\crash-<date>.txt` in the data folder; the build folder unchanged |
| `tools/checks/vs_online_test.py --window-mode minimized replay replay_rotate` (each side `PORT_DATA_DIR`) | both PASS; each side's `cache\hash_cache.txt` and `replays\` (the host's `replays\saved\`) in its own data folder; the build folder unchanged |
| `--data-dir Z:/nope/data` | status 1, "The data folder ... cannot be made or written to" |
| `--print-paths` on a copy of the program with `icacls /deny <user>:(WD,AD)` | per-user mode, every path in the per-user folder as before (memory card `USA\Card A` and caches at its top); with `PORT_USER_DIR` that folder instead; with a `yugioh_fk.ini` in the copy: portable, settings and mods in the copy, the rest per-user; with `--data-dir`: data-dir; nothing created |

## The Developer tab (R13)

Without `--developer` the settings menu has no Developer tab and the menu bar no Developer menu, `--menu-script tab=developer` does
nothing (it logs "the Developer tab needs --developer"), and the developer hotkeys do nothing (the flight recorder's save key, F10).
A `dev.*` value already in the settings file keeps its effect (the frame-rate overlay, the flight recorder recording, the debug-menu
boot); only the controls are hidden. The Cheats tab, the `PORT_*` test hooks, `--autoplay`, the effect gallery and the `--menu-script`
ops (`shot`, `debugmenu=`) are unchanged. `--selftest` turns developer mode on (it checks the Developer tab); `menu_checks.py` passes
`--developer`.

## Test hooks

* `PORT_DISC_DIALOG="<path>|<path>|cancel"`: answers the start-up dialog and **Change disc...** in turn without opening a dialog
  (after the last answer: cancel). Message boxes are never shown while it is set; their text goes to stderr with
  "(message box not shown: test run)".
* `PORT_NO_MESSAGE_BOX=1`: the start-up message boxes' text goes to stderr only.
* `PORT_NO_DIALOG=1`: never open the dialog.
* `--menu-script disc=change` and `disc=verify`: the Help tab's two buttons (`disc=change` only logs when `PORT_DISC_DIALOG` is not set:
  a script never opens a real dialog).
* `PORT_USER_DIR=<folder>`: stands in for the per-user folder (everything the per-user mode puts there, since 2026-11-18 Aurora's own
  files too unless `card.dir` or `--cache-dir` move them), so that a read-only-folder test never writes into the player's own folder.

## Verification (2026-10-29)

Review build `<scratch>/review`; every run windowed on monitor 2, muted, scratch card and settings under `<scratch>/work/startup`, the dialog
answered by `PORT_DISC_DIALOG` and `PORT_NO_MESSAGE_BOX=1` (no dialog or box opened). Test images, made from the owner's ISO and deleted
afterwards: a text file named `.iso`, the first 32 MB of the disc with the id `GYFPA4`, and the whole disc with the first mission count
broken.

| Case | Result |
|---|---|
| `--disc` missing / not a disc / `GYFPA4` / broken table; `YUGIOH_DISC=` the `GYFPA4` image | status 1 each, with "the file does not exist", "not a disc image this program can read", "This disc is GYFPA4, the European version; ...", the table message |
| no image, scripted | status 1, "Pass --disc <GYFEA4 image>, set YUGIOH_DISC or set disc.path in ..." |
| no image, dialog cancelled | status 0, "no disc image chosen" |
| dialog answers missing, not a disc, `GYFPA4`, broken table, then the retail ISO | each refused with its reason and "Choose another disc image.", then the game runs; `disc.path` written |
| that settings file, no other source | "from the setting disc.path", runs |
| `disc.path` missing, dialog answers the ISO | the message, the dialog, runs, `disc.path` rewritten |
| `disc.path` = broken table, scripted, no hook | status 1 with the table message |
| `disc.path` missing, dialog cancelled | status 0 |
| `--disc` with a broken `disc.path` | `--disc` wins, runs |
| `--dump-data` with only `disc.path` | 33 files; with `disc.path` = the `GYFPA4` image: refused, status 1 |
| Change disc (`disc=change` three times): `GYFPA4`, not a disc, then a GYFEA4 image | the first two refused with their reasons (tab text and toast), the third written to `disc.path` |
| Verify disc (`disc=verify`) and `--verify-disc` on the owner's ISO | DIFFERS, SHA-1 `4668698865061072a1d2dabf43ae04d2ad3b6ff1` = `sha1sum` of the file; `--verify-disc` status 3 |
| without `--developer`: `tab=developer`, F10 with `dev.flight_enabled=true` | no Developer tab or menu (screenshot), "the Developer tab needs --developer", the recorder records but F10 saves nothing |
| with `--developer` | the tab and the menu, F10 saves 90 frames |
| copy of the game folder with `icacls /deny <user>:(WD,AD)` | per-user mode: `yugioh_fk.ini` written to `PORT_USER_DIR`, `[mods] no mods in <user folder>/mods`, `PORT_CRASH_TEST=av` report in `<user folder>/crash` |
| the same with a `yugioh_fk.ini` in it | portable: the ini next to the exe used and rewritten (the file itself stays writable) |
| `--start-mission y02` (fix of 2026-10-29: the request is checked after the accepted disc's tables are read; see below) | the mission is built, the world map of mission 2 at frame 2390; `y23`: status 2, "'y23' is not a mission (y01..y22, s01..s21, j01..j10, ...)"; `PORT_START_MISSION=y23`: the same with its prefix; `PORT_START_MISSION=s03` with the disc from the dialog after a refused pick: built |
| self test, 4:3 | 1,693 PASS, 0 failures (1,663 before; 30 new in `port_selftest_startup.c`); 1,698 after the `--start-mission` fix (5 more) |
| self test, `--window 1280x720 --aspect wide`, the disc from the dialog hook after a refused broken-table pick | 1,695 PASS, 0 failures (the table checks pass after the refused image) |
| `playability_flows.py win` | mission 1 won, mission 2's map: 0 failed |

**`--start-mission` and the disc's mission counts.** Since R1 the mission counts (`mission_counts`, 22, 21, 10) come from the disc and
reach the game's table in `port_data_tables_init` (`port_mods_init`). `pc_main.c` used to check `--start-mission` and
`PORT_START_MISSION` while reading the command line, before any disc was open, so every mission was refused ("'y02' is not a mission
(y01..y00, ...)"). The request is now kept as text and checked right after `port_mods_init`, whichever source named the disc and after
any refused image; the messages and status 2 are unchanged (the program then shuts down what it started).

## Not verified

* The dialog and the message boxes on screen (every test run answered them through the hooks; owner checks C9 and C10 in
  `release-checklist.md`), and what the window shows behind the dialog at start (Aurora has not drawn a frame yet).
* Linux and macOS: SDL's file dialog needs a portal or zenity there; the code is SDL-only but was built on Windows only.
* That an RVZ (or another compressed format) of the disc hashes the same as the ISO: nod decodes the disc stream, so it should, but
  no compressed image of the disc was at hand. (An RVZ made from the owner's ISO would hash as that ISO, not as the retail disc.)
* A user folder outside the ANSI code page (the settings file is opened through `_wfopen` with its UTF-8 path; not run).
