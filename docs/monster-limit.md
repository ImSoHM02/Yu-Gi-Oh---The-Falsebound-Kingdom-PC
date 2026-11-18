# Raising the new-monster limit (design and as built, 2026-10-31)

State: **implemented** (lane MONLIMIT, steps 1-4 and 6 of section 15; step 5, the card-menu jump layer, is a lane of its own). Section 17
says what was built, every deviation from this design and the measurements; sections 1-16 are the design as written by MONRESEARCH (base
`49001835`), kept as the reasoning. Owner's answers to section 14 (2026-10-31): cap 10,000, the migration with a backup, `book_order`
16-bit, fixed ids in scripts for now. Before: a mod could add 68 monsters (ids 0xBB..0xFE, 8-bit ids, `MONSTER_NONE` 0xFF on PC). The owner asked for a limit "as high as we can
go". This document gives the cap, every limit with its number, the id scheme, the save and mod format changes, the change list by file,
the tests and the steps in commit order, precise enough to implement without repeating the search. The game-side site list (what the
decomp code does with an id, with line numbers) is `decomp/docs/new-monsters.md` section 12; this file refers to it as **NM12.x**.

Measuring tools (site scan, script scan, save-size calculator, big test mods, start-up timer) are in the main checkout's
`build/cw/worker_tools/monlimit/` (README there).

## 1. Recommendation

**Cap: ids below 10,000 (`MONSTER_CAP` = 10,000 on PC). New monsters get ids 187..9,999 except four reserved ids, so a mod set can add
9,809 monsters**, every one with its own model, picture, texts and stats.

- **Binding limit: the card-number space.** The game finds a model by card number (`model_load(slot, card)` then
  `monster_from_card_number`, NM12.2), so a monster with a model of its own needs a card number no other monster has. Card numbers are
  0..9,998 (9,999 is "none", `model_id >= 0x270F` releases the slot); the 188 retail numbers are distinct, so **9,811** are free. At
  9,809 new monsters every one can have its own model without touching the game's model key.
- **Why not more.** Above about 9,800 new monsters some must share a model with another monster, unless the model key changes
  (section 8.1: card numbers past 9,998, about five more guarded edits in `model.c`, and `ModelSlot.model_id` is an `s16`, so 32,767
  is the next wall; 65,534 also widens `ModelSlot`). The save (28 bytes per id, dense) grows from 37 blocks at 10,000 to 115 blocks at
  32,767 and 227 at 65,535 (measured, 6.2), and the card-menu grid becomes a 3,300-row list already at 10,000 (section 9).
- **Format ceiling.** Ids are `u16` everywhere on PC, `MONSTER_NONE` is 0xFFFF, so raising the cap later is a constant plus the save
  size (a v4 file size; the start-up migration of 6.4 handles it) and, past 9,811 own models, the model key of 8.1.

The owner's trade-off question (section 14, Q1): 10,000 (recommended) or 32,767 (needs the model-key change, a 115-block save and a
better grid UI).

## 2. Every limit, with its number

| # | Limit | Today | Value | Binds at | Evidence |
|---|---|---|---|---|---|
| 1 | id storage width | `u8` fields, 0xFF none | `u16`, 0xFFFF none | 65,535 ids | NM12.2 |
| 2 | ids the game reserves or cannot tell apart | - | 0xFF (byte-wide "none" in scripts, rankings, unit tables, the asset wildcard), 0x1B7, 0x212, 0x213 (text formulas, NM12.4) | 4 ids | NM12.4, 12.5 |
| 3 | `ModelSlot.model_id` / `model_index` | `s16` | ids and card numbers up to 32,767 | 32,767 | model.h:151-152 |
| 4 | card numbers (model key) | `u16`, 0..9,998, 188 used | 9,811 free | **9,811 own models** | card_tables.c:4429, model.c:409 |
| 5 | model record offset `index << 19` (`s32`) | records 0..4,095 | per-monster virtual file (5.2) | 4,096 without the change | model.c:427 |
| 6 | picture archive read whole into the scenery region | 406 records of 0x1240 | retail records only; new pictures per monster (5.1) | 218 new pictures without the change | asset_path.c:545-549 |
| 7 | message index (`port_msg_index`) | 0x10000 entries; 68 x 8 new-monster texts at 4,791..5,334; 0x4000..0x7FFF mods' own lines | new block from 0x10000, 8 per id (5.4) | none (message ids are `int` on every monster path, NM12.6) | src/text_host.c:31-45 |
| 8 | text blob spare | 0x80000 `u16` (1 MB), shared with every override text | grows on demand | about 2,600 monsters with every text given (about 200 glyphs each) | text_host.c:41 |
| 9 | asset registry sub | `u8`, 0xFF wildcard | `u16` (`AssetSub`), 0xFF stays the wildcard | 0xFFFE | NM12.2 |
| 10 | asset registry list | linked list, linear `asset_find` | lazy registration of new pictures (5.1) | heap and per-frame walks with thousands of entries | asset_path.c:596, 624-660 |
| 11 | save image room in the arena | 0x7640 bytes after `SaveCtx` (image at most 0x6000, data at most 0x1C00) | host buffer (6.3) | about 277 ids (dense) without the change | NM12.6 |
| 12 | save space check | `free_bytes >= 0x6000` | the file's real size (6.3) | any file above 3 blocks | save.c:691 |
| 13 | save file | 3 blocks (v2, 24,640-byte GCI) | 37 blocks at 10,000 ids (303,168-byte GCI) | the 2043-block card, 127 files, shared with other games | 6.2, docs/playability.md:503 |
| 14 | card-menu grid | `grid_top` `u8`; 4 rows per L/R repeat | `u16`; a port jump layer (9) | 777 monsters (overflow); usability from about 1,000 | NM12.2, 12.6 |
| 15 | grid number | `book_order` / `alpha_order` `u8` | unchanged (ties sort by the next key); optional `u16` (9) | - | card_menu.c:2941 |
| 16 | mod scan and id plan | linear key lookups inside loops | hash maps (10) | measured: +0.8 s at 2,000, +3.3 s at 4,000, +10.4 s at 8,000 new monsters (quadratic) | 10 |
| 17 | sound bank, cue slot, basic-attack module | art donor | unchanged (donor tables widened) | - | card.h `MON_ART`, `MON_FX_B` |
| 18 | memory | tables at 0xFF ids | about 5 MB at 10,000 ids (10) | - | 10 |
| 19 | script operands | opcode 36, 41 monster bytes | escape value 0xBA plus a halfword in unread bytes (4) | 255 without the escape | NM12.4, 12.5 |
| 20 | `--dump-data`, cheats lists | `tmp[200]` in the Cheats tab | dynamic | 200 owned monsters | port_menu_cheats.cpp:46 |

