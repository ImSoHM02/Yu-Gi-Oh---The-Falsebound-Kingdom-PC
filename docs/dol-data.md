# Game data from the disc's main.dol (2026-10-18, no built-in data since 2026-10-29)

**Since 2026-10-29 (release blocker R1, `release-checklist.md`) the PC executable carries no game data.** The decomp's `card_tables.c`
(arenas, stages, monsters, marshals, skill cards, growth, experience, card numbers, the skill card names) is not compiled for the PC,
`card_data.c` is compiled through a generated copy without `card_data_missions.inc` (missions, debug duels, start units, mission counts;
`port/tools/gen_pc_sources.py`), and the build reads no `main.dol`: the build-time extractor (`extract_dol_data.py`, `dol_data.toml`, the
generated `dol_data_gen.c` with the text bank, the font and the event scripts) and `PORT_DOL` are gone. Every table, the text bank, the
font, the skill card names and the cut-scenes are read from the `main.dol` inside the opened disc image once at start
(`port/src/port_dol_data.c`, `port/src/port_events.c`; Aurora's `DVDGetDOLLocation`), retail or edited. The content scan
(`port/tools/content_scan.py`, below) checks a release for leftovers.

History: from 2026-10-18 to 2026-10-29 the program had its own copy of every table and used the disc's only when the disc's `main.dol` was
not the retail one; a table that failed its check fell back to the built-in copy. Both the copy and the fallback are gone.

## What happens at start

`pc_main.c` opens the disc image, then calls `port_doldata_start_check`: the disc's `main.dol` is decoded table by table (below) and the
cut-scene block is read (`events.md`). Since 2026-10-29 both are part of `port_disc_open` (`disc.md`), after the header check (`GYFEA4`),
for whichever source named the image (`--disc`, `YUGIOH_DISC`, `disc.path` or the start-up dialog); a refused image is followed by a
fresh read for the next one.

* Every table is read at its address through the DOL's section table, turned into the game's host type once (big-endian members swapped,
  bit-fields taken from the top of their byte or halfword as CodeWarrior allocates them; texts and the font stay what the game expects),
  checked, and becomes **the original** of that table: the game's writable copies (`port_data_tables.c`, `text_host.c`) are filled from it.
* **No fallback.** When a table fails its check (or the cut-scenes cannot be read), the game does not start: exit status 1 and the message
  below on stderr; when nobody sees stderr (started from Explorer or a shortcut, `port_console_present()`), also in a message box, as for
  "Cannot open the game disc image" (`crash-reports.md`, "Exit paths"). Example (a monster's growth class set to 15):

      The game data on this disc image cannot be used: the table "Monsters" of its main.dol (0x80175540) fails its check: monster 5:
      growth class 15, energy 2 or speed 1 is out of range (0-11, 0-12, 0-4). Use an image of your own Yu-Gi-Oh! The Falsebound Kingdom
      disc (USA, GYFEA4), unchanged or edited with the toolkit.

  When more than one table fails, the first one is named with its reason and the others are listed ("Other tables that fail: ...").
  Each failing table also gets a `[doldata] <table>: the disc's table fails its check: <reason>` line in the log.
* The retail `main.dol` (SHA-1 `1fad2150196a99221f9f52bf748eb25b17076825`) prints nothing. Another one prints one line:
  `[doldata] the disc's main.dol (not the retail one, SHA-1 ...): 17 of 17 tables read, 2 of them changed`.
* "Changed" compares the SHA-1 of the table's bytes in the disc's `main.dol` with the retail game's (`k_tab` in `port_dol_data.c`: hashes,
  not data).
* An image edited by the toolkit (its Text & Data tab, `fk_data apply`, or its `.fkp` patch on your disc) always passes: the checks are the
  toolkit's own accepted ranges.

| Table | Address | Read as | Check (the toolkit's accepted ranges) |
|---|---|---|---|
| monsters | `0x80175540`, 187 x 0x3A | `MonsterDef` | growth class 0-11, energy 0-12, speed 0-4, special module 0-310 or 4095, HP/ATK/DEF up to 9999, required levels up to 99 |
| card numbers | `0x80179092`, 0xBC x u16 | `u16` | monsters' up to 9999 |
| marshals | `0x80177F9E`, 57 x 0xA | `MarshalDef` | growth class 0-9, stats 0-10 |
| skill cards | `0x801788BE`, 61 x 0xE | `SkillDef` | effect module 0-310 or 4095 |
| monster growth, experience, marshal growth, affinity bonuses and thresholds | `0x801782A0`, `0x801781D8`, `0x80178750`, `0x8017876E`, `0x801788B8` | `GrowthRec`, `u16`, `u8`, `u16`, `u8` | none (every value is valid) |
| arenas | `0x8015B230`, 20 x 0x990 | `ArenaDef` | fog type 0-5; fog distances, light positions and targets, camera positions and `cam_max` finite floats |
| stages | `0x80167170`, 0xE3D0 | `StageTable` (27 stages and the three blank records) | as arenas |
| missions and enemy armies | `0x80159118`, `0x80159D4C`, `0x8015A8F4` (22, 21, 10 x 0x8E) | `MissionDef[53]`, then the three counts | the counts at `0x8015AFFC` are 22, 21, 10; stage 0-26; unit limit 0-10; every enemy unit as below |
| start units | `0x8015B000`, 30 x 0x11 | `UnitSetup` | levels up to 99, monster ids 0-176 or 255, skill cards 0-60 or 255 |
| debug duels | `0x8015AE80`, 20 x 0x13 | `BattleSetup` | variant 0-2, the opponent unit as above |
| text bank | start table `0x800ECAA0` (4,791 x u32), glyph codes `0x800F157C` (179,360 x u16) | host-order copies | every message walked as the game's decoder walks it (below) |
| font | `0x80148EBC`, 0x10084 bytes | the TPL bytes | a TPL whose images and palettes lie inside it (a trial conversion) |
| skill card names (`skill_dev_names`) | pointer table `0x80178C14` (61 x u32), the names after it | `char[61][48]`, the game's `skill_dev_names` point at them | every pointer inside `main.dol`, every name shorter than 48 bytes |

Every value of the retail tables lies inside these ranges (checked 2026-10-29), so the retail disc needs no exception; until 2026-10-29 a
value outside them was also accepted where the built-in table had the same value, which no longer exists. The arrays of missions are read
one by one: the 21-entry array is followed by two bytes of padding (handbook 4.5). The mission counts are copied into the game's
`mission_counts` (read-only in the toolkit; the check makes sure they are the arrays' sizes). The skill card names are not used by the game
code (a developer table; two of them are Japanese, stored in Shift-JIS on the disc).

**The text bank, whatever its layout.** The toolkit writes the bank in place (an edited message in its own room or in room freed by shorter
edits), repacked in message order, or with identical messages and message endings stored once (the shared layout, about 44,900 bytes
freed), and its cut-scene code patch puts its tables into the freed end of the region. The game finds a message only through the start
table, and so does the port: the bank is copied whole (start table and the whole region, byte-swapped), and every one of the 4,791 entries
is walked node by node as `text_get_message`/`text_expand_node` walk it, with every read bounded by the region, every reference node's target id
below 4,791, references at most four deep and at most 4,096 nodes per message. Any failure (a start past the region, a message without an
end mark, a reference to a message that does not exist or to itself) refuses the disc. Text mods then append to the copy as before
(`text_host.c`).

**The font** is copied once more when the game registers it (`asset_host.c`): the converted TPL points into that copy, which lives as long
as the process. `font_image` is now only the token `text.c` passes to `asset_register` (4 bytes in the program).

**What is not read from `main.dol`:** code (the port runs its own compiled code; it only looks for the console boot patch of the debug
menu, `debug-menu.md`). Each decompiled unit's own constants (strings, float literals, lookup tables, archive offsets) are compiled in, as
in every decompilation; the content scan lists them.

## The order

**disc < data mods < cheats.** The disc's tables are the originals that `port_data_tables_reset` and `port_text_reset` copy into the tables
the game reads; mods are installed on top of those copies (and an install starts with a reset, so disabling a mod goes back to the disc's
values); cheats work on the game's state on top of everything. A mod that sets `[monster.0] base_atk` wins over the disc for that member
only; every other change of the disc stays.

## Missions, start units and debug duels are writable (and moddable)

The missions are reached by the game only through the pointer table `mission_defs`; the port defines it and points its three entries at
its own copy (`port_missions`, `port_data_tables.c`: each story's retail missions, followed since 2026-10-30 by room for 16 new missions of
mods, [new-missions.md](new-missions.md)). The start units, the debug duels and the mission counts are read by name; the PC
copy of `card_data.c` declares them `extern` and `port_data_tables.c` defines them (writable). No decomp edit is needed any more for this:
`card_data_missions.inc`'s `CARD_DATA_RW` guard (`const` on the GameCube, nothing under `TARGET_PC`, 2026-10-18) is not compiled on the PC
now; it is harmless and could be dropped on the decomp side.

The three are also **data-mod tables**, with the toolkit's member names so its edits files load as mods: `[mission.<story>.<n>]` (`stage`,
`deploy_max`, `allowed`, `required`, `enemy.<0-7>.marshal_level`, `.marshal`, `.monster.<0-2>.level`, `.id`, `.skill`),
`[start_unit.<story>.<n>]` (the unit members), `[debug_duel.<set>.<n>]` (`scene_arg`, `variant`, `foe.<unit members>`). `--dump-data`
writes `mission.toml`, `start_unit.toml` and `debug_duel.toml` next to the other files.

## Switches and readouts

* There is no switch for other data: `PORT_DOLDATA=build` and `PORT_EVENTS=build` are gone with the built-in data.
* Developer tab, "Game data (the disc's main.dol)": the retail or an edited `main.dol`, the SHA-1, the cut-scenes' source and, for an
  edited one, one row per table: changed or as in the retail game.
* `yugioh_fk --dump-data <dir> --disc <image>` (or `YUGIOH_DISC`): the tables and text of that image as mod files (the header of each file
  says retail or edited), `events.bin`/`events.txt`, and `host/<table>.bin`, every table as the program holds it (host layout), for the
  content scan. Without a disc it refuses ("--dump-data needs --disc"); a disc whose tables fail their checks is refused with the start
  check's message. All of it is game content: keep it outside the repository.

## Content scan

`python port/tools/content_scan.py --dol <the disc's main.dol> [--host-tables <dir>/host] [--list] <release folder or files>`

Looks for every run of 32 bytes or more in the release files (a folder: `yugioh_fk.exe`, every `.dll`, every file under `fonts/` and
`data/`) that equals bytes of `main.dol`'s initialised data sections, in four forms: as they are (big-endian), every halfword swapped,
every word swapped, and the host-layout tables `--dump-data` writes (`--host-tables`). Runs with too little information (one or two byte
values, a period of at most 4 bytes, a counting sequence of bytes, halfwords or words: zero fill, ASCII tables, UTF-16 alphabets) are
skipped. Each hit is reported with its `main.dol` address, the symbol of `config/GYFEA4/symbols.txt` and the unit of `splits.txt`, and
classified: **CONTENT** (inside a game table, the text bank, the font, the event scripts, the cut-scene ids or the skill card names: a bug
in a release) or **code** (anything else: a unit's own constants, which the decompiled code defines). Exit status 1 when there is a
CONTENT hit. It reads `main.dol` and the files and prints only addresses, sizes and names.

Results (2026-10-29, `<scratch>/review` builds, retail `main.dol`, host tables of the retail disc):

| Build | `yugioh_fk.exe` (bytes) | CONTENT | code | DLLs, `fonts/` |
|---|---|---|---|---|
| before (the merged tree, `09730c40`) | 12,378,112 | 42 hits, 599,927 bytes: the text bank (index and glyph codes, 378 KB), the font (66 KB), the event scripts (25 KB) and their ids, every card table and the missions | 130 hits, 14,460 bytes | 2 code hits (SDL3: a THP Huffman table, Dawn: MSL's `ctype` table) |
| after | 11,778,048 | **0** | 131 hits, 14,497 bytes | the same 2 |

What the code hits are (after; every one is an array or literal the decompiled units define): HSD and SDK strings and constants (`pobj.c`,
`texp.c`, `jobj.c`, `class.c`, `robj.c`, `tobj.c`, `video.c`, ...), `model.c`'s per-scene offset tables (`scene_offsets_battle*`,
`scene_offsets_local*`, 4.7 KB) and display parameters, the sine tables (`sin.c` 4.1 KB, `sin_table.c`), `asset_path.c`'s ASCII-to-Shift-JIS
table and archive names, `ui.c`'s layout bytes, `event.c`'s archive member offsets (`evt_scene_mrg_offsets`) and strings, the sound
driver's volume and pitch curves (`sound_if.c` `snd_cue_stems`, `sd_stream.cpp`), float constants of `battle.c`, `hud.c`,
`unit_8009C110.c`, `title.c`, MSL's `__lower_map`. None is table, text, font or script content; the largest single run is the 4,106-byte
sine table.

## Tests

Self test (`port_selftest_doldata.c`, 42 checks; the `main.dol` is the opened disc's and must be the retail one): SHA-1 test vectors; the
retail `main.dol` is recognised, all 17 tables decode and pass their checks, the bytes of each table have the retail SHA-1 (none marked
changed); **the decode against the retail values** without any copy of them: the SHA-1 of the mod-format dump of every table member
(`port_data_dump`) and of all 4,791 messages (`port_text_dump`), and of the 61 skill card names, established from the last build that
compiled the tables in (its `--dump-data` of the built-in tables and this build's dump of the retail disc are member for member the same);
the font byte for byte, the mission counts, monster 0's attack and HP; a changed copy made in the test (a monster's attack and growth class,
an arena light, a mission's unit limit and enemy monster, a start unit, a debug duel, the experience table, and the text bank rewritten in
reverse message order with shared runs kept shared) is read, the game's tables (through the game's own names and `mission_defs`) hold the
disc's values and all 4,791 messages read the same; the order (a data mod's member wins, the disc's other changes stay, a text mod wins, a
reset goes back to the disc's values); refusals (a growth class of 15, a message start past the region, a changed mission count, a broken
font, fog type 9, monster id 200 in a start unit, a skill card name outside `main.dol`: each table is refused with its reason, the others
are still read, and the start check names the first with its reason and lists the others); the start check accepts the retail `main.dol`;
the text checker (a reference to message 16383, a message off the end of the region, a message that references itself); an empty and a
cut-off DOL; 60 randomly damaged copies load without a crash. `port_selftest_moddata.c` "table values" compares every member of the
monsters, marshals and skill cards and the plain tables with the disc's bytes a second, independent way (it used to need `PORT_SELFTEST_DOL`;
it now always runs on the disc).

## Verification (2026-10-29, R1)

Build `<scratch>/review` (x64, clang-cl, RelWithDebInfo); every run windowed, muted, `PORT_WINDOW_POS=2080,100`, scratch card, settings and
crash folders under `<scratch>/work/r1data`.

| Check | Result |
|---|---|
| Self test, default 4:3 window | 1,663 PASS, `[selftest] 0 failure(s)` (1,653 before: the doldata checks went from 36 to 42 and the "table values" checks from 3 to 7, since they now run on the disc without `PORT_SELFTEST_DOL`; one events check renamed) |
| Self test, `--window 1280x720 --aspect wide` | 1,665 PASS, 0 failures (1,655 before, the same +10) |
| `playability_flows.py win` | `mission 1 won: the Team Make Up menu of mission 2 (mission = 1, gold 2873)`, `mission 2 map: 6 bases, 1,1,0,1,1,1`, 0 failed (as before) |
| `--dump-data --disc <retail>` against the old build's `--dump-data` (built-in tables) | all 16 files byte-identical (every table, `text.toml`, `events.bin`, `events.txt`); the new `host/` folder holds the 17 tables |
| A toolkit edit (`fk_data apply`: monster 0 HP 3328, ATK 5404, message 183 "Azure Doom Dragon (Test)") | `[doldata] ... 17 of 17 tables read, 2 of them changed`; challenge Team Make Up, INFO of monster 0 at level 80: "Azure Doom Dragon (Test)", HP 4240, ATK 7443 (retail disc: "Blue-Eyes White Dragon (Azrael)", 2812, 5039) |
| The cut-scene number test image (`<scratch>/files/cutscene_number_test/`) | `--dump-data`: 17 of 17 tables, 1 changed; `[events]` the code patch, 52 cut-scenes |
| A disc with monster 5's growth class set to 15 | exit status 1, the start check's message on stderr (above), no crash report; `--dump-data` on it refuses with the same message |
| `--dump-data` without a disc | exit status 1, "--dump-data needs --disc <GYFEA4 image> (or YUGIOH_DISC): the program has no game data of its own." |
| GameCube build (`python configure.py && ninja` in the worktree, `event.c` edited) | `build/GYFEA4/main.dol: OK` |

Not verified: the message box itself (the runs had stderr, so only the log line was shown; the box is the same call as the disc-open
failure's); a person using the Developer tab readout after this change; images made by other editors than the toolkit; Linux.

## Seeing the edits on PC (for testers)

Make a patched image with the toolkit (Text & Data tab, or `fk_data apply <your iso> <edits.toml> --out-iso <new.iso>`), or apply a `.fkp`
patch to your own disc (`fk_isotool patch --disc <your iso> --out <new.iso> --patch <mod.fkp>`), and start the port on it:
`yugioh_fk --disc <new.iso>`. The log's `[doldata]` line says how many tables changed; the Developer tab lists them. A changed monster name
shows in challenge mode's Team Make Up (NEW GAME, CHALLENGE, any level and hero, a marshal, the first slot); a changed arena light in any
battle in that arena at that time of day.
