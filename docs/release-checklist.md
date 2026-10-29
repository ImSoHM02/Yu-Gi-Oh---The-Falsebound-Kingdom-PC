# Release checklist (PC port, 2026-10-29)

Everything between today's port and a release, in one place. The decomp is finished (main.dol and all 233 effect modules link, 14
functions as build-time stand-ins) and scripted runs have played all three stories to their endings with cheats (`playability.md`).
The owner's rule stands: release readiness work comes after stories 2 and 3 and the other heroes are proven, which the story runs now
cover with cheats; what is left is listed here.

Status: **done**; **open** (work for a lane); **owner** (needs the owner's decision or the owner's own screen, hands or ears);
**console** (needs a console or a Dolphin run with input). "Next" is the next step, not a plan.

## Summary

| Status | Count |
|---|---|
| done | 31 |
| open | 11 |
| owner | 18 |
| console | 3 |

Rows with two statuses (R3: open and owner) are counted under the first. The H rows (the owner's hands) count as owner.

**Release blockers** (a public release cannot happen before these): R1 game data compiled into the exe (done 2026-10-29, the owner
reviews the branch), R2 picking the disc without a command line (done 2026-10-29, owner review), R3 the disc check (done 2026-10-29, owner review), R4 no third-party notices, R5 no project licence, R6 no release folder definition, R7 settings
and mods only next to the exe (done 2026-10-29, owner review), R8 Aurora not pinned. All are in "Distribution" below. R13 (the Developer tab behind `--developer`) was done with R2, R3 and R7 (`disc.md`).

## Distribution

| # | Item | Status | Evidence | Next |
|---|---|---|---|---|
| R1 | **Game data inside the exe.** Owner's decision (2026-10-29): binary releases, every game table, the text bank, the font and the event scripts read from the user's disc at start. Done: `card_tables.c` and the mission tables of `card_data.c` are not compiled for the PC, the build reads no `main.dol` (`PORT_DOL`, `extract_dol_data.py` and `dol_data_gen.c` are gone), the skill card names and the mission counts are read from the disc too, and a disc whose table fails its check is refused at start with the table and the reason (no built-in fallback; `crash-reports.md` "Exit paths"). Toolkit-edited discs pass. One TARGET_PC-only decomp edit: `event.c`'s id macros no longer fall back to the compiled id table | done (owner review) | `dol-data.md` "What happens at start", "Content scan" (before: 42 content hits, 599,927 bytes in `yugioh_fk.exe`; after: 0; the 131 remaining hits are the decompiled units' own constants), "Verification (2026-10-29, R1)" | the content scan (`port/tools/content_scan.py`) on every release candidate, as part of R6's packaging |
| R2 | **Picking the disc.** Order: `--disc` > `YUGIOH_DISC` > the setting `disc.path` > a file dialog (SDL's, filtered on the formats nod opens). A pick that passes the checks (R3) is written to `disc.path`; a bad pick shows its reason and opens the dialog again; Cancel exits with status 0; a `disc.path` that no longer exists or passes: the message, then the dialog; an explicit `--disc`/`YUGIOH_DISC` that fails: the message and status 1 as before. Scripted runs never open the dialog. Help tab: the disc in use, its source, retail or edited `main.dol`, **Change disc...** (writes `disc.path`, applies at the next start). `--dump-data` follows the same order without a dialog | done (owner review) | `disc.md` "Which disc image"; runs t01-t15 and self test (`disc.md`, "Verification") | owner checks C9, C10 below (the dialog and the boxes on screen) |
| R3 | **Disc check.** Every image: it must open as a disc image, its header must be `GYFE` + `A4` (anything else is refused with what was found: "This disc is GYFPA4, the European version; only the USA version (GYFEA4) is supported."), and its `main.dol` must pass the game data checks (R1). A non-retail `main.dol` whose tables pass runs (toolkit-edited discs; the retail / edited readout stays). Optional whole-image check, a warning only: **Verify disc** on the Help tab (background thread, progress bar) and `--verify-disc` (status 0 match, 3 differs, 1 unreadable), SHA-1 of the decoded disc against redump.org's USA dump `809a89a8...`. **The owner's own ISO does not match** (`4668698...`: 833 MiB of zero-filled filler; see `disc.md`) | done (owner review) | `disc.md` "The checks", "The whole-image check" | none; the owner may want to look at their image (`disc.md`) |
| R4 | **Third-party notices.** No notices file ships next to the exe; only the font folder has its licence (`fonts/OFL-CascadiaMono.txt`) | open | the review build folder `<scratch>/review` (2026-10-29) | one `THIRD_PARTY_NOTICES.txt` in the release folder. Linked or shipped, from the build's `_deps` and DLLs: Aurora (MIT, Luke Street), SDL3 (zlib), Dawn / `webgpu_dawn.dll` (BSD-3; the prebuilt package has no licence file), abseil (Apache-2.0, through Dawn), Dear ImGui (MIT), FreeType (FTL or GPLv2), fmt (MIT), libpng (libpng licence), zlib (zlib), zstd (BSD), xxHash (BSD-2), sqlite3 (public domain), Tracy (BSD-3, if linked in the release configuration), nod / `nod.dll` (MIT; the prebuilt has no licence file), `dxcompiler.dll` / `dxil.dll` (Microsoft DirectX Shader Compiler: check its redistribution terms), Cascadia Mono (OFL). Check each against the release build's link line |
| R5 | **Project licence.** The repository has no `LICENSE` (only `CREDITS.md`); the Melee-derived files come from a repository without one (`CREDITS.md`) | owner | repository root | owner's decision, before the decomp and port repos are split |
| R6 | **Release folder.** No install or package target: the build folder mixes the exe with `.lib`, `.pdb`, CMake files and the toolkit. What a release needs, from the review build: `yugioh_fk.exe`, `SDL3.dll`, `webgpu_dawn.dll`, `dxcompiler.dll`, `dxil.dll`, `nod.dll`, `libpng16.dll`, `zlib1.dll`, `fonts/`, the notices (R4), a short readme (how to point it at the disc, F1 for the menu, where saves and crash reports go). The toolkit programs are separate programs (standing decision) and would ship apart. Optional: `yugioh_fk.pdb` for crash reports with symbols | open | `<scratch>/review` listing (2026-10-29) | a `port` install rule or a small `port/tools/package.py` that copies exactly that list |
| R7 | **Settings and mods when the exe's folder is read-only.** Portable mode (as before: `yugioh_fk.ini` and `mods/` next to the exe) when that folder is writable or already holds `yugioh_fk.ini`; otherwise both go to the per-user folder, which is Aurora's (`SDL_GetPrefPath(NULL, "Yu-Gi-Oh! The Falsebound Kingdom")`, where the memory card has always been). Crash reports fall back to `crash\` there instead of `%LOCALAPPDATA%\yugioh_fk\crash`, so every per-user file is in one folder; the saves did not move. `--settings`/`PORT_SETTINGS`, `mods.dir`, `card.dir`, `PORT_CRASH_DIR` still win. Help tab: the settings file, mods folder, saves and crash folder | done (owner review) | `disc.md` "Where the port's own files go"; read-only runs t18-t20 (`icacls` deny on a scratch copy of the game folder) | none |
| R8 | **Aurora not pinned.** The build takes whatever checkout `PORT_AURORA_DIR` points at (`build/port-eval/aurora`, commit 77997d4 in `link-bringup.md`); nothing in `port/` names the commit | open | `link-bringup.md`; `port/CMakeLists.txt` | pin it (FetchContent with a commit, or a submodule when the port repo is split) |
| R9 | **Save location and format.** Memory card files in Aurora's default folder under the user data folder, or `card.dir`; PC-native saves, version 2 (roster of `ROSTER_CAP`, key table), version 1 PC saves converted at load; GameCube saves are not read (decision) | done | `include/game/save.h`; `mods.md` stage 3 "Saves"; self test "load: a version 1 save ... becomes version 2" (2026-10-29 run) | none |
| R10 | Save file: bytes after the payload. The PC payload ends at `GameData.player.slot` and is rounded up to 32; whatever the rounding takes from `slot[0]` (host pointers) is written too (`playability.md`, "Saving and loading": 0x14 bytes in version 1). Harmless (the slot is rebuilt before use) | open (low) | `save.h` `GAMEDATA_SAVE_FILE_SIZE` | zero the tail in the port's card layer before the checksum, or accept |
| R11 | **Crash reports.** `crash/` next to the exe, the per-user folder's `crash\` as the fallback (`%LOCALAPPDATA%` until 2026-10-29, R7), stack with symbols, settings, log tail | done | `crash-reports.md` | owner check C7 below; Windows only |
| R12 | **First run with no settings file.** 2026-10-29, review build, fresh folder: boots, plays the opening movie, reaches the title; no ini is written until a setting changes; Aurora logs "No bundled initial pipeline cache found" (shaders are compiled on first use) | done | `<scratch>/work/rr1/firstrun/log.txt` | optional: ship an initial pipeline cache to avoid first-run shader stutter (open, low) |
| R13 | **Dev-only switches.** The Developer tab, the menu bar's Developer menu and the developer hotkeys (the flight recorder's save key) exist only with `--developer`; `dev.*` values in the ini keep their effect. The Cheats tab (off by default), the `PORT_*` test hooks, `--autoplay` and the effect gallery are unchanged. `--selftest` turns developer mode on; `menu_checks.py` passes `--developer` | done (owner review) | `settings-menu.md` "Developer tab"; `disc.md` "The Developer tab"; runs t16, t17 | none |
| R14 | Platforms: only Windows x64 was built and run. Crash reports, the PrintWindow screenshot and `port_symbol_name` are Windows only; everything else is portable code that was never built elsewhere | open | `display.md`, `crash-reports.md`, `settings-menu.md` "Not verified" | a Linux build first (Aurora supports it) |

## Feature targets

| # | Target | Status | Evidence | Open |
|---|---|---|---|---|
| F1 | Native renderer (Aurora, D3D12 default, Vulkan and D3D11 selectable) | done | `display.md` "Graphics API"; `lighting.md` | Dolphin comparisons below (D1-D4) |
| F2 | Higher resolution (internal resolution, any window size, MSAA) | done | `display.md`, `settings-menu.md` | high-DPI displays not run (owner, H5) |
| F3 | Widescreen with HUD anchoring (`display.aspect = wide`, `display.hud_anchor = edges`) | done | `display.md` "The HUD", "Anchor changes" | the anchoring thresholds come from mission 1 and the menus; windows of later missions were not looked at one by one (open, F3a: a wide run of the story flows with `PORT_TRACE_HUD_ANCHOR=1`, looking for groups that change anchor); 32:9 and portrait windows not run |
| F4 | Frame rate above 30 with the logic at 30 Hz (interpolated frames, "frame generation") | done, **experimental, off by default** | `frame-rate.md` | `frame-rate.md` "Open points" 2, 3, 5: the VSync-clocked regime not measured on an idle GPU; windowed VSync on a monitor whose refresh differs from the primary's presents unevenly; tick preparation costs 3.7-4 ms in heavy ticks. Owner: whether it stays experimental for a first release |
| F5 | Keyboard and gamepad (bindings, rebinding in the Controls tab) | done | `input.md`, `settings-menu.md` "Controls tab" | real key presses and a real gamepad by a person (owner, H2); non-US keyboard layouts; ports 1-3, rumble |
| F6 | Mouse | done, **experimental, off by default** | `mouse.md` stages 1-3 | a real mouse by a person (owner, H1, `mouse.md` "What a person should check"); not done: drag and drop in the card menu, hover feedback, the battle's skill list by click |
| F7 | Mods: loose files and archive records, data tables and text, event scripts, new monsters (ids 0xBB-0xFE), effect skins | done | `mods.md` stages 1, 2, 3, 3b | a person using the Mods tab (owner, H3); shops are not data-moddable; new monsters cannot have their own sounds or new effects (effects are code) |
| F8 | In-game settings menu (F1, Dear ImGui) | done | `settings-menu.md` | real mouse in the menu, real gamepad, Alt+Enter with the menu open (owner, H1/H2) |
| F9 | Effects: all 233 modules run their decompiled C (the generator reports "233 complete modules, 0 not", 2026-10-29) | done | `<scratch>/review` configure log; `effects.md` | none for a release (`effects.md` carried dated module counts: U1) |
| F10 | Audio (sound driver on the main thread, mixer, THP movie sound) | done | `audio.md`, `sound-host.md` | no listening test by a person (owner, H4); the `0x8nbb` loops, timed sequences, fades, pause and resume not exercised; `sound-host.md` carried a dated "the battle is silent" (U2) |
| F11 | Cheats (Cheats tab, master switch off by default), mission select, story unlocks | done | `cheats.md`, `mission-select.md` | none for a release |
| F12 | Crash reports | done | `crash-reports.md` | see R11 |

## Known issues (`known-issues.md`)

| # | Issue | Status | Next |
|---|---|---|---|
| K1 | Y15: JAKHUD falls at 08:59:44 before any team can reach it; the story run needs `--assist 14:1` | console | the owner's test guide in `known-issues.md` (Dolphin or a console, story 1 mission 15: note when Bakura leaves and when JAKHUD falls). If the console holds JAKHUD, the PC is slow somewhere (clock or unit speed) |
| K2 | Dark Magician (z020) and Gemini Elf (z171) opening picture shows only streaks in the effect gallery | open (low) | use either monster's special in a real battle (Yugi's story has Dark Magician); if the streaks show there too, compare with Dolphin and look at the slot-3 screen copy |
| K3 | Vulkan start-up crash after an AMD driver update | done (environmental; `--gpu-backend` lets a player pick another API) | none |

## Checks for the owner's screen

C1-C8: the eight fixed entries of `known-issues.md` marked "to check on the user's screen"; C9 and C10: the start-up's dialog and
boxes and the Help tab's disc buttons (R2, R3; no test run may open them). Each is a short look; with the owner's own settings
where the entry says so (wide, 4x, MSAA 8x, 144 fps).

| # | Check | How to reach it | Status |
|---|---|---|---|
| C1 | Blue-Eyes White Dragon's beam: the band around the beam follows the beam to a target at another height | a battle where Blue-Eyes attacks (Seto's army), or every basic attack through the funnel: `PORT_SEED=5 PORT_FX_FORCE_B=0`, wait on the title for the battle demo (first attack about game frame 2300) | owner |
| C2 | REPLENISH and HEALING windows stay at the screen edges while the tile cursor pulses (wide, HUD at the edges) | a wide window, mission 2 (`--start-mission y02` or a save there): EQUIPMENT, build a REPLENISH and a HEALING facility, open both commands | owner |
| C3 | Monster shadows follow their monsters smoothly at 144 fps and keep their shape | `graphics.fps = 144`, interpolation on; the title's battle demo (idle on the title about 45 s) or any battle with moving monsters | owner |
| C4 | Flight recorder: no crash when toggled many times or when quitting while it records | F1, Developer tab: toggle the recorder off and on many times (also at 144 fps), then quit while recording; no `crash/` report | owner |
| C5 | Battle panels, skill names and prompts stay put between ticks; target markers stay on their monsters while the camera turns | a battle and the map's menus at 144 fps, 16:9 (`PORT_TRACE_HUD_ANCHOR=1` prints any anchor change left) | owner |
| C6 | MSAA 8x: no abort in the battle demo | `graphics.msaa = 8x`, the title's battle demo for a few minutes | owner |
| C7 | Crash reports from Explorer | start the game from Explorer (the disc from `disc.path` or the start-up dialog), F1, Help: the crash folder line; with `PORT_CRASH_TEST=av` in the environment it crashes at game frame 120 and writes a report | owner |
| C8 | Night castle arena: walls, trees and the tower beyond the parapet dim but visible at the owner's settings | the battle demo with `PORT_SEED=15` (arena 6, night) at wide, 4x, MSAA 8x. At 640x480 the arena now matches Dolphin (D2 below) | owner |
| C9 | The start-up file dialog and the message boxes: started from Explorer with no `disc.path` (or one that no longer exists), the dialog opens with the disc image filter; a wrong pick (a PAL image, a file that is no disc) shows a box with the reason and the dialog again; Cancel ends the game without a crash report; a good pick starts the game and is remembered at the next start | move `yugioh_fk.ini` away (or set `disc.path` to a missing file) and double-click `yugioh_fk.exe` | owner |
| C10 | The Help tab's **Change disc...** and **Verify disc**: the dialog opens over the game, a refused pick shows its reason in the tab and a toast, an accepted one says it applies at the next start; Verify shows a progress bar for about a minute and then the verdict (on the owner's own ISO: the "differs" warning, `disc.md`) | F1, Help, "Game disc" | owner |

## Play and verification (`playability.md`)

| # | Item | Status | Evidence | Next |
|---|---|---|---|---|
| P1 | Story 1 (22 missions), story 2 (21), story 3 (10), each ending and clear-data save, with cheats (`onehit`, `invincible`); Y15 with an assist | done | `playability.md` "Story runs", "Story runs, part 2" | none |
| P2 | Later playthroughs: Joey after Seto's story, S21 with Yugi's story cleared (its super-boss branch) | done | `playability.md` "Other heroes, later playthroughs" | Y22 in a later playthrough (its super-boss branch) not played (open: `story_run.py --jump` with `cleared=`) |
| P3 | Play without cheats: the scripted player wins y01, y02 and s02 and loses y03, s01, s03 and Joey's first three; the losses are the tool's map play | open | `playability.md` "Without cheats" | a person playing the story without cheats (owner, H6); a stronger scripted player is optional |
| P4 | Real-time play by a person (everything so far was scripted; one paced soak) | owner | `playability.md` | H6 below |
| P5 | The self test and the mission 1 win flow on today's build | done | this file, "Checks run for this list" | rerun at every release candidate |
| P6 | Memory card edge cases: saving to slot B, a full card | open | `playability.md` "Open issues" | a scripted flow (the card folder for slot B, a card filled with dummy files) |
| P7 | The movie's sound on a real device; a movie file that fails to open; scene 10 (the debug movie viewer) | open (low) | `playability.md`, `audio.md` "THP" | a short run with sound (owner, H4) |
| P8 | A scripted flow diverged once (a battle took another number of frames) and never again in nine repeats | open (low) | `playability.md` "Open issues" | none unless it comes back |
| P9 | Soaks: 62,152 frames from the mission 1 map, five 54,400-frame menu soaks, a 30-minute paced soak; no crash | done | `playability.md` "The soaks" | a longer paced soak at 144 fps with frame generation (open, low) |

## Picture against the console (Dolphin)

| # | Scene | Status | Evidence | Next |
|---|---|---|---|---|
| D1 | Title screen (models, logo, lighting) | done | 2026-10-08 (`lighting.md` "Results") and 2026-10-29 ("Checks run for this list"): the same picture; only the PUSH START pulse and the edges of the animated models differ | none |
| D2 | Battle arenas of the title's battle demo: arena 5 by day and dusk, arena 2 (beach) and arena 1 by day (earlier, `lighting.md`, `effects.md` "Console comparison"); arena 6 by night, the castle rooftop (2026-10-29, "Checks run for this list": the same picture, the first night arena compared) | done for those | `<scratch>/review/files/rr1/sheet_battle_s1.png` | the other arenas and times of day by the same recipe (`build/cw/worker_tools/rr1/README.txt`), when wanted |
| D3 | The map scene of mission 1 at its start | console | not compared: Dolphin cannot be given input here (`lighting.md` "Comparison with Dolphin": no `SendInput`, a hand-made `.dtm` crashed), and the map needs NEW GAME and the story's dialogues | a console-side input source: a correct Dolphin `.dtm`, or an `[OnFrame]` code cave that writes the pad status from a schedule in a function that has not run before the patch is applied (the effect-start recipe's lesson); or the owner looks at both |
| D4 | The first battle of mission 1 (its arena, the HUD) | console | same as D3: needs the story's input on Dolphin. The arenas themselves are compared through the demo (D2) | as D3 |
| D5 | Shadow edges: in the night castle pair with the same camera (PC frame 2735, Dolphin dump 2844) the monsters' floor shadows differ at their edges by a few pixels (an offset or a different softness); the shadow areas themselves agree | open (low) | `<scratch>/review/files/rr1/crop_shadow.png` (PC, Dolphin, difference x6); frames in `<scratch>/work/rr1/pc/s15/frame_02735.png`, `<scratch>/work/rr1/dol/a6n_s1/f002844.png` | compare the shadow map pass (bias, texel snap, filter) on a still frame; the monsters' animation phase also differs a little, so a still scene (the debug PREVIEW) is the cleaner test |

## Documentation out of date (found while sweeping)

| # | Doc | What | Status |
|---|---|---|---|
| U1 | `effects.md` | the opening and "What is not verified" describe 104/111 C modules and "129 modules still run as the stub"; all 233 run C now | done (a dated note at the top, 2026-10-29) |
| U2 | `sound-host.md` "Not verified / next" | says the battle's hit sounds do not play because the effect modules are stubs | done (dated note) |
| U3 | `lighting.md` "Not verified", `audio.md` "The battle's own sounds" | "the effect modules are stubs", "attacks whose module is not complete yet are still silent" | done (dated notes; `lighting.md` also records the night arena comparison) |
| U4 | `playability.md` "Open issues and not verified" | said S20, S21, Seto's ending and story 3 were not played | done (corrected with this list) |

## Owner's hands, eyes and ears (everything a script cannot do)

| # | Check | Where the steps are |
|---|---|---|
| H1 | A real mouse: in the game (`mouse.enabled = true`) and in the F1 menu | `mouse.md` "What a person should check with a real mouse" (stages 1-3); `settings-menu.md` "Not verified" |
| H2 | Real keys and a real gamepad (its own mapping, rumble, hot-plugging with the menu open); Alt+Enter with the menu open | `input.md`, `settings-menu.md` "Not verified" |
| H3 | The Mods tab: enable, reorder, Apply now, Open mods folder | `mods.md` "Not verified, and known limits" |
| H4 | A listening test: music, menu sounds, battle sounds, the movie | `audio.md` "Not verified" |
| H5 | High-DPI scaling and fullscreen on the primary monitor | `display.md` "Not verified" |
| H6 | Playing a mission or two without cheats in real time | `playability.md` "Without cheats" |

## Checks run for this list (2026-10-29)

Review build `<scratch>/review` (RelWithDebInfo, this branch). Every run windowed on monitor 2, muted, scratch card folders under
`<scratch>/work/rr1` (game content stays there, outside the repository).

* `--selftest`, default 4:3 window: `[selftest] 0 failure(s)`, 1,653 PASS lines (the HUD projection checks need a wide window: skipped).
  Again with `--window 1280x720 --aspect wide`: 1,655 PASS, `[selftest] 0 failure(s)`. The table-value comparison is skipped without
  `PORT_SELFTEST_DOL` (the merged build's 1,659 includes it). Logs: `<scratch>/work/rr1/selftest.log`, `selftest_wide.log`.
  After R1 (2026-10-29): 1,663 and 1,665 PASS, 0 failures; the table-value comparison now always runs on the disc (`PORT_SELFTEST_DOL`
  is gone) and the doldata checks were rewritten for the program without built-in data (`dol-data.md`, "Verification (2026-10-29, R1)").
* `playability_flows.py win`: `[check] PASS: mission 1 won: the Team Make Up menu of mission 2 (mission = 1, gold 2873)`,
  `[check] PASS: mission 2 map: 6 bases, 1,1,0,1,1,1`, `0 check(s) failed` (`<scratch>/work/rr1/win.log`).
* First run with no settings file (R12, `<scratch>/work/rr1/firstrun/`).
* **Dolphin against PC** (D1, D2). PC: the review build, `PORT_SEED=15` (the demo picks mission 2, arena 6 castle rooftop, night),
  640x480 4:3, 30 fps, MSAA off, 32 shots from game frame 1400 to 2900. Dolphin 2609 through the guarded launcher with the demo steered
  to the same mission, arena, time of day and army slot 1 (`mkpatch.py --mission 2 --slot 1 --arena 6 --tod 2`), raw 640x480 frame
  dumps, every third kept; two runs (slot 0 first: other enemy monsters), no window on monitor 1, no guard move. Each PC shot is paired
  with the Dolphin dump that differs least (`build/cw/worker_tools/rr1/align.py`); both sides play the opening movie, so the title
  frames line up.
  * Title, 6 pairs: mean absolute difference 0.89 to 0.98 of 255; what differs is the PUSH START pulse and the edges of the models
    (animation phase). Same picture.
  * Night castle arena, 7 pairs: where the camera is the same (PC 2240, 2537, 2735 against dumps 2352, 2859, 2844) the mean difference
    is 1.4 to 2.2; floor (34, 29, 40) against (33, 28, 40) and sky (15.0, 13.2, 17.1) against (15.0, 13.1, 17.1) in RGB. The scenery
    beyond the parapet (the domed tower, the trees), the stars and the night fog are the same on both: C8's fix agrees with the console
    at this size. The other pairs differ because the battle's camera and timing diverge after a few seconds (the console's battle draws
    its own random numbers), not because of the picture; the blue flame attack that the PC shows at 2636 is drawn by the console too
    (dump 2703, another camera).
  * One small difference: at the same camera the edges of the monsters' shadows on the floor differ by a few pixels (D5).
  * Sheets for the owner (game content, outside the repository): `<scratch>/review/files/rr1/sheet_title.png`,
    `sheet_battle_s1.png` (columns PC, Dolphin, difference x4), `pair_blue.png`, `crop_shadow.png`. Raw frames:
    `<scratch>/work/rr1/pc/s15/`, `<scratch>/work/rr1/dol/a6n_s1/`.