## 3. The id scheme

### 3.1 Types and constants

`decomp/include/game/card.h` gets two type names next to the `MON_*` macros (the GameCube side is the original type, so every object stays
byte-identical):

| Name | GameCube | PC | Used for |
|---|---|---|---|
| `MonId` | `u8` | `u16` | `Formation.monster`, `ArmySlotMonster.id`, `UnitSetupMonster.id`, `RankMonster.id`, `CardMenu.list`, the `u8` id locals (NM12.3) |
| `AssetSub` | `u8` | `u16` | `AssetEntry.sub`, every `u8 sub` parameter and unit-local prototype of the asset and picture-drawing functions (NM12.3), the two `(u8)` casts of hub opcode 43 |
| `MONSTER_NONE` | `0xBB` | `0xFFFF` (was 0xFF) | must be larger than every id: 12 `id < MONSTER_NONE` tests (NM12.4) |
| `MONSTER_CAP` / `ROSTER_CAP` | `MONSTER_COUNT` / `ROSTER_COUNT` | 10,000 | table and roster sizes |
| `MON_SCRIPT_ID(cmd, off, byte)` | `(byte)` | `port_script_mon(cmd, off, byte)` (4) | opcode 36 and 41 monster operands |
| `MON_SCRIPT_NONE` | `MONSTER_NONE` | `0xFF` | the three write-backs of opcode 41 (map.c:1993, 2009, 2025): the script byte stays the file's "none" |
| `ASSET_SUB_BAD(sub)` | `(sub) >= 0xFF` | `(sub) == ASSET_ANY \|\| (sub) >= MONSTER_CAP` (with a comment: subs of other kinds are below 0xFF anyway) | the four bounds in asset_path.c |
| `CARD_LIST_ELEM(p)` | `(*(const u8*) (p))` | `(*(const MonId*) (p))` | the 18 comparator reads; `qsort(..., sizeof(MonId), ...)` |

Arrays the game indexes with any `u16` id, including `MONSTER_NONE`, get 0x10000 entries on PC (cheap, and no bound to forget):
`port_mon_flags` (64 KB; `mon_flag()` tests `< 0x10000`), `CardMenu.stats` (1.7 MB of `.bss`; the grid cell under the cursor can be
`MONSTER_NONE`, card_menu.c:2960-2968 reads it by raw offset). Tables only the port indexes get `MONSTER_CAP`: `monster_defs`,
`monster_card_numbers` (plus the blank card at the end; `monster_from_card_number` already answers `MONSTER_NONE` for a number it does
not find), `port_mon_fx_b_table`, `g_mon_skin` (port_fx_skin.c:169), the roster of both sides.

### 3.2 Reserved ids

| Id | Why | Effect |
|---|---|---|
| 0xFF (255) | the byte-wide "none" of opcode 41, of `RankMonster.id` (written 0xFF, card_data.c:79-81, read through "is a roster monster"), of `UnitSetupMonster.id` in the retail tables, and the asset wildcard `ASSET_ANY` | never defined: every byte-wide 0xFF keeps meaning "empty" with no edit, and `MON_IS_ROSTER(0xFF)` stays false |
| 0x1B7, 0x212, 0x213 | `port_mon_msg(id, value)` gets only the formula value: a trait name and a description have the same value for these ids (NM12.4) | never defined; no call site changes (the alternative, 25 text call sites rewritten to name the text, is not worth three ids) |

The escape value of the scripts, 0xBA, is a model-only retail id, not a new one (4). The allocator skips the reserved ids and refuses a
fixed `id` on them with a reason. Today's range 187..254 is untouched, so every existing mod's fixed id keeps its meaning.

### 3.3 Structs whose PC layout changes (measured with the PC compiler)

| Struct | Console size | PC today | PC with `u16` ids | Image? | Who converts |
|---|---|---|---|---|---|
| `Formation` | 4 | 4 | 8 (`u8 marshal`, pad, `u16 monster[3]`) | saved (memory-card image) | the save migration (6.4) |
| `RankEntry` | 0x10 | 0x10 | 0x18 (`RankMonster` becomes 4 bytes) | saved | the save migration |
| `ArmySlotMonster` | 0x24 | 48 (pointers) | 48 (the id takes the pad byte at 0x23) | runtime | - |
| `UnitSetupMonster` / `UnitSetup` | 5 / 0x11 | same | 8 / 26 | **main.dol table** (start units, missions, debug duels) | `port_dol_data.c` decoders, today a `memcpy` of console bytes (`dec_mission`, `dec_start_unit`): field-wise copy |
| `MissionDef` | 0x8E | 0x8E | 214 | main.dol table | `dec_mission` |
| `BattleSetup` | 0x13 | 0x13 | 0x1C | main.dol table (debug duels) | its decoder |
| `CardMenu` | 0x1460 | PC block | `stats[0x10000]`, `list` of `MonId`, `grid_top` `u16` | runtime | - |
| `AssetEntry` | 0x8C | 0x98 | 0x98 (the sub takes the pad) | runtime | - |
| `GameData` | 0x27A0 | 14,704 | 482,456 at 10,000 ids (`.bss`) | its head is the save payload | 6 |
| script commands (`.lsc`) | 16 bytes | same | same | file image | unchanged: the extension lives in unread bytes (4) |

`GAME_STATIC_ASSERT` is off on PC (port_prelude.h:40), so the console asserts of `UnitSetup`, `MissionDef`, `BattleSetup`, `RankEntry`
need no guard; the GameCube build keeps checking the console sizes.

