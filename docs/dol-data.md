# Game data from the disc's main.dol (2026-10-18)

The PC port compiles the game's static tables into the program (`card_tables.c`, `card_data.c`) and took the text bank and the font from
the `main.dol` that was read when the program was configured (`port/tools/extract_dol_data.py`). An image changed by the toolkit's
Text & Data tab (`fk_data apply`, the tab's patched image or `.fkp`) therefore played with the retail data on PC, while Dolphin and the
console played the changes. Now `port/src/port_dol_data.c` reads the `main.dol` inside the opened disc image once at start (Aurora's
`DVDGetDOLLocation`, as `port_events.c` already did for the cut-scenes since 2026-10-17).

## What happens at start

* **Retail `main.dol`** (SHA-1 `1fad2150196a99221f9f52bf748eb25b17076825`): nothing is read; the built-in data is used. It is the same data
  (the self test decodes the retail `main.dol` and compares every table byte for byte with the built-in one), so a retail disc plays exactly
  as before.
* **Any other `main.dol`**: every table below is read at its address through the DOL's section table, turned into the game's host type once
  (the typed byte-swap of the build-time extractor: big-endian members swapped, bit-fields taken from the top of their byte or halfword as
  CodeWarrior allocates them; texts and the font stay what the game expects), checked, and used as **the original** of that table. A table
  that fails its check stays the built-in one; the reason is printed (`[doldata] Monsters: the disc's table is not used (...)`) and shown in
  the Developer tab. The other tables are still read.
* No disc image (`--dump-data` without `--disc`, tools): the built-in data.

| Table | Address | Read as | Check (the toolkit's accepted ranges) |
|---|---|---|---|
| monsters | `0x80175540`, 187 x 0x3A | `MonsterDef` | growth class 0-11, energy 0-12, speed 0-4, special module 0-310 or 4095, HP/ATK/DEF up to 9999, required levels up to 99 |
| card numbers | `0x80179092`, 0xBC x u16 | `u16` | monsters' up to 9999 |
| marshals | `0x80177F9E`, 57 x 0xA | `MarshalDef` | growth class 0-9, stats 0-10 |
| skill cards | `0x801788BE`, 61 x 0xE | `SkillDef` | effect module 0-310 or 4095 |
| monster growth, experience, marshal growth, affinity bonuses and thresholds | `0x801782A0`, `0x801781D8`, `0x80178750`, `0x8017876E`, `0x801788B8` | `GrowthRec`, `u16`, `u8`, `u16`, `u8` | none (every value is valid) |
| arenas | `0x8015B230`, 20 x 0x990 | `ArenaDef` | fog type 0-5; fog distances, light positions and targets, camera positions and `cam_max` finite floats |
| stages | `0x80167170`, 0xE3D0 | `StageTable` (27 stages and the three blank records) | as arenas |
| missions and enemy armies | `0x80159118`, `0x80159D4C`, `0x8015A8F4` (22, 21, 10 x 0x8E) | `MissionDef[53]` | the counts at `0x8015AFFC` are 22, 21, 10; stage 0-26; unit limit 0-10; every enemy unit as below |
| start units | `0x8015B000`, 30 x 0x11 | `UnitSetup` | levels up to 99, monster ids 0-176 or 255, skill cards 0-60 or 255 |
| debug duels | `0x8015AE80`, 20 x 0x13 | `BattleSetup` | variant 0-2, the opponent unit as above |
| text bank | start table `0x800ECAA0` (4,791 x u32), glyph codes `0x800F157C` (179,360 x u16) | host-order copies | every message walked as the game's decoder walks it (below) |
| font | `0x80148EBC`, 0x10084 bytes | the TPL bytes | a TPL whose images and palettes lie inside it (a trial conversion) |

A unit value outside the toolkit's ranges is accepted where the built-in table has the same value at the same place (none does today; the
rule is there so that a quirk of the retail data can never make a table fall back). The arrays of missions are read one by one: the 21-entry
array is followed by two bytes of padding (handbook 4.5).

**The text bank, whatever its layout.** The toolkit writes the bank in place (an edited message in its own room or in room freed by shorter
edits), repacked in message order, or with identical messages and message endings stored once (the shared layout, about 44,900 bytes
freed), and its cut-scene code patch puts its tables into the freed end of the region. The game finds a message only through the start
table, and so does the port: the bank is copied whole (start table and the whole region, byte-swapped), and every one of the 4,791 entries
is walked node by node as `text_get_message`/`text_expand_node` walk it, with every read bounded by the region, every reference node's target id
below 4,791, references at most four deep and at most 4,096 nodes per message. Any failure (a start past the region, a message without an
end mark, a reference to a message that does not exist or to itself) keeps the built-in bank. Text mods then append to the copy as before
(`text_host.c`).

**What is not read from the disc:** the skill card names (`skill_dev_names`, a table of pointers the toolkit does not edit), the mission counts
(read-only in the toolkit; checked, not used), code. The cut-scenes come from the disc through `port_events.c` (`events.md`).

## The order

**built-in < disc < data mods < cheats.** The disc's tables become the originals that `port_data_tables_reset` and `port_text_reset` copy
into the tables the game reads; mods are installed on top of those copies (and an install starts with a reset, so disabling a mod goes back
to the disc's values, not to the built-in ones); cheats work on the game's state on top of everything. A mod that sets `[monster.0] base_atk`
wins over the disc for that member only; every other change of the disc stays.

## Missions, start units and debug duels are now writable (and moddable)

The missions are reached by the game only through the pointer table `mission_defs` (`.data`); the port points its three entries at its own
copy (`port_missions[53]`, `port_data_tables.c`) and the compiled arrays stay the built-in originals: no decomp edit. The start units and the
debug duels are read by name, so `src/game/card_data_missions.inc` defines them with `CARD_DATA_RW`, which is `const` on the GameCube and
nothing under `TARGET_PC` (decomp edit, below); the port saves the compiled values before the first reset.

The three are also **data-mod tables** now (the "Not done yet" item of stage 2), with the toolkit's member names so its edits files load as
mods: `[mission.<story>.<n>]` (`stage`, `deploy_max`, `allowed`, `required`, `enemy.<0-7>.marshal_level`, `.marshal`,
`.monster.<0-2>.level`, `.id`, `.skill`), `[start_unit.<story>.<n>]` (the unit members), `[debug_duel.<set>.<n>]` (`scene_arg`, `variant`,
`foe.<unit members>`). `--dump-data` writes `mission.toml`, `start_unit.toml` and `debug_duel.toml` next to the other files.

### Decomp edit (GameCube build byte-identical)

`src/game/card_data_missions.inc`: a macro before the debug duels,

    #ifdef TARGET_PC
    #define CARD_DATA_RW
    #else
    #define CARD_DATA_RW const
    #endif

and `CARD_DATA_RW` instead of `const` on `debug_duels` (debug duels) and `start_units` (start units). Gate: `python configure.py && ninja`
prints `build/GYFEA4/main.dol: OK`.

## Switches and readouts

* `PORT_DOLDATA=build`: the built-in tables, text and font for the run, whatever the disc (for comparisons); it also keeps the built-in
  cut-scenes (as `PORT_EVENTS=build`, which still works on its own).
* Developer tab, "Game data (the disc's main.dol)": where the data came from (no disc, forced, retail, changed), the SHA-1, the cut-scenes'
  source and, for a changed `main.dol`, one row per table: from the disc (changed or the same as the built-in one) or built-in with the
  reason.
* `yugioh_fk --dump-data <dir> --disc <image>`: the tables and text of that image (the header of each file says so); without `--disc`,
  the built-in ones as before.

## Tests

Self test (`port_selftest_doldata.c`, 32 checks; the `main.dol` is the opened disc's, else `PORT_SELFTEST_DOL`, else
`orig/GYFEA4/sys/main.dol`): SHA-1 test vectors; the retail `main.dol` is recognised and nothing is read; every table decoded from the retail
`main.dol` (forced) equals the built-in one byte for byte; a changed copy made in the test (a monster's attack and growth class, an arena light,
a mission's unit limit and enemy monster, a start unit, a debug duel, the experience table, and the text bank rewritten in reverse message order
with shared runs kept shared) is read, the game's tables (through the game's own names and `mission_defs`) hold the disc's values and all 4,791
messages read the same; the order (a data mod's member wins, the disc's other changes stay, a text mod wins, a reset goes back to the disc's
values; without the disc the built-in ones are back); fallbacks (a growth class of 15, a message start past the region, a changed mission count,
a broken font, fog type 9, monster id 200 in a start unit: each table falls back with its reason, the others are still read); the text checker
(a reference to message 16383, a message off the end of the region, a message that references itself); an empty and a cut-off DOL; 60 randomly
damaged copies load without a crash.

## Verification (2026-10-18)

Build `<scratch>/review` (x64, clang-cl); every run windowed, muted, `PORT_WINDOW_POS=2080,100`, scratch card, settings and crash folder.

| Check | Result |
|---|---|
| Self test, retail disc, blank settings | 1,476 PASS, 0 failures (main: 1,444) |
| `--dump-data`, retail | the 13 files of before byte-identical (with and without `--disc`); three new files (`mission`, `start_unit`, `debug_duel`) |
| Screenshots, retail disc (title frames 1000/1200/1400, battle demo `PORT_SEED=1` frames 2600/3400/4200, challenge Marshal Select, formation, monster grid, INFO) | pixel-identical to the build before |
| `--dump-data --disc <patched>` against `fk_data dump` of the same image | 53,852 members and 4,787 messages equal (the port's 187 `basic_effect` values have no toolkit counterpart); the same on the retail image and on the cut-scene-number test image |
| Patched image (monster 0 name, HP, ATK, growth class 2 levels 1-5, a 217-character message forcing the shared layout, arena 4 night lights, mission 0.0 unit limit and enemy unit, a start unit, a debug duel) | the log reports 16 of 16 tables read, 7 changed; Team Make Up shows "Azure Doom Dragon (Test)" with HP 3328 / ATK 5404 against 2812 / 5039 |
| Arena 4 night lights red (battle demo `PORT_SEED=1`, an image with only that change) | the ground and the monsters are lit red in the same scene as the retail run |
| A data mod (`[monster.0] name`, `base_atk`) over the patched image | the mod's name and attack, the disc's HP |
| Cut-scene number test image (`<scratch>/files/cutscene_number_test/`) | the opening shows its edited line ("SIC Domino Labs. This is the place!", message 2511, from the disc's shared text bank) and the new cut-scene 51 (id 9100/0) plays its three lines |

| Developer tab readout (scripted menu, frame capture) | "16 of 16 tables from the disc, 7 of them changed", one row per table; the seven edited tables marked changed, the others "same as built-in" |

Not verified: a person using the Developer tab (it was driven by the menu script); images made by other editors than the toolkit; Dolphin
(not run: the edits are the toolkit's, which were checked in Dolphin when the Text & Data tab was made). With the first patched image the battle
demo of `PORT_SEED=1` picks another battle (mission 1, arena 5, morning instead of mission 4, arena 4, night), presumably because the changed
missions or growth rows change the demo's random draws (not investigated); the red-light check therefore used an image with only the light change.

## Seeing the edits on PC (for testers)

Make a patched image with the toolkit (Text & Data tab, or `fk_data apply <your iso> <edits.toml> --out-iso <new.iso>`), or apply a `.fkp`
patch to your own disc (`fk_isotool patch --disc <your iso> --out <new.iso> --patch <mod.fkp>`), and start the port on it: `yugioh_fk --disc <new.iso>`. The log's `[doldata]` line says how many
tables were read from the disc and how many of them changed; the Developer tab lists them. A changed monster name shows in challenge mode's
Team Make Up (NEW GAME, CHALLENGE, any level and hero, a marshal, the first slot); a changed arena light in any battle in that arena at that time
of day. To compare with the retail data on the same image, start it with `PORT_DOLDATA=build`.