## 4. Scripts: opcodes 35, 36, 41, 43

| Opcode | Operand | Change |
|---|---|---|
| 35 give (map, hub) | `w2` halfword | none: a script can name ids up to 0xFFFE today (the toolkit's checker warns above 0xB0, 13) |
| 43 load picture (map, hub) | `w2` halfword | none in map.c; hub.c's two `(u8)` casts become `(AssetSub)` |
| 36 remove monster (map, hub) | `b3` byte | `MON_SCRIPT_ID(cmd, 3, ARG_B(3))` / `MON_SCRIPT_ID(c, 3, c->arg.b[1])` at the 5 + 5 reads (NM12.4) |
| 41 enemy squad (map) | `b7`, `b12`, `b17` bytes | `MON_SCRIPT_ID` at the three `formation_set` operands (map.c:1980); the raw "empty" tests `== 0xFF` stay; the write-backs use `MON_SCRIPT_NONE` |

**Extension encoding (PC only).** An operand byte of **0xBA** means "the id is a big-endian halfword in the command's unread bytes":

| Operand | Extension halfword | Notes |
|---|---|---|
| op 36 `b3` | bytes 4..5 | unread by both interpreters (NM12.5: retail holds leftover bytes there, never with `b3` = 0xBA) |
| op 41 `b7` / `b12` / `b17` | bytes 22..23 / 24..25 / 26..27 of the command pair (bytes 6..11 of the second record) | unread (the interpreter reads offsets 3..20 and skips the second record) |

`port_script_mon(cmd, off, byte)` returns `byte` unless it is 0xBA, then the halfword (read byte by byte, so `file_convert.c` and
`script_layout.c` stay unchanged: those bytes are not in the layout, the converter leaves them big-endian). 0xBA is a title-model id
(model-only, no roster record): no retail script uses it (measured, NM12.5), `formation_set` would clamp it away and opcode 36 on it
changes nothing visible, so the escape cannot change the meaning of a retail command. The escape also makes `port_mission_select.c`
(it replays opcode 36, :566) and the toolkit's script checker and assembler (13) read the same way.

**How a mod names a monster in a script.** As today: a script names a numeric id, so a monster that a script names needs a fixed `id`
(`[new_monster.<key>] id = N`); ids above 254 in opcodes 36 and 41 are written in the extended form by the toolkit's assembler. The
16-bit space makes fixed-id clashes rare if each mod takes ids from its own range (a convention in the mods documentation). An
optional later step (14, Q4) lets a mod's scripts name monsters by key: the assembler writes a mod-local reference (0xF000 + n, n an
index in the mod's `[script_refs]` list) and the loader rewrites it to the monster's current id when it serves the mod's script file.

## 5. Assets, texts, sounds and effects

### 5.1 Pictures

Today the card menu reads all of `Texture/PICTURE.MRG` (virtual records included) into the scenery region and the port registers every
picture (asset_host.c:204-262, `members[]`/`subs[]` on the stack sized by `MONSTER_CAP`). At 10,000 ids that read would overrun the
region (406 records) and the registry would hold 10,000 entries of 0x98 bytes in the HSD heap, walked linearly on every
`asset_get_image`.

Design (port only, no decomp edit):
- The virtual `PICTURE.MRG` keeps the retail 188 records (and mods' replacements of them). The archive callback registers retail subs
  as today.
- A new monster's picture (own, or its donor's) is served on demand: the port's `asset_load` wrapper (it already exists for minimaps,
  asset_host.c:321) handles kind 1 with a new-monster sub by reading one record (an own picture: a per-monster virtual file
  `Texture/NEWMON/<id>.tpl`; a borrowed one: the donor's record of the retail archive), and a new wrapper of `asset_get_image`
  (the `_decomp` rename the unit already uses for `asset_load`/`asset_register`) registers it on a miss. A small cache (64 entries,
  least recently drawn first out) bounds the registry; the grid draws 12 cells, a battle or the map at most 6 monsters.
- `asset_path.c`'s existing `TARGET_PC` block (`port_mon_picture`) keeps the retail and blank mapping; the "own picture = record
  id + 1" rule goes away with the per-monster files.

### 5.2 Models

- `model.c:420-428`: a `TARGET_PC` block asks `port_mon_model_file(index, name, sizeof name)`: for a new monster with its own model it
  writes the per-monster virtual path `Model/NEWMON/<id>.dat` and the offset 0 (size 0x80000 as before); otherwise the console path.
  No `index << 19` past record 186.
- Card numbers for own models come from a pool: the lowest free number from 1,000 upward in load order, or the mod's `card_number`
  (unique, 0..9,998); today's 9,000 + slot rule (999 numbers) goes. Existing saves do not store card numbers, so the change is free.
- `monster_from_card_number` (card_data.c:193) scans `MONSTER_CAP + 1` entries per call; the port's picture registration called it
  once per id (N^2 / 2 compares). A `TARGET_PC` block in it reads a 10,000-entry card-to-id index that the port fills when the tables
  change (1 block); or keep the scan, which is 10,000 compares per model or picture load (acceptable; the index is optional).

### 5.3 Sounds and basic-attack effects

Unchanged in kind: a new monster uses its donor's bank and cue slot (`MON_ART`) and its donor's or a chosen B module (`MON_FX_B`). The
battle's `u8 id` local (battle.c:4079) must widen before `MON_ART` (NM12.3). `port_mon_fx_b_table` and `g_mon_skin` get `MONSTER_CAP`
entries.

### 5.4 Texts

The retail call sites compute a monster's message id from one of six formulas (handbook section 4.7, "Text ids"); for ids past the table
the six formulas land in six ranges that do not overlap, so a formula's value and the id together tell which text of which monster a call
site means. `MON_MSG(id, value)` (decomp `include/game/card.h`, `port_mon_msg` under `TARGET_PC`) uses that to send new monsters' calls to their own texts (`port_monsters.c`).

New monsters' eight messages move to their own block: message `0x10000 + 8 * (id - 0xBB) + which`; `PORT_MSG_TOTAL` becomes
`0x10000 + 8 * (MONSTER_CAP - 0xBB)` (144,040 entries, 576 KB). The old block (4,791 + 68 x 8) stays reserved so the new missions'
titles and the new stages' base texts keep their numbers (text_host.c `_Static_assert`s). No message id of a monster is stored anywhere
(they are computed per draw), so the move needs no save change. The text blob becomes growable (today a fixed 1 MB spare).

## 6. Save format v3

### 6.1 Layout

The same idea as v2 (the payload is the head of `GameData` up to `player.slot`, the checksum of the original covers it), with the PC
layout at the new cap: roster records for every id up to `MONSTER_CAP`, `Formation` and `RankEntry` with `u16` ids, and the key table
`mon_key[MONSTER_CAP - MONSTER_COUNT][8]` (64-bit FNV-1a of each new monster's key, 0 = none). `SAVEFILE_VERSION` 3.

### 6.2 Size (measured: `save_size.py` compiles the PC headers at each cap)

| Cap (ids) | Payload | File | Blocks | GCI file |
|---|---|---|---|---|
| 255 (today, wide layout) | 6,616 | 24,064 | 3 | 24,640 |
| 1,024 | 28,144 | 45,568 | 6 | 49,216 |
| 4,096 | 114,160 | 131,584 | 17 | 139,328 |
| **10,000** | **279,472** | **296,960** | **37** | **303,168** |
| 32,767 | 916,952 | 934,400 | 115 | 942,144 |
| 65,535 | 1,834,456 | 1,851,904 | 227 | 1,859,648 |

28 bytes per id (a 0x14-byte roster record and an 8-byte key). Aurora's card has 2,043 blocks and 127 files for every game in the folder.

### 6.3 What the game's save code needs

The console's save path (payload, `save_checksum`'s `u16` counter, the three-block space check, the context in a fixed arena region
with room for 0x6000 bytes of image) is in handbook section 3.10, "Save data". The PC build's saves are PC-native: version 3, a
`GameData` with `ROSTER_CAP` roster records, 16-bit monster ids and the key table before `player.slot` (6.1); `save.h`, `save.c` and
`hud.c` carry the `TARGET_PC` blocks below (the widened checksum counter: section 17).

| Site | Change | Why |
|---|---|---|
| `save_get_ctx` (hud.c:730) | `TARGET_PC`: a host block holding `SaveCtx` and room for the image after it (`port_save_ctx()`) | the arena leaves 0x7640 bytes, enough for 3 blocks only (NM12.6); every `image = (ctx + 1)` site in save.c then works unchanged |
| save.c:691 | `TARGET_PC`: compare with the file size rounded to the sector instead of 0x6000 | three blocks are not enough any more |
| save.c read (:725) and write | no change | the size is the build's own layout, which is why old files are converted before the card mounts (6.4) |

### 6.4 Converting older files (v1, v2) and other caps

The game reads `data_size_aligned + 0x200` bytes and writes into the existing file without resizing it, so a 3-block file cannot be
read or saved by a 37-block build. The port converts the file before the game sees it: in `port_card_check.cpp` (it already inspects
slot A's GCI files before `CARDInit`, GCIQUAR), a save of version 1 or 2, or of version 3 with a different payload size (another cap),
is rebuilt as a version 3 file of this build's size:

1. copy the original into `Card A/_backup/<name>.<version>.gci` (never overwritten; a numbered copy if it exists);
2. convert the payload in memory: v1 = the console layout (today's `convert_v1`), v2 = today's PC layout (roster of 0xFF, `u8`
   formations and rankings, 68 keys); move every block to the v3 offsets, widen formation and ranking ids (v1 0xBB and v2 0xFF empty
   slots become `MONSTER_NONE`, ranking 0xFF stays 0xFF), keep the key table; recompute the checksum; keep the comment and icon blocks;
3. write `<name>.gci.tmp` with the new block count and rename it over the original (atomic on the same volume);
4. log one line and show the start-up notice (as GCIQUAR's) once: "Your save was converted for the larger monster list; a copy of the
   old file is in Card A/_backup".

The key remap at load (`remap_new_monsters`) stays where it is (`port_save_image_in`) and runs for every v3 load: same mods, nothing
changes; a monster whose key now has another id moves; a missing mod's monster leaves the roster, the formations and the rankings; an
installed monster that the save lacks gets a fresh record. Its arrays (`int map[0x100]`, `recs[PORT_NEWMON_MAX]`) become heap
arrays of `MONSTER_CAP`.

**Older builds.** A v2 build reading a v3 file: GCIQUAR's size check passes (the GCI is consistent), the game reads its 3-block share,
the header says version 3, so the game's own "damaged save" message (0x651) appears and nothing is overwritten unless the player saves
again, which writes a v2 image into the first blocks of the 37-block file; the next v3 start sees version 2 in the header and converts
it again (step 2 keys on the header version, not on the size). Nothing is lost silently.

## 7. Mod format

| Entry | Today | Phase 2 |
|---|---|---|
| `id` | 187..254 | 187..9,999 except 255, 439, 530, 531 (refused with the reason "reserved id") |
| free-id plan | fixed ids first (load order), then the lowest free id | the same, skipping the reserved ids |
| `donor` | 0..176 roster monsters | unchanged |
| `card_number` | own model: 9,000 + (id - 187) unless set | own model: the lowest free number from 1,000, unless set (0..9,998, unique, else refused) |
| key, texts, `model`, `picture`, `basic_effect`, members | | unchanged |
| own files | records `id` / `id + 1` of `MONSTER.MRG` / `PICTURE.MRG` | per-monster virtual files (5.1, 5.2); a mod's `files/Model/MONSTER.MRG/<n>.dat` record override of a retail record works as before |

**Existing mods keep working unchanged**: their keys, fixed ids (all inside 187..254, none reserved) and files are read the same; only
the card number a monster with its own model gets may differ, which nothing stores. Existing saves are converted (6.4).

## 8. Going past 10,000 (not recommended now; for the owner's choice)

### 8.1 Own models past 9,811 (cap up to 32,767)

The model key would need numbers past 9,998: in `model.c` the release test `model_id >= MODEL_ID_NONE` (:409) and the loose-file
name `m%03d.dat`, `ModelSlot.model_id` (`s16`, so 32,767 at most), the `case 0x37C` remap in `asset_path.c`, the four comparisons of
a slot's `model_id` with `monster_card_number(id)` (battle.c:2518, 2705; scene.c:1364; card_menu.c:1399, consistent as they
are). About five `TARGET_PC` edits, and a 115-block save.

### 8.2 Up to 65,534

`ModelSlot.model_id` / `model_index` widen to `s32` on PC; save 227 blocks; message index 0x10000 + 8 x 65,348 (2.4 MB). The card
menu needs a search, not a grid.

## 9. Card menu and usability

- Decomp: `grid_top` becomes `u16` on PC (a `TARGET_PC` field type in card_menu.h), the list `MonId`, `qsort` and the comparators through
  `CARD_LIST_ELEM` (NM12.4). `CARD_GRID_LAST` already follows the list length on PC.
- At 10,000 ids the grid has 3,333 rows; L/R jump 4 rows per repeat, so the end is about 830 repeats away. A port layer (a new input
  layer that sets the game's own `grid_top` and cursor, not fake pad input) should add: mouse wheel and scroll-bar drag (the mouse UI
  layer exists), page jumps of 10 / 100 rows on a held shoulder, and "jump to number" (the sort key value) in the settings menu style.
  Without it the grid still works, slowly.
  **Done (2026-10-31, lane JUMPLAYER, `input.md` "Card menu jumps"):** Page Up / Page Down, Home / End and a number prompt on the
  keyboard ("Go to No.: 52_", following the active sort key), Z with the main stick on the gamepad (40 rows a repeat; sideways the first
  and last entry), a position line under the scroll bar for a list longer than the retail one, setting `input.card_jumps`. The wheel and
  the scroll bar (mouse) already scrolled; they wrote `grid_top` as a byte and wrapped past 255 rows (fixed). No decomp edit.
- `book_order` / `alpha_order` stay `u8` (a mod sets 0..255; equal numbers sort by the next key). Optional: `u16` on PC in the
  `MonsterDef` host layout (the table is rebuilt at load) and a 4-digit cell; not needed for correctness.
- Entering the card menu computes stats for every roster id (card_menu.c:1372): 10,000 `stats_compute` calls, a few ms.

## 10. Load time and memory

**Measured today** (review build of `49001835`, `gen_monmod.py` mods with N `[new_monster]` entries with every text, `time_start.py`;
time to `game_init done`, baseline about 0.4 s): 68: 0.4 s; 2,000: 1.2 s; 4,000: 3.7 s; 8,000: 10.8 s (68 are defined, the rest
refused, but the scan and plan run over all of them). Quadratic: `newmon_attr` (port_mods_data.c:911) walks every edit for each donor
and attribute, `port_monsters_find` walks every monster for each edit (port_mods_data.c:1366, 1396), the define step checks keys
linearly. Fix: one hash map key -> plan index (the data set already has an open-addressing table of edit keys, `PortDataSet.table`),
attributes collected in one pass. Expected after the fix: under 2 s at 9,809 (to be measured by the implementer).

Other load costs at the cap: the per-file checks of own models and pictures (open + read the first word: one file open per file), the
picture conversions (now on demand, 5.1).

**Memory at 10,000 ids:** `MonsterDef` table 580 KB, card numbers 20 KB, flags 64 KB, both rosters 400 KB, `CardMenu.stats` 1.7 MB,
message index 576 KB, `NewMon` 1.7 MB (`g_mon`), the plan in each data set 1.9 MB (heap, `PortNewMonPlan` 192 bytes): about 7 MB.

## 11. Change list by unit and file

### 11.1 Decomp sources (each a type name, macro or `TARGET_PC` block; GameCube objects byte-identical)

Line numbers of `49001835`; the full site list with evidence is NM12.3-12.4 and its count table NM12.7.

| File | Change |
|---|---|
| decomp/include/game/card.h | `MonId`, `AssetSub`, `MON_SCRIPT_ID`, `MON_SCRIPT_NONE`, `ASSET_SUB_BAD`, `CARD_LIST_ELEM` (both sides); PC: `MONSTER_NONE` 0xFFFF, `MONSTER_CAP` 10,000, `port_mon_flags[0x10000]`, `mon_flag` bound, `port_script_mon`, `port_mon_model_file` |
| decomp/include/game/marshal.h | `Formation.monster`, `ArmySlotMonster.id` (the pad byte becomes part of the PC field: `#ifdef TARGET_PC MonId id; #else u8 id; u8 pad; #endif`), `UnitSetupMonster.id` |
| decomp/include/game/save.h | `RankMonster.id`; PC `SAVEFILE_VERSION` 3 |
| decomp/include/game/card_menu.h | `list` (`MonId`), `stats[0x10000]` (PC), `grid_top` (PC `u16`), `cmenu_draw_image*` `AssetSub sub` |
| decomp/include/game/asset_path.h | `AssetEntry.sub` (`AssetSub`), 7 prototypes |
| decomp/include/game/battle.h, hud.h (event.h) | 4 + 1 (+1) prototypes |
| decomp/src/game/asset_path.c | 7 definitions, `ASSET_SUB_BAD` at :162, 254, 648, 670 |
| decomp/src/game/battle.c | 4 definitions (:7748, 7754, 7819, 7825), `MonId id` at :4079 |
| decomp/src/game/card_data.c | `MonId id` at :722; optional card-number index in `monster_from_card_number` |
| decomp/src/game/card_menu.c | 2 definitions (:3057, 3062), `MonId id` at :3302, fusion (`TARGET_PC`: `&f->monster[slot]` instead of `pm[1]`, :1320-1343), `qsort` size :1426, 18 comparator reads |
| decomp/src/game/hub.c | prototypes :52-54, `(AssetSub)` at :715, 717, `MON_SCRIPT_ID` at :680, 683, 686, 690, 691 |
| decomp/src/game/hud.c | prototype :39, definition :2048, `save_get_ctx` (`TARGET_PC`) :730 |
| decomp/src/game/map.c | `MON_SCRIPT_ID` at :1876, 1879, 1882, 1887, 1888, 1980 (3 operands); `MON_SCRIPT_NONE` at :1993, 2009, 2025 |
| decomp/src/game/model.c | `TARGET_PC` block at :420-428 (own-model file) |
| decomp/src/game/save.c | `TARGET_PC` space check at :691 |
| decomp/src/game/event.c, sys_init.c, text.c | unit-local prototypes (event.c:29-30, sys_init.c:35, text.c:7-8) and `evt_draw_image` (event.c:1449) |

### 11.2 Port

| File | Change |
|---|---|
| src/port_monsters.h/.c | `PORT_NEWMON_LAST` = `MONSTER_CAP - 1`, reserved ids, `is_new_id`; `port_mon_flags[0x10000]`; `port_mon_fx_b_table[MONSTER_CAP]`; text formula (5.4); the save hooks for v3 (`u16` formations and rankings: the byte accesses `u8* mons` / `u8* id` of `remap_new_monsters` become `u16`), heap arrays; `port_script_mon`, `port_mon_model_file`, the card-number pool |
| src/port_mods_data.c/.h | id plan over the reserved-aware range, hash maps (10), card-number pool instead of 9,000 + slot, `PortDataSet.mons` sized `MONSTER_CAP` |
| src/port_data_tables.c | `[new_monster] id` range; `UnitSetupMonster id` field `FK_U16` with range 0..9,999 or 255; `monster_card_numbers` size |
| src/port_dol_data.c | `dec_mission`, `dec_start_unit`, the debug-duel decoder: field-wise copy into the PC `UnitSetup` layout (today a `memcpy` of console bytes), 0xFF kept |
| src/text_host.c, port_text.h | the new block, `PORT_MSG_TOTAL`, growable blob |
| src/asset_host.c | archive callback registers retail subs only; on-demand pictures, `asset_get_image` wrapper and cache (5.1) |
| src/port_mods.c, port_mods_layouts.c | per-monster virtual files `Model/NEWMON/<id>.dat`, `Texture/NEWMON/<id>.tpl` (served like new missions' scripts); `MONSTER.MRG` / `PICTURE.MRG` `max_count` back to the retail counts |
| src/port_card_check.cpp | the save migration (6.4) |
| src/save (new `port_save_ctx`) | host `SaveCtx` + image buffer |
| src/port_fx_skin.c | `g_mon_skin[MONSTER_CAP]` |
| src/port_mission_select.c | opcode 36 replay through `port_script_mon` (:566) |
| src/port_menu_cheats.cpp, port_cheats.c | dynamic monster lists (`tmp[200]`) |
| src/port_autoplay.c | nothing (prints ints) |
| src/port_selftest_monsters.c, `_cheats*`, `_moddata`, `_fxskin`, `_model`, `_tpl`, `_doldata` | expectations at the new cap (11 files reference the 8-bit constants) |
| tools/make_test_mod.py, tools/checks/newmon_flows.py | `--count N`, the cap mod (12) |
| docs/mods.md, new-monsters (decomp doc section 11 table) | the new ranges, the script escape, the save v3 notes |

## 12. Tests the implementer adds

**Self test** (`port_selftest_monsters.c` and friends):
- ids: `MON_IS_ROSTER` / `MON_NOT_DEF` over 0..0xFFFF; reserved ids never defined and refused as fixed ids; `MONSTER_NONE` larger
  than every defined id.
- the allocator at the cap: N = 9,809 definitions succeed, the next one is refused with "no free id"; two orders give the same ids.
- texts: `port_mon_msg` for the six formulas over every new id (the three reserved ids excluded) returns the monster's own messages.
- script escape: `port_script_mon` on retail bytes returns them; 0xBA + halfword returns the halfword; opcode 36 and 41 of a
  synthetic command with id 5,000 give and remove it (map and hub interpreters through the game's own functions).
- save: v3 round trip at the cap; v1 and v2 files converted by the migration function (formations, rankings, roster, keys, checksum);
  a v3 file of another cap converted; a missing mod; a moved monster; an older version refused.
- `dec_mission` / `dec_start_unit`: the PC tables equal the console bytes field by field.
- card numbers: pool allocation, explicit numbers, duplicates refused; `monster_from_card_number(monster_card_number(id)) == id` for
  every own-model monster.
- pictures: on-demand registration and cache eviction keep `asset_get_image(1, id)` valid for the cells drawn.

**Cap mod run** (`make_test_mod.py --count 9809 --own-art` writing per-monster files copied from retail records, scratch only):
- start-up time logged (target under 2 s for the scan);
- challenge mode: the grid lists 9,986 monsters (177 + 9,809), scroll to the end with the jump layer and with L/R, pick monster
  9,999, put it into a formation, the 3D preview shows its own model;
- a battle with monsters 4,096 and 9,999 (own models past the old offset limit) runs to the end (no hang at the intro);
- story mode: a script with an extended opcode 41 spawns an enemy squad with id 9,000; opcode 35 gives id 9,999; save, quit, load in a
  new process: roster, formations and rankings equal (GameData CRC as in `playability_flows.py saveload`);
- a v2 save of the current build converted at start (backup present, same team);
- the same save loaded with the mod removed: the monsters leave, no crash.

**Pixel checks without mods**: the challenge's Team Make Up and the battle demo pixel-identical to the build before (as stage 3 did);
`playability_flows.py saveload` and `emptycard` pass.

**Decomp gates** after the decomp step: `ninja` prints `build/GYFEA4/main.dol: OK` and `233 files OK`; every touched object
byte-identical to before (compare the `.o` files as phase 1 did); `equiv_check`, `behav_check`, `defuse_check` unchanged.

## 13. Toolkit impact (list only; another lane)

- Monster pickers (data tab, script editor, mission enemy editor): list new monsters from the installed mods by key and id, ids up to
  9,999; show reserved ids as unavailable.
- Script checker (`fks_check.c`): `give` warns above 0xB0 (:195) and `SEM_MONSTER` refuses `>= FKS_MONSTER_TABLE` (0xBB, fks.h:34):
  accept defined new ids (given a mod set) and the extended form of opcodes 36 and 41; refuse 0xBA as a plain operand.
- Assembler / disassembler: write and read the extended form (0xBA + halfword at bytes 4..5 of op 36, bytes 22..27 of op 41) for ids
  above 254; the `;~` raw comment keeps the leftover bytes of retail commands.
- Mod-folder output: `[new_monster.<key>]` with `id` up to 9,999, per-monster model and picture files, `card_number` optional.
- Start units and mission enemies: 16-bit monster ids in the edits file (the PC decoder accepts them; the disc's `main.dol` cannot
  hold them: a toolkit-patched disc stays 8-bit).
- Optional: key references in scripts (4, Q4).

## 14. Open questions for the owner

1. **Cap**: 10,000 ids (9,809 new; 37-block save; recommended) or 32,767 (needs 8.1; 115-block save) or 65,534 (8.2; 227 blocks).
2. The start-up save migration writes a backup copy into `Card A/_backup/` and replaces the file: acceptable?
3. A card-menu jump layer (mouse wheel, page jumps, jump to number): part of this work or a separate lane?
4. Key references in scripts (mods name monsters by key, the loader resolves the id) now, or fixed ids only for now?
5. `book_order` 16-bit (4-digit grid numbers) or keep 0..255?

## 15. Implementation steps in commit order

1. **Decomp type layer, PC still 8-bit.** Add `MonId`, `AssetSub`, `MON_SCRIPT_ID`, `MON_SCRIPT_NONE`, `ASSET_SUB_BAD`,
   `CARD_LIST_ELEM` with `u8` and today's values on both builds; apply them at every site of 11.1 (fusion, model, save blocks stay out
   of this step). Gates: `main.dol: OK`, objects byte-identical, PC self test unchanged.
2. **Port groundwork at the current cap.** Hash maps in the mod loader (measure with `gen_monmod.py`), the text block move, the
   card-number pool, per-monster virtual model and picture files, on-demand pictures, the `port_mon_model_file` block in model.c and
   the host `SaveCtx` (hud.c block). Everything still at 68 new ids: no-mod pixel checks, stage 3 flows (`newmon_flows.py`) pass.
3. **Decoders.** `port_dol_data.c` copies `UnitSetup` / `MissionDef` / `BattleSetup` field by field (still `u8` ids): the tables
   compare equal.
4. **The switch.** PC: `MonId`/`AssetSub` `u16`, `MONSTER_NONE` 0xFFFF, `MONSTER_CAP` 10,000, reserved ids, the 0x10000 arrays,
   `grid_top` `u16`, the fusion block, save v3 with the space check and the start-up migration, `port_script_mon` with the escape.
   Self test and the cap mod run (12).
5. **Card-menu jump layer** (if the owner wants it in this work, Q3).
6. **Docs**: `docs/mods.md` (limits, reserved ids, the script escape, saves v3), `decomp/docs/new-monsters.md` section 11 table, the
   handbook's id table (4.1).

## 16. Risks

| Risk | How to avoid it |
|---|---|
| A decomp edit changes the GameCube object | every edit is a type name or macro that is the original (`u8`, `(u8)`, `1`, `0xFF`, the original expression) or a `TARGET_PC` block; compare all touched objects byte for byte (phase 1 did this for 31 objects) besides `main.dol: OK` |
| A unit-local prototype is missed and truncates the id on PC | the taint pass lists all seven (NM12.3); after the switch, rerun it (`narrow_scan.py` over the PC tree, expect no `u16 -> u8` on an id) |
| An 8-bit "none" (0xFF) collides with a new id | id 0xFF is reserved for good (3.2) |
| `MONSTER_NONE` ordering tests | 0xFFFF is larger than every id (12 sites) |
| Old saves | migration with a backup, keyed on the header version; the self test converts real v1 and v2 images |
| Older builds and v3 files | they show the damaged-save message; a save by them is converted again by the new build (6.4) |
| The picture archive overrunning the arena | new pictures never go into `PICTURE.MRG` (5.1) |
| Text decode ambiguity | three ids reserved (3.2) |
| Event scripts naming new monsters | not possible (their ids are bytes in game content and they use the id itself for bank and module); unchanged from today |
| Quadratic start-up | the hash maps of step 2, measured before the switch |

## 17. As built (2026-10-31, lane MONLIMIT)

Commits on the lane's branch, in order: the type layer (step 1), the groundwork at the 8-bit cap (step 2), the field-wise decoders
(step 3), the switch with save version 3 and its converter (step 4), the start-up migration, then tests, tools and docs.

**Decomp side.** Every edit is a type name or macro that is the original on the GameCube build, or a `TARGET_PC` block: all 486 compiled
objects byte-identical to before after each step (`build/cw/worker_tools/monlimit/cmpobj.sh`), `main.dol: OK`, `233 files OK`,
`equiv_check` 0 WARN, `behav_check` 0 HIT, `defuse_check` 0 HIT. Files: `decomp/include/game/` card.h, marshal.h, save.h, card_menu.h,
asset_path.h, battle.h, hud.h, event.h, card_data.h; `decomp/src/game/` asset_path.c, battle.c, card_data.c, card_menu.c, event.c, hub.c,
hud.c, map.c, model.c, save.c, sys_init.c, text.c. The site list is `decomp/docs/new-monsters.md` 12.8.

**Deviations from the design, and why.**

| Design | As built | Why |
|---|---|---|
| (not in the design) | `save.c` `save_checksum`: the halfword counter is an `int` on PC (`TARGET_PC` block) | the original counts in a `u16` compared with an `int`: at 37 blocks (0x2236E halfwords) the loop never ends. Found by the self test (a hang). Handbook 3.10 |
| (not in the design) | the console size asserts of `MonsterDef`, `UnitSetup`, `MissionDef`, `BattleSetup`, `RankEntry` are `#ifndef TARGET_PC` | the descriptor generator compiles the headers for its GameCube-layout probe with `TARGET_PC` defined, where the asserts are active |
| own files `Model/NEWMON/<id>.dat`, `Texture/NEWMON/<id>.tpl` | `Model/NEWMON/<id / 100>/<id>.dat`, `Texture/NEWMON/<id / 100>/<id>.tpl` | Aurora's overlay finds a name among its folder's entries one by one, also when it merges the overlay: 9,809 files in one folder would cost tens of millions of compares at every install |
| pictures on demand through `asset_load` reading one record | map and battle: the `asset_load` wrapper reads an own picture's file whole (`asset_load_file`, size -1); the card menu: an `asset_get_image` wrapper registers a borrowed picture as a second entry on the donor's archive member (no copy; only when that entry belongs to the archive, never to an entry the game may free) and an own picture read from its file into one block of structs and texels; 64 entries, least recently asked first out | no copy for borrowed pictures; the block is freed by the existing "no entry points into it" rule |
| card-number pool "in load order" | in id order; from 1000 up to 9998, then from 0 | the order only shows in the log (card numbers are not saved); 1000..9998 has 8,999 numbers, fewer than 9,809 |
| text blob "growable" | grows by doubling and keeps every outgrown block | the game may hold a pointer into a message it is drawing (`text_get_message`) when Apply now grows the blob |
| payload 279,472 bytes | 279,472 is the end of the payload; the checksummed size is 279,488 (rounded up to 32); file 296,960 bytes, 37 blocks, GCI 303,168, as designed | |
| (not in the design) | a layout record in the header block at 0x1F0: "FKML", u16 cap, u16 version 3, u32 data size | a version 3 file of another cap cannot be told from its size alone (the size is rounded); the missions' record ends at 0x90 |
| (not in the design) | the blank card sits at index `MONSTER_CAP` (`monster_from_card_number(0x378)` answers 10,000; `port_mon_picture` reads it as the blank picture) | `MONSTER_NONE` (0xFFFF) cannot index the table |
| L / R page the grid 4 rows (section 9) | the **main stick** pages 4 rows per repeat (HSD's stick bits 0x10000 / 0x20000 in the repeat mask); L and R change the sort key | measured in the game: at the cap the stick reaches the last row in 1,671 frames held (56 s at 30 Hz) |
| (orchestrator, 2026-10-31) | unit tables (`[start_unit.*]`, `[mission.*] enemy.<n>.monster.<k>.id`, `[debug_duel.*] foe`) accept a new monster's id: at the scan any usable id, at install only an id an installed mod defines (else not applied, with a log line); 0..176 and 255 as before | a new monster can join a start unit or an enemy army without a script |
| (not in the design) | `port_autoplay.c` (the grid cell under the cursor without the 8-bit mask; the GameData CRC stops before the key table), the self tests' copies of `CardMenu` (1.7 MB) and `PlayerData` moved off the stack | test plumbing |

**Measured** (review build `<scratch>/review4`, tools in `build/cw/worker_tools/monlimit/`):

| What | Result |
|---|---|
| start-up to `game_init done` | 0.71 s without mods; 0.71 s with 68 new monsters; 1.76 s with 8,000 (every text; 10.8 s before the hash maps); **1.01 s at the cap** (9,809, 21 with own model and picture; 1.90 s while the log printed one line per monster: since the follow-up it prints 50 and a summary line, every line with `PORT_TRACE_MODS=1`) |
| memory (private bytes, 5 s after `game_init done`) | base build 738 MB; this build 750 MB without mods; **828 MB at the cap** |
| save | 37 blocks, 303,168-byte GCI (v2: 3 blocks, 24,640) |
| self test | 1,927 PASS, 0 FAIL (1,873 at the base) |
| cap mod in challenge mode (`cap_flow.py --battle`) | the grid lists 9,986 (cells of monsters that are neither owned nor seen show the game's "?" picture, as for their retail donors: the challenge owns a monster from the start only when its definition's `slot_mask` has bit 2, which donors 69 and 70 lack, so `cap_09804` and `cap_09805` copy that); the last row reached and back; monsters 9999 and 4096 (own models, past the old `index << 19` limit of 4,096) in one formation, the battle fields both and runs 149 phase changes to its end; shots `cap_*.png` |
| save and load at the cap (`playability_flows.py saveload` with the cap mod installed) | mission 1 won, 37-block save, LOAD GAME in a new process: GameData equal (CRC up to the key table), mission 2 plays; loaded again without the mod: 9,809 removed, no crash |
| a version 2 save of the base build (`migrate_flow.py`) | converted at start (notice shown, `_backup/A4-GYFE-Yu_Gi_Oh_FK.v2.gci`), LOAD GAME gives mission 1, gold 2,873 as saved, ASSEMBLE TEAM works |
| the base build facing the version 3 file (`oldbuild_flow.py`) | the game's own message 0x651, the file unchanged |
| a 68-monster mod of the old format | the same ids 187..254 as before |
| no mods, against the base build `e7530f1b` (`pix_flow.py`, paced, `PORT_SEED=1`) | **pixel-identical** in all 16 pairs: the battle demo at game frames 1000, 1600, 2200, 2800, 3400, 4000, 4200; the challenge's marshal select, formation, monster grid, grid moved and far down, a monster picked (3D preview), two detail pages; the first map with the free cursor |

**Not verified in the game:** a real version 1 file (no pre-stage-3 build was built; the self test converts synthetic version 1 images,
at start and at a load); the script escape through a mission script (the self test checks `port_script_mon` on synthetic commands, and
the map and hub interpreters call it through `MON_SCRIPT_ID`); the Linux build.

**Where a card-menu jump layer hooks in** (step 5, its own lane): the grid input of `cmenu_update` (`card_menu.c`, mode 4: the `rep &
0x30000` page step and the one-row steps right after it) works on `CardMenu.grid_top` (`u16` on PC), `grid_row`, `grid_col` and the bound
`CARD_GRID_LAST` (`card_grid_last()`, card_menu.h); the list is `CardMenu.list[0 .. list_count)` sorted by `cmenu_sort_list`. A port layer
can set `grid_top`/`grid_row`/`grid_col` between game ticks (as the mouse UI layer does for other menus) and play the game's own cursor
sound; no decomp edit is needed. Built this way by JUMPLAYER (2026-10-31, `port_cardjump.c`; section 9).
