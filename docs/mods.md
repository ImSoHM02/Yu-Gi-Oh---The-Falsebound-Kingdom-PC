# Mods, stage 1: loose files and archive records

A walkthrough for modders, by feature, by hand and with the toolkit: [modding-guide.md](modding-guide.md). This file is the full
reference.

State (2026-10-10): a modder drops folders into `mods/` next to `yugioh_fk.exe` (since 2026-10-29: in the per-user folder
instead when the executable's folder cannot be written and holds no `yugioh_fk.ini`, `disc.md` "Where the port's own files go"; the
Help tab names the folder in use). The game then uses their files instead of the
disc's, with no change to the disc image: whole files (any file the game reads, within the limits of its buffers) and single
records inside the big `.MRG` archives (a monster's model, a card picture, a scenery model, a texture, a sound cue slot). Stage 1 is
data only: nothing a mod contains is ever run. **Stage 2** (the game's data tables, the text bank, and the checks of what is inside
a model or texture record) is described further down ("Mods, stage 2"); **stage 3** (new monsters, 2026-10-16) after it ("Mods,
stage 3"); it builds on the record layer, the layout table and the data tables. **Stage 3b** (effect skins and the choice of a monster's
attack effect, 2026-10-16) is at the end ("Mods, stage 3b: effect skins").

Code: `src/port_mods.c` (scan, load order, hooks, the menu's back end), `port_mods_layouts.c` (the table of archive layouts and
size rules, each row citing the decomp site), `port_mods_fs.c` (link resolution, the self test's helpers), `port_menu_mods.cpp` (the
Mods tab), `port_selftest_mods.c`, the hook in `dvd_host.c`, `tools/make_test_mod.py`. No decomp source is edited.

**Only install mods you trust.** A mod cannot run code, but the game reads its files the way it read the disc: its loaders
trust what a file says (sizes, counts, offsets inside models, textures, scripts, sound packs and movies). A broken or crafted
file can crash the game or corrupt its memory. The loader refuses what it can check cheaply (sizes against the game's buffers,
record room, path escapes, effect code, and every frame of a replacement movie); it cannot check the inside of every format.

## Quick start (for modders)

    <folder of yugioh_fk.exe>/
      mods/                             (or the folder you pass with --mods-dir)
        MyMod/
          mod.ini                       optional: name, author, version, description, requires
          files/                        mirrors the disc
            Model/MONSTER.MRG/042.dat   record 42 of Model/MONSTER.MRG: the model of monster 42
            Texture/PICTURE.MRG/042.tpl record 42 of Texture/PICTURE.MRG: its picture
            Movie/fka_opmv.thp          a whole file: replaces the opening movie

* The folder name is the mod's name. A folder whose name starts with `.` or `_` is ignored (a place for work in progress).
* `mod.ini` is `key = value` lines (`name`, `author`, `version`, `description`, `requires`; `#` and `;` start comments). The menu shows
  them. `requires` names the mods this one builds on ("Requires" below).
* `files/` mirrors the disc: `files/y01.lsc`, `files/Model/MONSTER.MRG/042.dat`. Upper and lower case do not matter, slashes can be
  either kind. `python tools/make_test_mod.py --disc <iso> list` prints the disc's files.
* A **file** at `files/<disc path>` replaces that whole file. A **folder** named like an archive (`files/Model/MONSTER.MRG/`) holds
  **records**: one file per record, named `<index>.<extension>` (decimal index, any extension), replaces that record only and leaves
  the rest of the archive as it is on the disc.
* A mod cannot have both a file and a folder of the same name (the file system does not allow it); two different mods can.
* Start the game; the log says `[mods] 2 mod(s) in <folder>: 2 enabled; 1 whole-file override(s), 3 record override(s), 0 conflict(s), 0 refused`
  and names every refused file with the reason. The **Mods** tab of the settings menu (F1) lists the mods, their files and problems.
  `PORT_TRACE_MODS=1` (or the Developer tab's switch) prints every read that a mod serves.

## What a mod can change

### Whole files

`files/<disc path>` replaces the disc's file of that name, **and its size can differ**: the game sees the loose file's length (the
loader's `DVDFileInfo.length`, `DVDGetLength`), reads past the disc's old end come from the loose file, a shorter file ends sooner.
A path the disc does not have adds a file (the game only asks for it if something names it; the loose-file load modes of later stages can use this).

The game reads some files into **fixed buffers** and sizes others from the file. The mod loader knows which (table below; the rules are
in `port_mods_layouts.c`, `g_rules`, each with its decomp site) and **refuses**, with a message in the log and the Mods tab, a file the
game's buffer cannot take:

| Files (disc count) | Read by | Buffer | Rule for an override |
|---|---|---|---|
| `y01..y23.lsc`, `s01..s22.lsc`, `j01..j11.lsc` (56), `dbg.lsc` | the hub and the map scene, whole file (request size -1) | the script buffer at arena + 0x152720, the next buffer starts 0x4140 bytes on | **exactly 0x4130 bytes** (`MissionScript`): the port swaps the 16-bit fields by that layout, so no other size is converted |
| `map000_map_000.dat` .. `map025_map_025.dat` (26) | the map scene, whole file | terrain buffer at arena + 0x148000, 0xA120 bytes | **exactly 0xA120 bytes** (the heights are swapped by that layout) |
| `MAP000W.DAT` .. `MAP025W.DAT` (26) | the hub and the map scene, whole file | arena + 0x152120, 0x600 bytes | **exactly 1236 bytes** (103 vectors, swapped by that layout) |
| `icon/card_y.bin`, `card_s.bin`, `card_j.bin` (3) | the save code, whole file | the memory card image's banner and icon area | at most 0x4000 bytes |
| `Texture/PICTURE.MRG` | the card menu reads it whole, and pictures one by one | the whole read goes to arena + 0xB68000, 0x1D0000 bytes below the heap | at most 0x1D0000 bytes |
| `Model/BATTLE00..19.MRG`, `LOCAL00..29.MRG` (50) | the scene loader, whole file | on the console arena + 0xB68000, 0x1D0000 bytes below the heap; on the PC a buffer of its own, 0x2000000 bytes (32 MB, [props.md](props.md) "The budget"); the game cuts the file by an offset table in its `.data` | at most 0x2000000 bytes; bytes past the table's last offset are never used |
| `sd_intr/SECTL.MRG` | the sound interface: the whole file, or one slot by range | the cue array, 256 slots of 0x100 bytes | at most 0x10000 bytes |
| `Model/MONSTER.MRG`, `Model/SCENE.MRG`, `Texture/*.MRG` (the other six) | by range only: `index << 19` / the event script's offsets / the record's table position | each read has its own fixed size (below) | any size; the records inside are what matters |
| `sd_intr/grp.pac`, `system.grp`, `sd_strm/str.pac` | the sound driver, by the offsets its own pack headers give | headers go to fixed arrays (0x300 and 0x160 bytes), banks to ARAM | any size, but a replacement must be self-consistent (the driver trusts the header) |
| `Movie/fka_opmv.thp`, `fka_trial.thp` | the movie player, one frame at a time | the player sizes its 20 frame buffers from the file's own `max_buffer_size` (`thp.c:418`) | any size; checked at scan time (`port_mods_check_movie`): the header's planes, 20 frame buffers and 6 audio buffers must fit the arena behind the player (about 13 MB, so about 600 KB per frame; the original movies use 99 and 115 KB), and every frame must fit its buffer and the file, with no more audio samples than the header allows. The picture size inside each frame (Aurora's decoder) is not checked |
| `effect/B_MODULE.MRG`, `Z_MODULE.MRG` | the effect module loader (the port stubs it) | n/a | **refused**: they are PowerPC code and mods are data only |
| `opening.bnr` | nothing | n/a | accepted, never read |

An override that is smaller than the original is accepted (the game sees the smaller length); for the fixed-layout files above it is
refused when the layout needs the exact size. Where a mod's file does not fit, nothing of the mod is loaded for that file and the
reason is in the log, for example:

    [mods] caps: refused: files/y01.lsc: 16689 bytes; the game's file is 16688 bytes and the port converts it by that layout (...)

### Records inside archives

Most assets are records of a few big archives, which the game reads by offset. `files/<archive path>/<index>.<ext>` replaces record
`<index>`; every read of the game that falls inside the record is served from the loose file, and the rest of the archive from the
disc. A loose file **shorter than the record** is padded with zeros up to the end of the record (the disc's records are padded the same
way); one **longer than the record's room** is refused. The record's room is what the game's own code reads: its stride or its offset
table. The table of layouts (`port_mods_layouts.c`, `g_layouts`, printed by the self test and checked against the disc):

| Archive | Records | Index is | Room of a record | Source of the layout |
|---|---|---|---|---|
| `Model/MONSTER.MRG` | 187 on the disc (indices 0..186); up to 254 accepted | the **monster id** (below) | 0x80000 bytes, **including the archive's own size word** | `model.c` `model_load`: offset `index << 19`, size 0x80000 |
| `Model/BATTLE00..19.MRG` | 20 each | position `i` in the arena's 20 scenery placements (`scene_def.h`, `ArenaDef.place`), loaded into model slot `0x14 + i` | `t[i+1] - t[i]` of the offset table `g_arena_scene_offsets[arena]` (0 = an empty slot: refused) | `model.c` `model_load_scene`, `model_scene_load_done` |
| `Model/LOCAL00..29.MRG` | 20 each | position `i` in the stage's placements (`StageDef.place`) | `g_stage_scene_offsets[stage]` | the same |
| `Model/SCENE.MRG` | 24 | the event script's model id (below 0x18) | `evt_scene_mrg_offsets[id+1] - evt_scene_mrg_offsets[id]` | `event.c:255` |
| `Texture/PICTURE.MRG` | 188 on the disc (0..187); up to 256 accepted | the **monster id**; 0xBB is the blank picture | 0x1240 bytes (a 96x96 CMPR TPL) | `asset_path.c` `asset_load` case 1 |
| `Texture/MINIMAP.MRG` | 23 on the disc (0..22); up to 28 accepted | the stage id (23..28: the minimaps of new stages, `new-maps.md`) | 0x1240 | case 2 (ids below 0x17; the port's `asset_load` reads 23..28 when a mod gives the record) |
| `Texture/SYSTEM.MRG` | 7 | 0 icon, 1 loc_eff, 2 worldmap, 3 build, 4 loading, 5 title, 6 demo | `asset_system_offsets` | case 0 |
| `Texture/EVENT.MRG` | 9 | position in `asset_event_offsets` (ids 0x17, 0x19, 0x65, 0xCA..0xCE, 0x190) | table | case 3, `event.c:319` |
| `Texture/EFFECT.MRG` | 1 | 0 | `asset_effect_offsets` | case 4 |
| `Texture/GENERAL.MRG` | 57 | the id of asset kind 5 (below 0x39) | 0x1840 | case 5 |
| `Texture/BASE.MRG` | 18 | 0..9 are ids 0..9, 10..17 are ids 0..7 of the subs from 10 | 0x1840 | case 6 |
| `sd_intr/SECTL.MRG` | 248 on the disc; up to 256 accepted | the cue slot: monster id 0..0xBA, items from 0xBB, etc from 0xF8 | 0x100 bytes (64 cues of 4 bytes) | `sound_if.c` `snd_load_cues` |

The offset tables are the game's own arrays (`extern` in `port_mods_layouts.c`), so the layout cannot drift from the code that reads it;
the self test checks, for every layout, that the original size it implies is the disc file's length and that the records tile the file.

**The record index and the monster id.** The game finds a monster's model and picture through its **card number**:
`model_load(slot, card)` and `asset_load(1, id, card)` turn the card number back into a table position with `monster_from_card_number` (the first match
in `monster_card_numbers`, `decomp/src/game/card_tables.c`) and use that position as the record index. The table has no duplicates, so the record index
**is the monster id** (the position of the card number in that table). Ids 0..0xB0 (177) are the roster monsters, 0xB1..0xBA are model-only
entries (variants of the Egyptian god monsters, the three title models are 0xB8..0xBA), 0xBB (card number 0x378) is "none" and, in
`PICTURE.MRG`, the blank picture. Card numbers 0x372..0x37C draw the pictures of 0xA1..0xA3 (`asset_path.c` remaps them to 0x360..0x362 before
the lookup), so records 0xB1..0xBA of `PICTURE.MRG` are never read. `decomp/docs/new-monsters.md` has the whole id flow; `python
tools/make_test_mod.py` takes ids and does the copying.

**Appending records.** `MONSTER.MRG` (up to index 254), `PICTURE.MRG` (255) and `SECTL.MRG` (255) accept record indices past the disc's last one:
the file the game sees is as long as the highest appended record needs (`DVDFileInfo.length` grows; the bytes between are zeros; reads of
the appended part never touch the disc). The game's own range checks (`index >= 0xBB` in `model_load` and so on) keep it from asking for
such records for retail ids; new monsters (stage 3) read theirs at their ids; the self test reads appended `SECTL.MRG` records through the game's own loader.

## Conversion: how a mod's bytes become host data

A mod provides the **GameCube format**, exactly the bytes the disc has: big-endian HSD archives and TPL textures, mission scripts with
big-endian 16-bit fields, and so on. The port converts those at load (`model-archives.md`, `tpl-textures.md`, `file-conversion.md`). The
override sits **below** the conversion, at the read: `dvd_host.c`'s `port_DVDReadAsyncPrio` reads the bytes (from the disc or, for a whole
file, from Aurora's overlay), then copies the records of mods into the buffer, and only then runs the conversions that were already there
(sound cue tables, mission scripts, terrain, world map, movie headers), and the request's callback does its (models, textures). So a mod's
model goes through `dat_convert` and its texture through `tpl_convert` exactly like the disc's, and the self test shows a mod's
`MAP000W.DAT` arriving in host float order. Nothing about a mod is converted twice or skipped.

## Load order and conflicts

Several mods can be installed. The settings keep the order and the enabled state (`yugioh_fk.ini`, edited by the Mods tab):

| Setting | Meaning |
|---|---|
| `mods.enabled` | `true` (default): load mods. `--no-mods` or `PORT_MODS=0` turn it off for one run (the menu greys the switch) |
| `mods.dir` | the mods folder, empty = `mods` next to the executable (or in the `--data-dir` folder, or in the per-user folder, as `yugioh_fk.ini`: `disc.md`); `--mods-dir <path>` / `PORT_MODS_DIR`; read at start |
| `mods.order` | mod folder names separated by `\|`, **first loaded first**; mods not in the list follow alphabetically, so a newly installed mod loads last and wins; a mod always loads after the mods its `mod.ini` requires ("Requires" below) |
| `mods.disabled` | folder names separated by `\|` that are installed but not loaded |

Where two mods change the same file or record, **the later mod in the order wins**, and every such place is logged
(`[mods] conflict: Model/MONSTER.MRG record 42: "B" replaces "A"`) and listed in the Mods tab. A whole file in a later mod replaces the
earlier mods' records of that archive (they are listed as not used); records of a later mod go on top of an earlier mod's whole file. A
folder name with a `|` in it is ignored (a message says so); the settings value holds up to 1023 characters (about 70 mods).

The index is built once at start (`port_mods_resolve`: disc path to override, archive to sorted records), so the per-read check is a
lookup by path and a walk over the few records of that archive; with no mods installed the hooks return at once.

### Requires (2026-10-31, SHAREDARENA)

    requires = ArenaPack, OtherMod      # mod.ini: the mods this one builds on, separated by commas; several lines add up

* **Names.** A mod is identified by its folder name (what `mods.order`, `mods.disabled` and the new missions' keys use), in any case.
  A name no folder has is matched against the `mod.ini` `name` of exactly one mod (kept as that mod's folder name from then on).
  Quotes around a name are allowed; a name twice counts once; at most 16 names; the mod itself is not used (a warning).
* **What it does today:** the mod may name the new arenas (and arena 19 taken over) of the mods it names ([new-arenas.md](new-arenas.md),
  "Arenas of required mods"). The line is generic: later features can use it the same way.
* **Load order.** Every mod loads after the mods it requires, whatever `mods.order` or the alphabetical order says: the resolve walks
  the order and places a mod's required mods (in the order of its line) before it. The Mods tab shows the real order. **A cycle**
  (A requires B, B requires A) is broken where the walk meets it: the mod that comes first in the order is placed after the other one,
  and a line among the conflicts names the cycle (`requires: a cycle ("CycA" -> "CycB" -> "CycA"): "CycB" loads before "CycA", which it
  requires (the cycle is broken there, by the load order)`); the mod placed first gets a note. Both mods still use each other's arenas.
* **Not installed** (no folder of that name): a warning on the mod at the scan (`requires "ArenaPack", which is not installed: the mod's
  entries that name its arenas are refused`), and each entry that names an arena the mod cannot use is refused with its usual message
  plus `the mod requires "ArenaPack", which is not installed`.
* **Disabled** (installed but switched off in the Mods tab, `mods.disabled`): at the resolve, the entries that name its arenas are left
  out, a warning and one refusal line per entry go on the mod (`requires "ArenaPack", which is disabled: 3 entries that name its arenas
  are not loaded`; `files/map027_map_027.dat: names arena 20, which "ArenaPack" defines: not loaded (the mod requires "ArenaPack", which
  is disabled)`). The rest of the mod loads: the granularity of every other refusal (a file, an entry).
* The Mods tab shows the line under the mod's folder (`Requires: ArenaPack (not installed)`) and the resolve's lines after the scan's.

## The menu, flags and logs

* **Mods tab** (settings menu, F1): the mods in load order with a checkbox, up and down arrows, the counts of files and records, and the
  refusals; the selected mod's `mod.ini` text and messages; the conflicts; **Open mods folder** (the system's file manager through SDL),
  **Rescan**, **Apply now**. A change to the order or the enabled state is saved at once; **Apply now** installs it for every file the game
  opens from then on: models and pictures already in memory keep their old contents until their scene loads them again, so a restart is
  the way to apply everything at once. `mods.dir` is read at start only.
* Flags: `--mods-dir <path>` (`PORT_MODS_DIR`), `--no-mods` (`PORT_MODS=0`). `PORT_TRACE_MODS=1` (Developer tab) prints every whole file a
  reader opens and every record patch with its byte range.
* The start-up summary line (above), one line per refusal and warning, one per conflict, and the load order.

## How it is built (for maintainers)

* **Whole files: Aurora's DVD overlay.** `aurora_dvd_overlay_callbacks` / `aurora_dvd_overlay_files` replace or add files in Aurora's FST with
  their own length, and call back for every open, read and seek. Because they sit in the DVD layer, the game's loader, the sound driver
  (`snd_host.cpp`, which opens files by entry number) and the movie player all see the loose file without any of them being touched, and
  `DVDFileInfo.length` is the loose file's. The callbacks run on Aurora's DVD thread; each open handle owns its own `SDL_IOStream`, and a
  live index is never freed (a retired one is kept), so nothing a callback reads can disappear. With no whole-file override nothing is
  registered and the FST is Aurora's own.
* **Records: a patch at the read.** `port_DVDReadAsyncPrio` (`dvd_host.c`) is the one place every loader read passes through. After the
  disc read it calls `port_mods_patch_read(path, offset, buffer, length)`, which copies the parts of overridden records that overlap
  `[offset, offset + length)` (a read that covers a record, part of one, or several; the zero padding up to the record's room included).
  `port_DVDFastOpen` raises `fileInfo->length` when a mod appends records past the end of the archive, and the read does not ask the disc for
  bytes it does not have.
* **Safety.** A file's path below `files/` must not be empty, absolute, have a drive or stream colon, a backslash, an empty, `.` or `..`
  component, a control or wildcard character, or a component ending in a dot or space; every file and folder is resolved through links
  (`GetFinalPathNameByHandle` / `realpath`) and refused when it leaves the mod's `files` folder (a junction or symbolic link to
  somewhere else; the `files` folder itself may not be a link out of the mod's folder). Nothing in a mod is executed; the effect
  modules, which are code, are refused by name.
* **Keeping it in step with the decomp.** The layout rows name their decomp sites. The self test (`port_selftest_mods.c`, part 2) fails if a
  table's implied size is not the disc file's length, so a renamed or reshaped table shows up as a build error (the `extern` names) or a
  failing check, not as silently wrong records.

## Tools and tests

* `tools/make_test_mod.py --disc <iso> --out <dir> modelswap --from 1 --to 184` writes `modelswap_1_over_184/` (a `mod.ini` and
  `files/Model/MONSTER.MRG/184.dat`: monster 1's model as monster 184's); `pictureswap`, `movie` (a 150 MB replacement for the 21 MB opening
  movie), `texture` (a damaged `Texture/SYSTEM.MRG`), `all`, `list` (the disc's files). It reads the plain disc image (`--disc`) or a folder of
  extracted files (`--files`, for example `decomp/orig/GYFEA4/files`; the output is identical); the output is game content: never commit it.
* `yugioh_fk.exe --selftest --mute --card-dir <scratch> --disc <iso>` runs `port_selftest_mods.c` with synthetic files only (written to the
  system's temp folder and removed): path rules, the layouts against the disc, scan results, load order and conflicts, the bytes of reads
  that straddle records, size rules, a directory link, `--no-mods`, the menu's back end, and the game's own loader against the real disc
  with mods installed (a whole file converted to host order, a size change in both directions, a record of `Texture/MINIMAP.MRG`, an
  appended `SECTL.MRG` record, a new file, and the return to the disc's bytes). The user's own mods folder is not read during the self test.

## Verification (2026-10-10)

Build: `<home>/AppData/Local/Temp/ps/fbks` (x64, clang-cl); the baseline for the comparisons is the same tree built before the
mod loader. Every run used `PORT_WINDOW_POS=2080,100` (second monitor), a scratch `--card-dir` and no sound device (`--mute`).

| Check | Result |
|---|---|
| `--selftest` (`port_selftest_mods.c`, synthetic files only) | 541 checks, **0 failures** (425 before this task, 116 new). Covers the path rules, the layout table against the disc (60 archive layouts, 1,152 records with room: every implied size is the disc file's length, the records tile each file), scan results and refusals, `mod.ini`, a real directory junction that leaves the mod's folder (refused), load order and conflicts in six orders, the bytes of reads over one record, part of one and several (the straddling cases), record zero fill, an appended record, the offset-table archive, `--no-mods`, the menu's back end, and the game's own loader against the real disc: a whole file converted to host float order, a smaller and a larger replacement, a read past the old end, a record of `Texture/MINIMAP.MRG`, an appended `SECTL.MRG` slot (entirely past the disc's end), a file the disc does not have, and the return to the disc's bytes after uninstalling |
| No mods behave as before | **pixel-identical**: paced (30 Hz), `PORT_SEED=1`, the title at game frames 1000, 1200 and 1400, baseline exe against the new exe with an empty mods folder, with `--no-mods` and with `PORT_MODS=0`: 0 differing pixels in each of the 9 comparisons; three baseline runs agree with each other the same way. Unpaced (`PORT_TURBO=1`) runs of the title are not repeatable in either build (the baseline alone differs from run to run at frame 1000 in 3 of 9 runs, by one step of a fade, and at frames 1200 and 1300 by the blinking PUSH START or a fade step), so the identity was measured paced |
| Model swap (title) | `Model/MONSTER.MRG/184.dat` = monster 185's model: the title's centre model (the blue-grey giant, id 184) is drawn as a second copy of the golden dragon on the left (id 185). `PORT_TRACE_MODS`: `Model/MONSTER.MRG record 184 <- ... bytes 0x5C00000..0x5C80000`. Shots: `01_*` in `%LOCALAPPDATA%/Temp/ps/reference/mods_review/` |
| Model swap (battle) | the first story battle (`story_input.py --battle`) with six records (ids 39, 54, 64, 73, 81, 84, the monsters it loads) replaced by monster 4's model: every monster of both sides is drawn as that green dragon, the battle plays to its end. Shots `05_*` |
| Picture swap | `Texture/PICTURE.MRG/001.tpl` = monster 3's picture: in the challenge Team Make Up the tile of monster 1 shows monster 3's picture; the other eleven tiles are unchanged (the ids of the tiles were found by blanking 88 picture records per run, eight runs: a bulk record override works too). Shot `02_*` |
| Whole file, same size | `Texture/SYSTEM.MRG` with the texels of member 5 zeroed: the title's pictures are black. Shot `03_*` |
| Whole file, 7x larger | `Movie/fka_opmv.thp` replaced by the 150,543,832-byte `fka_trial.thp` (the disc's file has 21,558,552): the opening movie shows the trailer's content (movie frame 435 of 3840), and the loader's requests (`PORT_TRACE_DVD`) reach offset 38,063,672, past the old end. Shot `04_*` |
| The sound driver through the overlay | `sd_intr/grp.pac` and `sd_strm/str.pac` as whole-file overrides with the disc's own bytes (60 and 171 MB): the driver opened them 3 and 9 times through the overlay and the title's audio dump (`--audio-wav`, 1,300 frames, 5,545,644 bytes) has the same MD5 as two runs without the mod |
| Mods tab | five mods with a conflict, a refused file of every kind and a disabled switch: `06_*` (rendered in a real run; the buttons were not clicked by a person) |
| Soak | `playability_flows.py saveload` and `win` with the six-record battle model mod (`PORT_MODS_DIR`, `PORT_TRACE_MODS=1`): `saveload` passes all checks in both processes (mission 1 won, save, restart, LOAD GAME, mission 2's map); `win` runs 35,809 game frames (mission 1 won through all its battles, the map of mission 2), 13 mod records served, no crash or hang, 0 checks failed. (With the mod the run is shorter than the 40,516 frames of the playability note: the models' animation lengths set the battle timing, as they do in the original) |

## Not verified, and known limits

* A person using the Mods tab: it was rendered in a real run and its back end (enable, move, apply, conflicts) is covered by the self test,
  but no one clicked the checkboxes, arrows, **Apply now** or **Open mods folder** (`SDL_OpenURL` on a `file://` URL would open a
  file manager window).
* **Apply now** during a running scene: the self test installs and removes sets between loader requests, which is the only moment the
  button can run; nothing was applied in the middle of a battle or a model load by hand. Assets already in memory are not reloaded.
* Other platforms: the link and `realpath` code, `SDL_EnumerateDirectory` and the file manager call were only built and run on
  Windows. Non-ASCII mod folder names go through SDL's UTF-8 functions and the wide Windows API but were not run.
* `make_test_mod.py` reads a plain `.iso`; a compressed image needs the files extracted first (the script does not use `nod`).
* Appended `MONSTER.MRG` and `PICTURE.MRG` records (index 187 and up) are accepted and the length logic is the one the self test
  runs on `SECTL.MRG`; since stage 3 new monsters with their own model or picture read them (their ids).
* A mod file that changes on disk after the scan is read as it is at that moment (a record is read each time it is needed, a whole file
  when it is opened); the size seen by the game is the size at scan time.
* The sound driver is not asked to convert anything for mods: `grp.pac`, `system.grp` and `str.pac` replacements are read by the same
  driver code as the disc's files and must be in the disc's own (big-endian) format. The identity of its output was checked with the
  disc's own bytes as the mod, not with changed sound data.
* The settings value that holds the load order is 1,023 characters (about 70 mods with short names); more is cut off at 128 mods anyway.

## What stages 2 and 3 build on

* **The layout table is the foundation.** Every archive with a regular layout is described once, with its source; stage 2's data mods (the
  monster, marshal, skill, growth, arena and stage tables and the card number table, as writable copies) change what the game reads, and
  the records and the index rules follow because the layouts point at the same arrays. (The scenery offset tables of the layouts are not
  editable yet.)
* **New monsters** (`decomp/docs/new-monsters.md`): a monster's record index is its id, so a new monster `n` is `MONSTER.MRG/<n>.dat`,
  `PICTURE.MRG/<n>.tpl` and (with the audio backend) `SECTL.MRG/<n>.bin`, all appendable up to the indices above; what remains is the game's
  own bounds, ids and tables (the 110 lines of groundwork in that document) and the card-number table. The loader side needs nothing more.
* **Script and event mods.** Mission scripts (`*.lsc`) and the map and world files are already whole-file overrides, converted at load by
  their layouts (the exact sizes above). The text bank became overridable in stage 2 (below); the event scripts, also DOL data, are the
  open part (see "Not done yet" in stage 2).
* **Loose-file loads.** The game has a load mode that reads loose `m%03d.dat` / `p%03d.tpl` / `sys%03d.tpl` files instead of the archives
  (`asset_load_mode`, `asset_path.c`, `model.c`). A mod can already add such files as whole files; using them is a decomp-side switch.

# Mods, stage 2: data tables, text and what the scan checks inside records

State (2026-10-14): a mod can now change **the game's data tables**, **its text bank** and **its event scripts**, and the scan checks the inside
of the **model and texture records** a mod provides. Mods stay data only: nothing in a mod is ever run (the event scripts are byte code the game's
own player interprets, as the mission scripts of stage 1 are; the check below limits them to what the player's 21 commands can do). Stage 1 (whole files
and archive records) is unchanged; a mod can have a `files/` folder, a `data/` folder, or both.

**Since 2026-10-18 the originals can come from the disc** (`dol-data.md`): when the disc image's `main.dol` is not the retail one (an image
changed by the toolkit's Text & Data tab), its tables and text are the originals every reset goes back to, and mods apply on top of them
(disc < data mods < cheats; the program has no built-in tables since 2026-10-29). `--dump-data <dir> --disc <image>` dumps that image's values.

Code: `src/port_toml.c` (the file reader), `port_data_tables.c` (the writable tables, the field tables, the resolver, the dump),
`text_host.c` (the text bank), `port_events.c` (the event scripts), `port_mods_data.c` (scan, merge and install of a mod's data folder),
`port_mods_validate.c` (record checks), `port_selftest_moddata.c`. **Decomp edits: none.** The port builds `card_tables.c` with its definitions renamed
(CMake), `event.c` with its two script symbols renamed, and `text.c` through `text_host.c`.

## Quick start

    mods/
      MyMod/
        mod.ini                       optional, as in stage 1
        data/
          monsters.toml               any file name ending in .toml; read in alphabetical order
          text.toml
          events.bin                  optional: a replacement block of the story's event scripts

`monsters.toml`:

    # Mystic Whale: monster 0 renamed and stronger
    [monster.0]
    base_hp = 4321
    base_atk = 3210
    name = "Mystic Whale"
    special1_name = "Tidal Crash"
    trait.0.name = "Sea Lord"

    [monster.1]
    base_hp = 9999
    aff = [10, 20, 30]

`text.toml`:

    [text]
    5 = "PREVIEW MOD"        # message 5 of the game's text bank

The log says `[mods] 1 mod(s) in <folder>: 1 enabled; ..., 10 data edit(s), 5 text edit(s), 0 conflict(s), 0 refused`, and names every entry
that was refused with its file and line. The **Mods** tab shows the same (a new **Data** column and the messages of the selected mod).

**Start from the game's own values:** `yugioh_fk --dump-data <dir> --disc <your image>` (no window) writes every table and the text bank in this
format: `monster.toml`, `marshal.toml`, `skill.toml`, `growth.toml`, `exp.toml`, `arena.toml`, `stage.toml`, ... and `text.toml` (every message
that is plain ASCII: all 4,787 are, 4,748 as half-width strings and 39 headings in `[text.wide]`), and the event scripts as `events.bin` (the file image) and `events.txt` (a readable listing). Copy a section into your mod and change what you want. The dump is game content (it holds the
retail values): keep it for your own use, do not share or commit it. Loading the dump as a mod changes nothing (the self test does exactly
that for every table).

## The file format

A TOML subset (the files also load in any TOML 1.0 reader; the port's reader is small and refuses what it does not support, naming the line):

* comments (`#`), `[table.header]` sections, `key = value` lines, dotted keys (`trait.1.kind = 3`);
* integers (`1200`, `1_200`, `0x4B0`, `0o17`, `0b101`, `-5`), floats (`2.5`, `1e3`), `true`/`false`, `"strings"` (the TOML escapes: `\n`, `\t`,
  `\\`, `\"`, `\uXXXX`) and `'literal strings'`, arrays of those on one or several lines, whose items may themselves be arrays of
  those (one level, since 2026-11-01: an enemy route's `points = [[100, -300], "base:2"]`, [enemy-routes.md](enemy-routes.md));
* **not supported** (refused with a message): arrays of tables (`[[x]]`), inline tables (`{ ... }`), multi-line strings (use `\n`), dates, quoted
  keys, arrays nested deeper than one level, `nan`/`inf`. A key set twice in a table, or a table defined twice, is an error, as in TOML.
* A file is read as UTF-8 and must be at most 8 MB; at most 64 files per mod are read; a folder or file that is a link leaving the mod's folder is
  refused.

A section names a table and its element: `[monster.42]`, `[growth.3.5]` (two ids), `[exp]` (no id). The keys name a member by the **member names of
the decomp's types** (`decomp/include/game/card.h`, `scene_def.h`): `base_hp`, `trait.1.kind`, `env.1.fog_color`. A member that is an array takes an index
(`aff.1 = 5`) or the whole array (`aff = [1, 2, 3]`); a member that is a struct is entered by name (`fx.eff_val`, `place.4.model_id`). The section
name may carry part of the path: `[monster.9.trait.0]` + `kind = 7` is `[monster.9]` + `trait.0.kind = 7`. Numbers in ids and indexes are decimal or `0x..`.

Every entry is **checked when the mod is scanned** (not when the game reads it): the table and the element exist, the member exists (the message lists
the real names), the value has the member's type (an integer for an integer member: `1.5` is refused), is inside its range (the type's, or a narrower one
where the game's tables need it, below), and an array has the right length. A refused entry is not applied; the mod's other entries are. A file that does
not parse is refused as a whole. Nothing of this needs the game to run.

## The tables

| Table | Ids | Element | Notes |
|---|---|---|---|
| `monster` | 0..186 (0xBA) | `MonsterDef` | `card.h`; also `card_number` (the card number table) and the names (text) |
| `marshal` | 0..56 (0x38) | `MarshalDef` | |
| `skill` | 0..60 (0x3C) | `SkillDef` | skill (magic and item) cards |
| `growth` | class 0..11, group 0..19 | `GrowthRec` | the monsters' level-up table (`growth_class` picks the row; a group is 5 levels) |
| `exp` | none | `level.1` .. `level.100` | experience needed for each level (`exp.level.5 = 200`); level n is element n - 1 of the game's table |
| `marshal_growth` | 0..9 | `period = [a, b, c]` | marshal stat growth periods |
| `affinity` | stat 0..2, value 0..10 | `bonus = [..5 values..]` | affinity bonuses |
| `affinity_thresholds` | none | `value` (5) | affinity difference thresholds |
| `arena` | 0..19 | `ArenaDef` | scenery placements, fog, lights of three stories, battle camera paths |
| `new_arena` | 19..49 | a new battle arena | `donor`, `like` (the retail arena it behaves like where the code tests an arena number), `scenery.<piece>` and the `arena` members; 19 takes over the retail game's empty arena, 20-49 are new; terrain cells, script engagements and duels of the same mod may name it; [new-arenas.md](new-arenas.md) |
| `stage` | 0..26 | `StageDef` | the same for the map stages (the three blank records behind them are not a table) |
| `new_stage` | 23..28 | a new map stage | `donor`, `scenery.<piece>`, `base.<n>.*` (with `base.<n>.name` and `.desc`, 2026-10-30) and the `stage` members; `new-maps.md`. Since 2026-11-01 (VGROUND, `vanilla-ground.md`): `vanilla = <stage 0-22>` (the stage starts as that retail stage by reference: terrain, world file, minimap, scenery, bases, base texts) and the terrain patch `terrain.cells`, `terrain.heights` (lists of `[row, column, value]` or `[row0, column0, row1, column1, value]`) |
| `props` | `arena.0..49`, `stage.0..28` | the props of a place | `prop.<n>.asset` (`battle:<a>:<p>`, `local:<s>:<p>`, `scene:<n>`, `monster:<id>` or a file of the mod), `.part`, `.pos`, `.rot`, `.scale`, `.group`; `group.<g>.place`, `.replace`, `.show`, `.fog`, `.shadow`. Each group becomes one combined model in a free placement; the props of several mods add up. Refused at the scan: an asset the disc does not have, a missing or bad file, bad ids and values; left out at the resolve (a line in the Mods tab): a part the asset lacks or that cannot stand alone, a placement that holds a piece without `replace`, no free placement, the scene buffer (32 MB), the limits (512 props, 16 monsters, 2,048 meshes, 8,192 joints per place); [props.md](props.md) |
| `enemy_route` | mission (`y01`..`y38`, `s01`..`s37`, `j01`..`j26`, or a new mission's key), enemy unit 0..7 | an enemy unit's routes (2026-11-01) | `route.<0-7>.points` (1 to 32 points, `[x, z]` or `"base:<0-7>"`), `route.<r>.weight` (1..1000), `route.<r>.after` (`"ai"`, `"stay"`, `"loop"`), `route.<r>.start` (`"ai"`, `"mission"`: the team leaves its base on its own); a `"base:<n>"` point on a base of the enemy's own side is walked through (not the last point of a route that does not loop); a unit's routes come from the last mod in the load order that gives it any. Refused when scanned: a bad name, unit or route number, a point not of those forms or outside -1408..1408, a weight, after or start rule out of range; refused when the set is resolved (a message on the mod in the Mods tab): an unknown mission or unit (the unit's routes), a point on a wall cell of the mission's stage (that route), a route without points; a warning: a line between two points that crosses a wall cell. [enemy-routes.md](enemy-routes.md) |
| `mission` | story 0..2 (or `yugi`, `seto`, `joey`), mission 0..21 / 0..20 / 0..9, and new missions after those | `MissionDef` | since 2026-10-18 (`dol-data.md`): `stage` (0..28: 27 and 28 are new stages, `new-maps.md`), `deploy_max`, `allowed`, `required`, `enemy.0..7` (units); since 2026-10-30 a mission after the story's last retail one, with `script` and `title` (and `key`, `icon.<20..31>.*`), is a **new mission** ([new-missions.md](new-missions.md)) |
| `start_unit` | story 0..2, unit 0..9 | `UnitSetup` | `marshal_level`, `marshal`, `monster.0..2` with `level`, `id`, `skill` |
| `debug_duel` | set 0..1, entry 0..9 | `BattleSetup` | `scene_arg`, `variant`, `foe` (a unit) |
| `text` | message ids | a string | the text bank (below) |

Members of `monster` (the decomp's names; ranges are the type's unless listed; the meanings are from `card.h`, several are not worked out; five were renamed on 2026-10-26, see "Renamed keys" below):

| Member | Range | Meaning |
|---|---|---|
| `class_id` | 0..15 | the monster's class (killer abilities and class-bound cards test it); its icon is index class + 0xB in the status window |
| `growth_class` | 0..11 | row of the level-up table |
| `slot_mask` | 0..15 | bit n set: usable in unit slot n; the challenge mode owns the monsters with bit 2 set |
| `energy` | 0..12 | initial energy |
| `move_kind`, `speed` | 0..15, 0..4 | movement kind, map speed class |
| `size_class` | byte | map unit radius (high nibble) |
| `luck` | byte | critical-hit and dodge chance (copied to the battle stats, clamped 0..99) |
| `initiative` | byte | turn-order base (copied to the roster; lower acts first) |
| `unk9` | byte | not worked out |
| `book_order`, `alpha_order` | byte | the card menu's book and alphabetical sort positions |
| `aff` | 3 bytes | initial affinity values, compared with the marshal's |
| `fx_module` (12 bit), `fx_arg` (4 bit) | 0..4095, 0..15 | the special attack's effect module (0xFFF = none) and its argument; what each module looks like, and which monsters use it: `decomp/docs/game-engine.md` 3.7, "What each module shows" |
| `base_hp`, `base_atk`, `base_def` | 0..65535 | initial hp, attack and defence of a new roster monster (then levelled by the growth table) |
| `size_x`, `size_y`, `size_z` | 0..65535 | model size in tenths of a unit |
| `anim_win.0`, `.1` | 2 x u16 | battle: two windows of animation frames |
| `pas.req_level`, `pas.kind`, `pas.value` | 0..99, byte, u16 | passive ability |
| `fx.req_level`, `.target_kind`, `.target_mode`, `.eff_up`, `.eff_val`, `.eff_val2` | | the special attack's gate, targets and values |
| `trait.0` .. `trait.2` with `req_level` (0..99), `kind`, `value` | | the three traits |
| `card_number` | 0..9999 | the monster's card number (below) |
| `name`, `trait.N.name`, `special1_name`, `special1_desc`, `special2_name`, `special2_desc` | text | the monster's texts (below) |

`marshal`: `growth_class` (0..9), `stat_a`, `stat_b`, `stat_c` (0..10), `aff`, `unk5`, `ability_level`, `ability`, `unk8`, `name`. `skill`: `unk0`,
`category`, `target_mode`, `effect`, `sub_effect`, `value`, `value2`, `start_stock` (1 bit), `price` (15 bits), `refill_price` (13), `max_uses` (3),
`fx_module`, `fx_arg`, `name`. `arena`/`stage`: `place.N` (20 placements: `model_id`, `pos`, `rot_deg`, `flags_e`, `flags_f`, `joint_mask`), `env.N` (3 stories:
`fog_type`, `fog_color` = [r, g, b, a], `fog_start`, `fog_end`, `light.N` (8 lights: `flags`, `color`, `pos`, `interest`, `desc`)), and for arenas `cam_pos_a.i.j`
(x, y, z), `cam_pos_b.i`, `cam_pos_c.i`, `cursor_mask`, `cursor_mask_b`, `cursor_mask_c`, `cam_max`. The exact list for a table is what `--dump-data` writes.

**Arena values the mod loader refuses (2026-10-31, lane ARENACHECK; found by CONSOLEFX).** A battle hangs or crashes as it starts when
its arena cannot hold one, and a mod can bring such an arena in four ways. The limits, all read from the code (`src/port_arena_check.c`
lists the places):

* **The arena's camera masks.** `battle_cam_setup` (battle.c) puts the cursor on column 3 of row 1 (column 2 in the God-summon arenas 14,
  17 and 18), then steps it 0-9 times along row 1 and 0-2 times across the rows; each step of `battle_cam_cursor_step` loops until
  `cursor_mask[row]` has the column's bit (columns 0-9, rows 0-2). Cursors 1 and 2 start at 0 and step by one over positions 0-4 of
  `cursor_mask_b`/`_c`. So an arena hangs unless `cursor_mask.1` has a bit among 0-9, **some row has the start column's bit** (when
  the first count is 0, 1 time in 10, the row steps keep the start column: `[0, 4, 0]` works in arenas 14, 17 and 18 and hangs
  every other arena), and `cursor_mask_b` and `_c` each have a bit among 0-4. Bits 10-15 (5-15) are never read. After those
  steps the cursor always sits on an allowed position, from which every later move (D-pad, diagonal) ends.
* **A terrain cell's id.** A battle in the open takes the cell id under the engagement point as its arena (`map_terrain_at`, 0x11 read as
  3; 0x63 is the wall, which `move_blocked` keeps every unit's middle off). Ids 0-18 work (on the retail disc), 19 hangs, 20 and more
  crash (`arena_def_get` returns NULL and `battle_build_arena` reads through it), unless the mod itself takes 19 over or defines the
  new arena (`[new_arena.<id>]`, 19-49, [new-arenas.md](new-arenas.md)).
* **A mission script's engagement at a point** (opcode 33, byte 11, `ARG_B(0xB)` in `map.c`; 0xFF = the terrain's arena): the same
  arena limits. (Opcode 34 takes the arena from a base type, `map_base_arena`, always 6-14.)
* **A debug duel's `scene_arg`** (`debug_duel.<set>.<n>`, the card menu's duels): `debug_duel_setup` writes it to debug variable 3, which
  `battle_enter` takes as the arena.

**The rule.** A value is refused where it differs from the disc's and the battle could not use it; the disc's own values always load
(the `--dump-data` output, a mod that re-writes arena 19's zero masks or the debug-only `map025` grid, which holds ids up to 235, as
they are). Where the disc has nothing to compare with (a new stage's terrain `map026`-`map028`, a new mission's script) every value must
be usable. "Usable" is judged by the effective arena table (2026-10-31, NEWARENA, [new-arenas.md](new-arenas.md) "The effective
table"): while a mod is scanned, the disc's table with that mod's own arena entries (masks it gives an arena, arena 19 taken over with
`[new_arena.19]`) and the arenas of the mods its `mod.ini` requires ("Requires" above); an arena whose masks pass the check above. So a
mod that repairs arena 19 may name it in its own files; on the retail disc without such a mod the usable arenas are 0-18, and every
retail value is usable except arena 19 and `map025`'s grid (the self test checks the 25 mission grids, the 56 scripts and the 20 duels).
Each mod is judged on its own: another mod's repair counts only when the mod requires it (without the line the refusal says which mod
defines the arena: `` "ArenaPack" defines arena 20: add `requires = ArenaPack` to this mod's mod.ini to use it ``).

**Where and how** (each line goes to the log and to the mod's messages in the Mods tab, as the other refusals do):

| What | Where it is refused | What is refused | Message (examples) |
|---|---|---|---|
| `[arena.<n>]` cursor masks | the scan of the mod's `data/` (after all of its files: the masks it leaves an arena with, over the disc's) | all of that mod's mask edits of that arena (the arena keeps the disc's masks) | `data/arena.toml line 2: arena.5: refused cursor masks (cursor_mask = [0x3FF, 0x0, 0x3FF], cursor_mask_b = 0x7, cursor_mask_c = 0x7): cursor_mask.1 allows no position 0 to 9, so the camera's cursor search never ends: every battle in arena 5 would hang; the arena keeps the disc's masks` |
| two mods whose masks pass alone and hang together | the install (`port_arena_fix_installed`) | the arena gets the disc's masks back (arena 19 and a new arena: the masks of the last mod that gave it its camera) | `[mods] arena 9: the cursor masks the installed mods give it together are refused: no row of cursor_mask allows the start position 3, so the camera's cursor search can never end; the arena keeps the disc's masks` |
| a terrain file `files/mapNNN_map_NNN.dat` | the scan of `files/` | the whole file (cells equal to the disc file's at the same place are not counted) | `files/map027_map_027.dat: 2 terrain cells hold an id no battle can use as its arena; the first is id 19 (0x13) at column 40, row 12: arena 19 would hang the battle: cursor_mask.1 allows no position 0 to 9, so the camera's cursor search never ends (a cell's id is the arena of a battle fought on it: use an arena that can hold a battle, or 0x63 for a wall)` |
| a new stage that keeps an unusable grid (`[new_stage.25]` without its own terrain plays on the disc's `map025`) | the resolve, as a line among the conflicts (the mod brings no such value, so nothing is refused) | nothing; the line says to give the stage a terrain | `new_stage.25 ("c"): 1441 cells of the terrain map025_map_025.dat (the disc's) hold an id no battle can use, the first id 96 at column 0, row 0: ...; give the stage a terrain of its own (files/map025_map_025.dat)` |
| a whole-file script `files/y01.lsc` ... `j10.lsc`, `dbg.lsc` | the scan of `files/` | the whole file | `files/y02.lsc: 1 engagement command cannot start a battle; the first is command 3 (offset 0x160), an engagement at a point (opcode 33), names arena 19: arena 19 would hang the battle: ... (byte 11 takes 0xFF for the terrain's arena, or an arena that can hold a battle)` |
| a new mission's `script = "..."` | the scan of `data/` | the entry (as a script of the wrong size is) | `data/missions.toml line 2: mission.0.22.script: missions/bad.lsc: 1 engagement command cannot start a battle; the first is command 3 ... names arena 25: the game has arenas 0 to 19 only, so a battle in arena 25 would crash ...` |
| `[new_stage.<id>] terrain.cells` (2026-11-01, `vanilla-ground.md`) | the entry's check | the entry (the whole list) | `data/stage.toml line 4: new_stage.28.terrain.cells entry 2: id 19: ...` |
| `[debug_duel.<s>.<n>] scene_arg` | the entry's check, as an out-of-range value | the entry | `data/debug_duel.toml line 2: debug_duel.0.3.scene_arg = 19 is not an arena that can hold a battle (0 to 18 on the retail disc: 19 has no camera position and hangs the battle, 20 and more crash it)` |
| any of the above naming an arena of a required mod that is disabled | the resolve | the file or entry | `files/map027_map_027.dat: names arena 20, which "ArenaPack" defines: not loaded (the mod requires "ArenaPack", which is disabled)` |

The script scan walks the 0x400 commands as the converter does (opcode 41's data record is skipped). The disc's terrain grids are read
once, before the first mod is installed (a mod's file cannot stand in for them). Tests: `port_selftest_arena.c` (the rule, the disc's
grids, the script scan, a retail round trip and each refusal through the mod loader) and the files self test's check of every disc
script's arena byte (`SEM_ARENA` in `script_layout.c`). The toolkit checks the same values before it writes a mod.

**The card number.** A monster's model and picture are found through its card number: the game turns the card number back into the first table position that
holds it and uses that as the record index of `MONSTER.MRG` and `PICTURE.MRG` (stage 1, "The record index and the monster id"). Setting a **new, unused**
card number changes nothing visible. Setting monster A's card number to **monster B's** makes A draw B's model and picture (B must come first in the table,
or A's lookup finds A itself): a way to reuse a model without touching the archives. Two monsters with one card number is otherwise harmless.

**Ids that do not exist** (a monster 187 or more, a stage 27, a skill 61) are refused: the tables have a fixed size; new monsters are added
with `[new_monster.<key>]` (stage 3)
(`decomp/docs/new-monsters.md`), new map stages with `[new_stage.<id>]` (`new-maps.md`).

### Renamed keys (2026-10-26)

The batch rename of 2026-10-26 gave five `monster` members (also in `[new_monster.*]`) their real names. The old keys are not accepted any
more: a mod that still uses one gets "no member" with its file and line. Edits files of the toolkit's Text & Data tab use the same names.

| Old key | New key | Meaning |
|---|---|---|
| `unk0_hi` | `class_id` | the monster's class |
| `unk4` | `luck` | critical-hit and dodge chance |
| `unk5` | `initiative` | turn-order base |
| `unkA` | `book_order` | card-menu book order (the number in its grid cell) |
| `unkB` | `alpha_order` | card-menu alphabetical order |

## Text

The text bank holds 4,791 messages (menus, names, battle texts, dialogue). `[text]` + `<message id> = "text"` replaces one:

    [text]
    183 = "Mystic Whale"
    5 = "PREVIEW MOD"

and the monster, marshal and skill members `name`, `trait.N.name`, `special1_name`, ... set the messages the game's formulas give them
(`monster.N.name` is message `0xB7 + N`, `trait.I.name` is `N * 3 + I + 0x321`, `special1_name`/`special2_name` are `N + 0x1AB`/`N + 0x266`, the descriptions
`N + 0x690`/`N + 0x747` for ids up to 0xB6, `marshal.N.name` is `0x172 + N`, `skill.N.name` is `0x552 + N`). Both ways give the same key, so two mods that
name the same message in different ways are a conflict. The dump's `text.toml` lists the messages.

**Half-width and full-width.** The game has two glyph sets for the ASCII characters: the half-width one that names and dialogue use (12 pixels a letter) and a
full-width one (24 pixels a letter) that 39 headings use (`CHALLENGE`, `TEAM-EDIT`, ...). `[text]` converts with the half-width set; **`[text.wide]`** takes the same
`id = "text"` entries and converts them with the full-width set. The dump writes each message in the section that reproduces its glyph codes exactly (a message the
converter could not reproduce would be written as an array of glyph codes with the decoded text in a comment; there is none in the retail bank), so **loading the
whole dump as a mod changes no message**: the self test applies it over a scrambled bank and compares the glyph codes of all 4,791 messages, and a real run with the
dump of every table, the whole text bank and the event block as one mod (45,543 table edits, 4,787 text edits, an event block) is pixel-identical to the same frames
without it.

**New message ids (2026-10-30):** besides the bank's 4..4790, `[text]` takes the ids **0x4000 to 0x7FFF**, which the retail bank does not
have: a mod's own lines, for example a new mission's dialogue and conditions ([new-missions.md](new-missions.md)). Since NMPOLISH (2026-10-30)
they are local to the mod: each mod's lines get their own block at load and the ids in its mission scripts are rewritten, so two mods that
both use 0x4000 do not conflict (new-missions.md, "Text renumbering").

**What a text can hold:** printable ASCII (letters, digits, punctuation, space) and `\n` for a line break, at most 250 characters, converted to the game's
glyph codes by the game's own converter (`text_format_codes`), so it looks like the game's own ASCII text. Anything else is refused with the position of the
character. A message can also be given as an **array of glyph codes** (`10 = [8193, 8194]`, each 0..0x3FFF: the 13 low bits pick the cell of the font
texture, bit 0x2000 marks a half-width glyph), for characters the converter does not make. Messages 0 to 3 (the line
break, the space, the base glyphs) cannot be replaced. The game cuts a text to the room its menu has (a name panel takes about 20 characters); longer
text is clipped by the game, not by the port.

**How it is done (no re-encoding).** The text bank is two tables in the DOL (message starts, glyph codes). `text_host.c` builds the game's `text.c` with both
redirected to writable copies, and a replacement appends the new run of glyph codes to the copy and points the message at it: the game's decoder, the
messages that quote other messages, and every menu read the new text, nothing else moves. The copy has room for 524,288 glyphs of replacements (a mod set that
needs more refuses the rest with a message). Messages that are not replaced are the DOL's.

## Load order and conflicts

As in stage 1: the later mod in the order wins, every place is logged and listed in the Mods tab. The key of a table edit is the member
(`monster.5.base_hp`), of a text edit the message (`text.188`). A mod that sets the same member twice (two files, or a member and an alias) is reported too, and the last
entry is used. A mod's data folder is read in alphabetical order of the file names; the entries of one file in file order.

The edits are applied when the mods are installed: at start (before the game reads any table: the tables are copies made at start-up), and again by **Apply now** in
the Mods tab. An install first puts every table and message back to the original and then applies the winners, so removing a mod or disabling it restores the
originals. **Apply now only changes the tables**: what the game has already built from them stays (a roster built at New Game, a monster loaded into a
battle, a menu list already drawn). A restart applies everything.

## Saves

Data mods change **how stored values are read and what is created**, never the save's layout (the tables' sizes are fixed, a save holds ids and values). With a
data mod:

* new monsters and marshals get the mod's base values; monsters already in a save keep the stats they have (the roster stores the levelled values);
* a changed `exp` table changes the **level** of every monster and marshal (the save keeps experience, the level is computed from the table); a changed `growth`
  or `growth_class` changes how they level from now on;
* `slot_mask`, `energy`, the special attack and the traits are read from the table at every use, so a save plays by the mod's rules as soon as it is loaded;
* names and texts are never stored.

A save made while a data mod is active is a normal save: nothing in it names the mod, and loading it without the mod simply uses the retail values again. There is no
check for it; a modder who changes `exp` or `growth` should say so in the mod's description.

## The table byte-order bug (found on the way, fixed in the decomp)

`card_tables.c` used to write most members of `MonsterDef` by name but a few as **the console's big-endian bytes** through a union: the 12-bit special-attack module of
`MonsterDef` and `SkillDef`, the 16-bit values inside the monster's 20-byte block (`anim_win`, `pas.value`, `fx.eff_val`, `fx.eff_val2`) and the three trait
values. On the console they read right; on the PC they read byte-swapped or from the wrong bits: monster 0's `fx_module` was 0xFF where the console has 0xFFF = none (120
of the 187 monsters, and a wrong module for most of the others), a trait value of 1,200 was 45,060, a special attack's value 500 was 62,465. Until 2026-10-14 `port_data_tables.c`
rebuilt those members at start ("host layout", switch `PORT_TABLE_FIX`). **The decomp now types them** (`decomp/include/game/card.h`: the 20-byte block is `anim_win`, `pas` and `fx` in
sequence, a trait is `{req_level, kind, u16 value}`, the module halfword is written through `fxm.w`; `card_tables.c` holds real values), so the rebuild and `PORT_TABLE_FIX` are
gone and the writable copies are used as they are (a mod's `fx.eff_val = 500` means 500). The game behaves as it did with the rebuild on: special attacks start the module the console
starts, trait bonuses and animation windows are the right ones. The self test compares every member of every monster, marshal and skill card, and the plain tables, with the bytes
of the user's `main.dol` ("table values", below).

## What the scan checks inside a record

Stage 1 only checked sizes and names. The inside of a model or texture record is the first place the port's converters touch it, so the scan now runs them on
every `Model/*.MRG` record (an HSD archive) and `Texture/*.MRG` record (a TPL texture) a mod provides, exactly as the game's read would deliver the record (the file
zero padded to the record's room), on a copy, behind a guard that turns an access violation inside the converter into a refusal (Windows). It refuses, with the reason
and the file in the log and the Mods tab:

| Record | Refused when |
|---|---|
| model archive | the size word is below 0x20 or beyond the record's room; the header's tables do not fit the size; the converter rejects the header; no public symbol `scene_data`; `scene_data` does not convert (an offset outside the data); structs nested deeper than 512 levels; the model set has no joint tree (`scene_data.models[0].joint`) |
| texture | not the TPL magic `0x0020AF30`; no or more than 4096 images; the descriptor table outside the record; an image of width or height 0 or over 1024, or in a format the hardware does not have; texels (from `GXGetTexBufferSize`) or a palette running past the end of the record |
| model archive with texture references (public symbol `texture_refs`, 2026-11-01, `vanilla-ground.md`) | the table is damaged (count 0 or over 64, a field that is no pointer, a source text not ended); a source that is not `local:<stage>:<piece>` or `battle:<arena>:<piece>`, names no piece of the disc or an empty one, or cannot be read; the source has no such image; the slot's width, height, format or mipmaps differ from the image's; a palette format (C4, C8, C14X2) on either side; the slot's pixel area holds a pointer of the archive or overlaps the table, the slot's description or the source text; two references filling the same pixels |
| any | an empty file; a file that cannot be read |

Only a warning: the converter found pointer fields its descriptors do not know (an archive from another exporter). A **whole-file** override of an archive that has a
layout (`Texture/SYSTEM.MRG`, `Model/BATTLE03.MRG`, ...) is checked record by record (files up to 64 MB; `MONSTER.MRG` is 93 MB and is not read at scan time). All 894
model and texture records of the retail disc pass these checks (the self test runs them). What is **not** checked: that a model's animations, materials and
textures are what the game expects of that slot (a model without a skeleton the battle code looks for can still misbehave in game), and the inside of sound, movie
and script files other than the size and header rules of stage 1. The converter's nesting limit (`DAT_MAX_DEPTH` in `dat_convert.c`) also protects the game's own load
of such a file.

## Event scripts

The 51 story events (dialogue windows, portraits, fades, models, effects, sounds) are byte code in the DOL: a table of 52 big-endian `u16` offsets
(entry `i + 1` starts script `i`; entry 0 is a start of its own) and 24,784 bytes of commands, one block in the retail file. `event.c`, the player,
reads the block through two names the port redirects to writable copies (`port_events.c`). **`data/events.bin`** is a replacement block in the retail
format, byte for byte: the 104-byte offset table, then the commands, all numbers big-endian, offsets counted from the start of the commands, at most 65,520 bytes
of commands (or the extended format below). `--dump-data` writes the retail block as `events.bin` (edit it with a hex editor or a tool) and a readable listing, `events.txt`.

A command is an opcode byte (0 to 20) and a fixed number of operand bytes. The lengths come from the player's 21 handlers and were confirmed by walking all
**5,909 commands of the 52 retail scripts** (every command decodes, every jump, call and mark target is a command start, every script ends with opcode 18):

    op  name           operand bytes   what it does (provisional names, from the handlers)
     0  model            4             kind, slot, id (u16): load or set up a model, effect or scene object
     1  unload           2             kind, slot
     2  sync             2             wait for something (a window, a fade, an animation, a delay): the only command that can make the script wait a frame
     3  screen           4             a picture on one of the 10 screens
     4  anim             4             slot, mode, direction, animation set
     5  mask             3             slot, bit, on: show or hide a joint
     6  scene            2
     7  effect           8             start an effect: slot, kind, id, argument, two u16
     8  talk             4             window, face, message id (u16, 0xFFFF = none): the dialogue text
     9  window           9             window, flags, colour r g b, x and y (s16)
    10  curtain          3             index, alpha, goal
    11  curtain_color    4
    12  screen_fade      3
    13  sound            2             sound id (u16)
    14  music            6             volume, mode, id (u16), time (u16)
    15  jump             2             target (u16)
    16  call             2             target (u16); the subroutine ends with return
    17  return           0
    18  end              0             the script is over
    19  mark             2             target (u16): the place the script skips to
    20  shadow           1

**What the scan checks** (`port_events_check`), because the player trusts the bytes: the file holds the table and at least one command and no more than 16-bit offsets can
address; the 52 starts and every target are inside the commands; every opcode is 0 to 20 (an opcode of 21 or more reads past the player's handler table); no command runs past
the end; every start, jump, call and mark lands on a command start, and two decodes never overlap (a jump into the operands of a command is refused); **jumps and calls
only go forward** (a loop could run forever without returning to the game: with forward-only jumps and calls every script ends, which the self test confirms by running every
accepted block of 3,000 random mutations of the retail block); every script reaches an `end` (it cannot run off the commands). What is **not** checked: that the operands name
things that exist (a model id, a sound id, a message id: the handlers guard their slot and window numbers, an unknown id is a missing sound or model, not a crash) and the story's
logic. The retail scripts use no `jump` and three `call`s, all forward, so the rule costs retail nothing; a modder who wants a loop writes it out.

A mod's `events.bin` replaces the whole block; if two mods have one, the later wins (one conflict line, key `events`). Message ids in `talk` commands index the text bank, so an event
mod and a text mod work together (the `eventmod` test mod points every dialogue window at message 5 and renames message 5).

**Since 2026-10-17 the block comes from the disc** (`events.md`): at start the port reads the offset table, the commands, the ids and the count from the disc image's own
`main.dol`, so an image changed by the toolkit's Cut-scenes tab plays the same on PC as on the console, including images with its code patch "More cut-scene numbers"
(up to 255 scripts with their own ids). `events.bin` therefore has a **second format**, the toolkit's block file of a patched block, byte for byte: `FKEV`, version 1,
0, the number of scripts n (u16), the command bytes (u32), the file size (u32); 3 x ceil(n / 3) ids (u32, the padding `0xFFFFFFFF`); n + 1 offsets (u16) padded to 4
bytes; the commands. It brings its own ids and count, so a mod can add cut-scenes with new ids that its mission scripts (`files/y01.lsc` and so on) start with `event`,
on a retail image too. How the two meet: a mod's `events.bin` always replaces the whole block of the image; a retail-format file has 51 scripts and keeps the image's
first 51 ids (an extended image's new scripts are then gone), an `FKEV` file brings its own. `--dump-data` writes the image's block in the format it has.

## Not done yet

* **Shops** (they live in the mission scripts). Missions, start units and the debug duels became data-mod tables on 2026-10-18 (`dol-data.md`), with
  the toolkit's member names (`deploy_max`, `allowed`, `required`, `marshal_level`, `level`) where the decomp's are still `unk*`/`exp`.
* **New monsters** (ids past 0xBA): done in stage 3 (below).
* **Effects**: a monster's attack effect is the module the table names (`fx_module`); a mod can point a monster at another monster's effect module, not add one (effects are code).
* **New commands for the event player**: the 21 opcodes are what the game has (the player is decompiled code; a new command would be a decomp change).

## Example mod and the checks that were run

`python tools/make_test_mod.py --out <mods dir> datamod` writes `datamod_whale/` (the files above); `datamod2` a second mod that sets monster 0's `base_hp` too
and renames monster 2; `baddata` a mod with a data file of every kind of mistake (all refused, with file and line). Nothing from the disc is needed for these three (the
mod only names fields). With `--disc <iso>`: `badmodel` (a model archive cut off, one with a corrupt header, one with garbage tables, and textures with a wrong magic, width 0 and
texels past the record: all refused at scan time, plus one good picture) and `eventmod` (the retail event block with every dialogue window pointed at message 5, which `text.toml`
renames). `python tools/checks/moddata_flows.py challenge --mods <dir> --out <shots>` plays the title into the challenge's monster grid with the pad and
takes screenshots (`tools/checks/compare_shots.py` compares two folders of them pixel by pixel).

## Verification of stage 2 (2026-10-13/14)

Build: `<home>/AppData/Local/Temp/ps/fbkmods` (x64, clang-cl); every game run used `PORT_WINDOW_POS=2900,500`, `--windowed`, a scratch card, settings file and
mods folder, and no sound device.

| Check | Result |
|---|---|
| `--selftest` (`port_selftest_moddata.c` is new; `port_selftest_mods.c` was adapted: its records are now real archives and textures) | **1,044 PASS, 0 failures** (854 before); with a copy of the user's `yugioh_fk.ini` 1,046 PASS, 0 failures in 10 of 10 runs (before the last tests were added). Covers: the TOML reader (every supported form, every refused form, 3,900 mutated documents), every table member of the field engine (set, range, array, nested, card number, arenas, stages) and the refusals with their messages, the table values (since 2026-10-14: every member of all 187 monsters, 57 marshals and 61 skill cards and the plain tables against the bytes of the user's `main.dol`, 8,632 members; `PORT_SELFTEST_DOL` or `decomp/orig/GYFEA4/sys/main.dol` of the source tree), text overrides (check, converter, line breaks, raw glyph codes, hand-made reference nodes, 2,000 replacements, the aliases), **a dump of every table loaded back over a scrambled copy is byte for byte the original**, scan, merge, install and removal of six synthetic mods, the record validation (ten kinds of damaged TPL and ten of damaged HSD records, a joint chain deeper than the limit, whole-file archives) and **all 894 model and texture records of the disc pass it**, and the event scripts (the retail block, a dozen damaged copies, 3,000 mutations, the listing, mods with `events.bin`) |
| No mods, frames at 30 Hz (paced, `PORT_SEED=1`, game frames 1000, 1200, 1400, 2600, 3400, 4200; 4:3 and wide 1600x900) | with `PORT_TABLE_FIX=0`: **pixel-identical to the build before this task in all 12 frames**. With the host-layout fix (the default, above): the title frames (1000, 1200, 1400, 3400) are identical, the battle demo's frames 2600 and 4200 differ (29,744 and 6,175 pixels at 4:3: the monsters' animation windows are now the right ones) |
| A data mod applies in game | `datamod_whale` in the challenge's Team Make Up (`moddata_flows.py`): monster 0 is named **Mystic Whale** in the monster grid and the info page; its info page reads HP 5,233 / ATK 5,249 / DEF 4,150 against 2,812 / 5,039 / 4,550 without the mod: the differences are exactly the mod's base values (+2,421 hp = 4,321 - 1,900, +210 atk, -400 def). Shots: `%LOCALAPPDATA%/Temp/ps/fbkmods_review/flow/` |
| An event mod applies in game | the story's first dialogue window shows the mod's text instead of the retail line (`story_base`/`story_event` in the same folder); with no mods the same frames are pixel-identical to the build before (paced) |
| Broken records are refused at scan time | `badmodel` and `baddata`: 14 refusals in the log and the Mods tab, each with file, reason and (data) line; no crash. One damaged model made the converter fault; the scan's guard turned that into a refusal and closed its context |
| Playability | `playability_flows.py win` with no mods: passes (mission 1 won, the map of mission 2); `saveload` with `datamod_whale` installed: passes (win, save, restart, LOAD GAME, mission 2) |
| The whole dump as a mod | `--dump-data` output of every table, the text bank and `events.bin` as `data/` of one mod: 45,543 table edits, 4,787 text edits and an event block, 0 refused; title frame 1400 and battle demo frame 2600 (fix on, paced, `PORT_SEED=1`) are pixel-identical to the same frames without the mod |
| Mods tab | rendered with four mods (a Data column, refused counts, conflict count): `modstab_data.png` |

(The `PORT_TABLE_FIX=0` comparison in the row above is historical: the rebuild and the switch are gone since the decomp types those members. Checked when it went: `--dump-data` of every table, before (rebuild on) and after, is byte for byte identical in all 13 files, and the self test passes with 1,212 PASS.)

Not verified: a person clicking in the Mods tab; **Apply now** with data mods in the middle of a battle or a menu (the self test installs between loader requests); the guard that
turns a converter fault into a refusal on other platforms (it is Windows only: elsewhere a damaged archive that crashes the converter crashes the scan); event scripts beyond the first
dialogue of the story and a modified `events.bin` that adds or moves commands (the check is exact on the retail scripts and on mutations of them); sound ids, model ids and message ids
inside event commands (not range checked); that an effect module chosen through `fx_module` exists (an unknown module is a missing effect); mods with non-ASCII text.


# Mods, stage 3: new monsters

State (2026-10-16; 16-bit ids since 2026-10-31, `docs/monster-limit.md`): a data mod can **add monsters** to the game without replacing
any: up to **9,809** of them, at ids 187..9999 (0xBB..0x270F) except the four reserved ids 255, 439, 530 and 531.
A new monster starts as a copy of an existing monster (its **donor**) and borrows the donor's model, picture, sounds and basic-attack
effect; the mod changes its stats and gives it its own name and texts, and may give it its own model and picture. It shows up in the
card menu's monster grid (with the rest, sorted the same way), can be put into formations, shows in the 3D preview with its own stats,
fights battles, is saved, and comes back after a load even when the mods change. A script can give it to the player (opcode 35).

What made room for the ids is decomp groundwork (`decomp/docs/new-monsters.md` sections 11 and 12, user decisions of 2026-10-08, 2026-10-16 and
2026-10-31): on the PC build monster ids are 16-bit (`MonId`), `MONSTER_NONE` (the empty formation slot) is 0xFFFF instead of 0xBB, and
every place the game tests, loops over or stores a monster id goes through the names of `decomp/include/game/card.h` (`MON_*`, `MonId`,
`AssetSub`, `MON_SCRIPT_ID`), which are the original types, constants and expressions on the GameCube build (byte-identical objects)
and ask this layer on the PC.

Code: `src/port_monsters.c` (the table of defined ids, the hooks the game calls, the save hooks), the `[new_monster.<key>]`
entries in `port_data_tables.c`, the id plan and install in `port_mods_data.c`, the own records in `port_mods.c` (`add_monster_record`),
the picture registration in `asset_host.c`, the texts after the bank in `text_host.c`, `port_selftest_monsters.c`. Tools:
`tools/make_test_mod.py newmonster` / `newmonster_first`, `tools/checks/newmon_flows.py`.

## Quick start

    mods/
      MyMonsters/
        data/
          monsters.toml
        monsters/                     optional: own art, any folder inside the mod
          drake/model.dat
          drake/picture.tpl

`monsters.toml`:

    # Fire Drake: a copy of Red-Eyes B. Dragon (monster 6) with its own stats and texts
    [new_monster.mymonsters_fire_drake]
    donor = 6
    base_hp = 4321
    base_atk = 3210
    base_def = 2109
    book_order = 200                  # the number shown in its grid cell (the default sort key)
    name = "Fire Drake"
    trait.0.name = "Drake Scale"
    special1_name = "Drake Blast"
    special1_desc = "Burns one enemy.\nThe flames last two turns."
    # optional
    # id = 0xC0                       # a fixed id, for scripts that give the monster
    # model = "monsters/drake/model.dat"
    # picture = "monsters/drake/picture.tpl"

The log says `[mods] new monster 187 (0xBB) "mymonsters_fire_drake" from "MyMonsters": donor 6, card number 81, hp 4321 atk 3210 def 2109`.
In challenge mode every monster whose `slot_mask` has bit 2 set (most of them, and so a copy of such a donor) is owned from the start;
in a story the monster is owned once a script gives it (below).

## The entries

The section `[new_monster.<key>]` names a monster by its **key**: 1 to 47 characters of letters, digits, `_` and `-`. The key is what a
save stores, so keep it stable and unique: start it with your mod's name. Every key needs one `donor`; the rest is optional.

| Entry | Value | Meaning |
|---|---|---|
| `donor` | 0..176 (a roster monster) | The monster the new one starts as: its `MonsterDef` (every member below), its card number (so its model and picture), its eight texts, and its sound bank, sound cues and basic-attack effect module |
| `id` | 187..9999, not 255, 439, 530 or 531 | A fixed id. Without it the monster gets the lowest free id (below); use it when a script must name the monster. The four reserved ids are refused ("a reserved id"): the game reads 255 as "none" in its byte-wide fields, and for the other three a trait name's text formula gives the value of a description's. Take fixed ids from a range of your own (for example 5000..5099) so two mods rarely clash |
| `model` | a path inside the mod's folder | Its own model: an HSD archive of at most 0x80000 bytes, the format of a `Model/MONSTER.MRG` record (stage 1). It is checked when the mod is scanned like such a record |
| `picture` | a path inside the mod's folder | Its own card picture: a TPL of at most 0x1240 bytes, a `Texture/PICTURE.MRG` record (a 96x96 CMPR image) |
| any member of `[monster.N]` | as in stage 2 | `base_hp`, `growth_class`, `slot_mask`, `aff`, `size_x`, `trait.1.kind`, `fx.eff_val`, `fx_module`, `card_number`, ... (the stage 2 table of monster members) |
| `name`, `trait.N.name`, `special1_name`, `special1_desc`, `special2_name`, `special2_desc` | text | Its texts (the stage 2 text rules: ASCII and `\n`, at most 250 characters, or an array of glyph codes). The two descriptions exist for every new monster |

Everything is checked when the mod is scanned, with the file and line of a refused entry: a key that is not a key, a donor that is not a
roster monster, an id outside 187..9999 or a reserved one, an unknown member or a value out of range (stage 2), a model or picture path that is empty,
absolute, leaves the mod's folder (`..`, a link) or does not exist, a file larger than its record or one that the record checks of stage 2
refuse. A refused entry is not used; the key's other entries are.

**Ids.** The ids are decided once for the installed set of mods: first the keys with a fixed `id` (in load order), then the others at the
lowest free id, in load order (the order of the mods, then the order of their files and entries). A fixed id that another key already
holds, and a key that no mod gives a donor, are not added (a line in the log and the Mods tab's conflicts). So with the same mods in the
same order every monster has the same id from run to run; when the mods change, ids can change, and saves find each monster by its key
(below).

**Several mods.** A later mod can change a member of an earlier mod's monster (`[new_monster.<their key>]` + `base_atk = ...`): the usual
stage 2 rule, the later mod wins and the conflict is listed. A later mod can also give a different `donor` (the definition is then the
later donor's, with every member edit on top).

**What it borrows and what it does not.**

| | Where it comes from |
|---|---|
| stats, growth, traits, special attack, size, energy, icon, affinity, sort numbers (`book_order`, `alpha_order`) | its own `MonsterDef` (the donor's, changed by the mod) |
| model | the donor's (through the donor's card number); with `model`, its own, served as a file of its own (`Model/NEWMON/<id / 100>/<id>.dat`), and it then gets a card number of its own: the mod's `card_number` (0..9998) when no other monster has it, else the lowest free number from 1000 up (then from 0); card numbers are not saved, so they may change when the mods change |
| card picture | the donor's; with `picture`, its own, served as a file of its own (`Texture/NEWMON/<id / 100>/<id>.tpl`): the card menu registers it when it first draws it, the map and the battle read it when they load the monster's picture |
| sound bank, sound cues | the donor's (the battle intro waits for every monster's bank, so a monster needs one that exists) |
| basic-attack effect | the donor's B module, or the one `basic_effect` names (stage 3b); its look can change with an effect skin (stage 3b). The effects are code: a new one is decompiled C, not a mod |
| special-attack effect | `fx_module` of its own definition (the donor's unless changed): one of the 50 Z modules (stage 3b checks the number) |
| texts | eight messages of its own (0x10000 + 8 * (id - 187) + which), first the donor's texts, replaced by the mod's |

Note: the size of a monster in the 3D preview and on the map comes from `size_x/y/z` of its own definition, but the model's
animations, joints and attachment points are the model's: a donor's basic-attack module run on another model plays the donor's
effect at the joints of the other model, which may look odd. Give a monster with its own model a donor whose model is built the same
way, or expect the attack effect to be placed differently.

**Apply now** (the Mods tab) defines the new monsters of the new set at once; formation slots and ranking entries of the running game
that name a new monster no installed mod defines any more are emptied (a log line says how many), as a load does. A menu that is open
keeps the list it built; restarting is the safe way to add or remove monster mods.

**In the game.** The monster grid of the card menu lists every roster monster that exists (177 retail plus the new ones), sorted by the
current sort key, so it may scroll one or more rows further than before; the last row can have empty cells. Battles, the map, the unit
info windows, the ranking and the popups ("... has joined your army!") use the monster's texts and definition.

## Giving a monster through a script

Opcode 35 of the mission scripts gives a monster (`b4` = 0) by its 16-bit id `w2`, at level `b5`; `b6` nonzero shows the popup. A mod
replaces a mission script as a whole file (stage 1, `files/y01.lsc`, exactly 0x4130 bytes). Give the monster a fixed `id` so the script's
number stays right when other mods add monsters. `make_test_mod.py --disc <iso> --out <mods> newmonster --script` writes such a test:
Yugi's first script gives monster 187 at the start of the story (it replaces the story start's first "remove monster" command, which
does nothing in a new game).

## Saves

PC saves are PC-native (user decision 2026-10-08). Since 2026-10-31 the save format is **version 3**: the roster has a record for every id
up to 9999, formations and rankings hold 16-bit ids, and a table of the new monsters' keys (an 8-byte hash per id) is part of the saved
data. The file is 37 blocks (303,168 bytes on Aurora's card, of its 2,043 blocks). An older save (version 1 or 2, three blocks) is
converted when the game starts, before the card is mounted: the original is copied to `Card A/_backup/A4-GYFE-Yu_Gi_Oh_FK.v2.gci`
(`.v1`, or a numbered copy when the name is taken; never overwritten) and a notice says so once. A damaged older file is left as it is
(the game says it is damaged). On a load:

* the same mods: nothing changes;
* a monster whose key now has another id (mods added, removed or reordered): its roster record, its formation slots and its ranking
  entries move to the new id;
* a monster whose mod is not installed: it leaves the roster, the formations (the slot is empty) and the rankings, and the rest of
  the save loads;
* a monster that is installed but was not in the save: it gets the record a new game would give it (not owned);
* a **version 1 or 2** save (made by a PC build before 16-bit ids): converted at start (above; the roster moves into the larger layout,
  the empty formation slots become 0xFFFF), and from then on saved as version 3. A version 3 save cannot be loaded by an older build (it
  refuses it with the game's own message for a damaged save, and overwrites nothing unless the player saves again; such a save is
  converted again by the next start of a newer build).

The log says what happened: `[save] new monsters: 1 moved to their current ids, 0 removed (their mod is not installed), 1 given a new
record`, `[save] a version 1 save (an earlier PC build) was converted to version 2`. The checksum of the original game covers the data,
so a damaged file is still refused as before.

## Not done, and limits

* **Own sounds and effects** (step 8 of `decomp/docs/new-monsters.md`): a new monster's voice and hit sounds are the donor's bank and cues; a
  new bank would need the sound driver's bank table (192 entries, 189 used) to grow. Its basic-attack effect is the donor's module or any
  other the mod names, with a skin of its own (stage 3b); a new effect is code and is not a mod.
* **Event scripts** (`event.c`) load a monster's module and bank by id for a cut-scene model: they are not redirected to the
  donor, so an event mod that shows a new monster's model gets no module or bank for it (nothing in the retail events does).
* **Battle combinations and fusion rules** (`battle.c` `battle_combo_*`, `cmenu_fusion_rules`) name retail ids; new monsters take part in
  none. Missions' enemy armies and start units (`card_data_missions.inc`) cannot name new monsters (those tables are `const` code-unit
  data, stage 2 "Not done yet"); opcode 41 (an enemy squad) can.
* **More than 9,809 new monsters** needs a new model key (card numbers past 9998) and a larger save (`docs/monster-limit.md` section 8).
* **The monster grid** has 3,329 rows at the cap; the main stick pages it 4 rows per repeat, which is slow at that size (a jump layer is a
  later lane).
* **Scripts** name monsters by fixed id: opcode 35 (give) takes ids up to 9999 as they are; opcodes 36 (remove) and 41 (enemy squad) hold
  a byte, so an id above 254 is written as the escape value 0xBA plus the id as a big-endian halfword in bytes the game does not read
  (bytes 4..5 of opcode 36; bytes 22..23, 24..25, 26..27 of opcode 41's command pair for its three monsters).
* **Unit tables** (`[start_unit.*]`, `[mission.*] enemy.<n>`, `[debug_duel.*]`): a monster `id` may be a new monster's when an installed
  mod defines it (checked when the mods are installed; else the entry is not applied, with a log line), besides 0..176 and 255 (none).
* **Ids are per set of mods**: a script that names a monster by number needs a fixed `id`; two mods that fix the same id cannot both add
  their monster (the later one is refused).
* **The loose-file load mode** (`m%03d.dat`, `p%03d.tpl`; not used by the retail game or the port) reads a new monster's files by its
  card number and is not covered.
* The model's animation sets: the game picks sets 0..8 and falls back for 3 and 4 by `slot_mask` (stage 2 table); a model without the
  sets the battle uses can misbehave. `--dump-data` does not list new monsters (only the retail tables).

## Verification (2026-10-16)

Build `<scratch>/fbknew` (x64, clang-cl). Every run: `PORT_WINDOW_POS=2900,500`, `--windowed`, muted, a scratch card folder and settings
file, scratch mods folders under `<scratch>/newmon/` (test mods made by `make_test_mod.py`, never committed).

| Check | Result |
|---|---|
| `--selftest` | **1,372 PASS, 0 failures** (1,374 with a copy of the user's `yugioh_fk.ini`; 1,307 before; `port_selftest_monsters.c` adds 65: the id tests on PC, the getters and card numbers with and without mods, the scan's refusals, the id plan in two orders, the definition copy and the mods' changes, the texts after the bank, the art donor, the own records through the record layer, the save hooks for the same mods, a moved monster, a missing mod, a damaged file, an unknown version and a version 1 file, and the emptying of live formation slots after Apply now) |
| No mod: the challenge's Team Make Up, paced (`newmon_flows.py grid --paced`, 8 frames: marshal select, formation, grid, grid moved and far down, a monster picked, two detail pages) | **pixel-identical** to the build before stage 3 |
| No mod: the battle demo, paced, `PORT_SEED=1`, game frames 1000..4200 (7 frames) | **pixel-identical** |
| No mod: a save of the build before stage 3 (version 1) loaded by both builds, paced (load message, Team Make Up, formation) | **pixel-identical**; the new build logs the conversion |
| Challenge mode with a new monster (`newmon_flows.py challenge`, mod `newmonster`) | the grid lists 178 monsters; **Test Drake** sits next to its donor (sort number 8) with Red-Eyes B. Dragon's picture and its name in the header; it goes into a formation (`fmon 187,255,255`), the 3D preview shows the donor's model with the drake's name and stats (level 80 in this challenge: HP 5,162 from its base 4,321), and the challenge battle fields it (`bid 187:5162`) through its whole course: 136 phase changes, command and target phases, no hang at the intro (the donor's sound bank) |
| The same with its own model and picture (`newmonster --own-art`: monster 4's records as the drake's files) | grid cell with the own picture at the end of the list (sort number 200, 60 rows with an incomplete last row), the own model in the preview and in the battle; log: `card number 9000 ... own model, own picture`, 2 record overrides |
| A script gives it (`newmonster --script`) and a save | story mode: the drake is owned at the first Team Make Up, goes into formation 0 (`187,81,84`), saved |
| That save loaded with the same mod / with a mod that loads first / with no mods | formation `187,81,84` / `188,81,84` and `1 moved` / `255,81,84` and `1 removed`; no crash |
| `playability_flows.py saveload` and `emptycard` (no mods) | pass: mission 1 won (gold 2,873, the map of mission 2 with bases 1,1,0,1,1,1 as in the playability reference), saved as version 2, LOAD GAME in a new process restores the data (GameData CRC equal), mission 2 plays; no card, an empty card, a corrupt payload, a cut file and a wrong version each give the game's own message |

# Mods, stage 3b: effect skins

State (2026-10-16): a mod can choose **which effect a monster's basic attack plays** (any of the game's 183 basic-attack modules) and
can give a monster an **effect skin**: pictures of its own for the textures the effect draws with, and a colour tint, while that
monster's attack effects run. To pick a module by its look, see the table "What each module shows" at the end of `decomp/docs/game-engine.md` 3.7 (one line per module, with its users). Both work for retail monsters and for new monsters (stage 3). Mods stay data only: the effects are the
game's own (decompiled) code, a skin only changes what they draw with; `effect/B_MODULE.MRG` and `Z_MODULE.MRG` stay refused.

Code: `src/port_fx_skin.c` (skins, which monster an effect belongs to, the texture remap, the tint), `port_png.c` (PNG reading
through the libpng that Aurora already builds), the `[effect_skin.*]` and `effect_skin` entries and `basic_effect` in
`port_data_tables.c`, picture checks and install in `port_mods_data.c`, the hooks in `effect_module_host.c` (around every call of a
module), `include/port_effect_prelude.h` (texture lookup, afterimage colours, notes on attachment points) and `gxstate_host.c`
(prims), `port_selftest_fxskin.c`. Tool: `tools/make_test_mod.py fxskin`. One decomp edit: `MON_FX_B` (below).

## Quick start

    mods/
      GreenDragon/
        data/
          skins.toml
        skins/
          green/beam45.png

`skins.toml`:

    # Mountain Warrior (monster 67) attacks with Blue-Eyes White Dragon's beam, in green
    [effect_skin.greendragon_green]
    texture.45 = "skins/green/beam45.png"   # battle effect texture 45 (the glow sprites) replaced while the effect runs
    tint = [90, 255, 140]                   # multiply red, green, blue (0..255, 255 = unchanged); a 4th value multiplies alpha
    # hue = 120                             # rotate the hue of the drawn colours by degrees (-180..180)
    # tint_screen = false                   # leave the prims that draw a copy of the screen untinted (default: tint them too)
    # tint_models = false                   # leave the see-through copies of monster models untinted (default: tint them too)
    # basic = true                          # the skin applies to the basic attack (default true)
    # special = true                        # ... and to the special attack (default true)

    [monster.67]
    basic_effect = 172                      # the basic attack plays module b172 (Blue-Eyes White Dragon's funnel)
    effect_skin = "greendragon_green"

A new monster takes the same two entries in its own section:

    [new_monster.mymod_drake]
    donor = 6
    basic_effect = 172
    effect_skin = "greendragon_green"

The log says `[mods] effect skin "greendragon_green" ("GreenDragon"): 1 texture(s), tint 90 255 140 255, hue 0; used by 1 monster(s): 67`.
With the Developer tab's "Effect modules" trace (`PORT_TRACE_EFFECTS=1`) every effect start names its monster and skin
(`... start slot 3 b172 (b172) ... monster 67 (module made for another model), skin greendragon_green`) and every module lists the
battle effect textures it uses once (`b172 uses battle effect texture 45 (replaced by the skin)`): that is how to find the numbers to
replace. Blue-Eyes White Dragon's funnel (b000, b172, b173) uses textures 1, 2, 36, 37, 40, 45 and 49.

## The entries

**`basic_effect = <n>`** in `[monster.N]` or `[new_monster.<key>]`: the monster's basic attack plays module `b<n>` of
`effect/B_MODULE.MRG` (0..182; on the console monster *n*'s basic attack is always module *n*). 183..186 are accepted (the dump writes them
for the four model-only monsters) but hold no module. Without the entry a retail monster keeps its own module and a new monster uses its
donor's (also when a mod changed the donor's). On the PC a module that is not decompiled yet plays nothing and the hit lands at once
(`docs/effects.md`); `--dump-data` lists every monster's `basic_effect`.

**`fx_module = <n>`** (stage 2, unchanged meaning): the special attack's module, `z<n>` of `effect/Z_MODULE.MRG`. Stage 3b checks the
number: only the 50 slots that hold a module (8, 9, 10, 20, 30, 34, 37, 39, 42, 47, 48, 61, 64, 68, 69, 71, 75, 88, 94, 97, 98, 110,
111, 121, 132, 149, 150, 151, 154, 162, 163, 164, 168, 171, 175, 180, 181, 182, 257, 261, 267, 269, 270, 271, 273, 276, 278, 298, 299,
310), 4095 (no special attack) or a value the retail tables use (skill card 50, Electro-Whip, names slot 306, which is empty on the disc)
are accepted. The same check applies to `[skill.N] fx_module`. A new monster takes `fx_module` like any member.

**`[effect_skin.<name>]`**: a skin, named like a new monster's key (1 to 47 letters, digits, `_`, `-`; start it with your mod's name).

| Entry | Value | Meaning |
|---|---|---|
| `texture.<n>` | a PNG inside the mod's folder | replaces image *n* (0..65) of the battle effect texture set (`Texture/EFFECT.MRG`, the only textures the effect modules use) while an effect with the skin runs. Width and height are powers of two from 4 to 1024 (they need not match the original's: the effects address textures from 0 to 1); any PNG colour type, the alpha channel is used. The replaced texture's wrap modes are kept |
| `tint` | `[r, g, b]` or `[r, g, b, a]`, 0..255 | multiplies every colour the effect draws (vertex colours of its prims, the colours of a target model's afterimage); 255 leaves a channel as it is |
| `hue` | degrees, -180..180 | rotates the hue of those colours (before the tint). Colours that are grey (white glows) have no hue to rotate: give them a tint, or a texture of your own |
| `tint_screen` | `true` / `false` (default `true`) | whether the prims that draw a copy of the screen (screen flashes, distortion bands) are tinted too |
| `tint_models` | `true` / `false` (default `true`) | whether the copies of monster models the effect draws are tinted too: the see-through model shells around the attacker (the Blue-Eyes funnel b000, b162, b163, b172, b173, b181, b182; the model chains of b009, b079 and the scr bodies), model captures (blur and flare bodies) and the colours of a target's afterimage (b057, b061). The rest of the effect is tinted as before |
| `basic`, `special` | `true` / `false` (default `true`) | whether the skin applies to the monster's basic attack and to its special attack |

**The model copies.** Several effects make a monster glow by drawing it again: they copy the picture around the monster into a texture and
draw that copy as see-through shells that grow around it, or draw the model alone into a texture and fade it out. With the tint on these
copies take the skin's colour, so a strongly tinted skin colours the monster itself during the attack; `tint_models = false` keeps the
monster's own colours while the rest of the effect is tinted. (On the PC side: a prim that samples copy texture slot 3, where both kinds of
copy are made, is a model copy; one that copies the screen first or samples slots 0 to 2 is a screen copy, `tint_screen`. A screen-wide
pass drawn from slot 3 counts as a model copy, since the prim cannot tell the two apart.)

**`effect_skin = "<name>"`** in `[monster.N]` or `[new_monster.<key>]`: the monster's attack effects use the skin; `""` takes a skin away (a
later mod can do that). Several monsters can share a skin. A name that no installed mod defines is said in the log and leaves the monster
without a skin. A new monster does not inherit its donor's skin.

Everything is checked when the mod is scanned, with the file and line of a refused entry: the skin name, a texture number outside 0..65 or
missing, a path that is empty, absolute, leaves the mod's folder or does not exist, a file larger than 8 MB, a file that is not a PNG or
does not decode, sides that are not powers of two from 4 to 1024, a tint that is not three or four integers 0..255, a hue outside
-180..180, a flag (`tint_screen`, `tint_models`, `basic`, `special`) that is not `true` or `false`, a `basic_effect` past 186, an `fx_module` that names no module. The pictures are
decoded at scan time, so installing the mods reads nothing.

**Several mods.** As everywhere: a later mod's entry replaces an earlier one's for the same member (`effect_skin.<name>.tint`,
`effect_skin.<name>.texture.45`, `monster.67.effect_skin`), and the Mods tab lists the conflict. So a later mod can change one texture of
an earlier mod's skin, turn `effect_skin.<name>.tint_models` off, or point a monster at its own skin.

## What a skin changes, and what it does not

* **Which effects.** An effect is the monster's when the battle starts it for that monster's attack: the acting monster's basic attack
  (kind 0, its `basic_effect` module) or special attack (kind 1, its `fx_module`). The port finds the monster from the battle's acting
  monster (`BattleState.acting_latch`) and the module that starts (`port_fx_skin_effect_start`). Skill cards start their own module:
  they get no skin, unless the card's module happens to be the acting monster's special attack module too. Keying skills by the card
  would be cheap (the card in use is `BattleState.skill_slot` of the acting monster), but nothing asks for it yet.
* **Textures.** Only the battle effect set (`asset_get_image(4, 0, n)`): the effect prelude's texture lookup asks the skin while the module
  runs. A texture the effect fetched once at its start is the skin's for the whole effect, as it should be. Render textures (screen
  copies, model captures) are not textures of the set.
* **Colours.** Every prim the module submits while it runs (its start call and every tick) is tinted **in its copy in the prim buffer**,
  never in the module's own record (which the effect code reuses for the next prim); a prim it draws at once (`gfx_draw_prim`) is drawn
  from a tinted copy. So other effects, the HUD and the models are never touched, and the skin ends with the effect. The colour of a
  target model's afterimage (`battle_model_afterimage`, b057 and b061) is tinted too. `tint_screen` and `tint_models` leave the copies of the screen
  and of monster models out (above). The full-screen pass that the blur and flare families draw after a
  screen grab (`gfx_fill_backdrop`: black with alpha 0, a clear) is left alone; tinting black changes nothing. What a texture itself looks like changes only with a picture of your own:
  the tint multiplies the vertex colour, and the game's TEV stages multiply that with the texture.
* **Not changed:** model flashes made through HSD (the monsters' own materials), lights the effect adds to the scene (their colour comes
  from module data), sounds, timing, damage. A size scale of the effect is not offered: the modules place most of what they draw in world
  space (orbs, helices, guide lines) and only some parts through the aim matrix (`math_build_srt`), so scaling the matrix would pull those parts
  away from the rest; a scale that is right would need every world-space point moved around the source, which no single hook sees.

**A module on another model.** A basic-attack module was made for one monster's model: it gives attachment points the joint numbers of
that model (`battle_model_set_attach_joint`) and reads them back (`battle_model_attach_pos`). On another model a joint may not exist; the game's own functions already
refuse it (the point then reads as missing and the module keeps its last position, as on the console), so nothing crashes, but the effect
may start from the wrong place. The trace says which point a module did not get (`b172 asks for attachment point 0 (joint 1) and gets
none ...`); a module can also ask before the model's update has filled the point in (b172 does at its first tick), so one such line at
an effect's start is normal. Choose a donor or a
`basic_effect` whose model is built like the monster's.

## For an effect composer

The skin layer is the place a later effect composer (timeline effects from the effect library) plugs into: `port_fx_skin_define` /
`_set_texture` / `_set_tint` / `_set_hue` / `_set_flag` define a skin from code, `port_fx_skin_assign` gives it to a monster,
`port_fx_skin_effect_start` and `port_fx_skin_enter/_leave` mark the calls of an effect, and `port_fx_skin_current` says what is current.

## Making a test skin

`make_test_mod.py --disc <iso> --out <mods dir> fxskin [--monster N]` writes four mods from the user's disc (never commit the output):
`FxSkinTest` (monster N, default 54, Celtic Guardian, which attacks at game frame 1980 of the battle demo with `PORT_SEED=5` and `--movie-file none`, attacks with b172 in a green skin: texture 45 recoloured green with stripes, tint `[90, 255, 140]`),
`FxModuleOnly` (the same module, no skin), `FxSkinNoop` (a red skin and a module choice for monster 150, which is not in the battle
demo) and `FxSkinNewMon` (the stage 3 test drake with b172 and the green skin; install it with `newmonster`). `fxskin --texture 45 --png
out.png` writes one texture of the set as a PNG to start a picture from (the decoder handles the set's CMPR, IA8 and IA4 images).

## Verification (2026-10-16)

Build `<scratch>/fbkfx` (x64, clang-cl). Every run windowed and muted on the second monitor (`PORT_WINDOW_POS=2080,100`), with a scratch card
folder and settings file under `<scratch>/fxskin/`; test mods made by `make_test_mod.py fxskin` and `newmonster` (never committed).

| Check | Result |
|---|---|
| `--selftest` | **1,412 PASS, 0 failures** (the stage 3 base had 1,372; `port_selftest_fxskin.c` adds the pictures (RGBA8 tiles, PNG round trip, refusals), the format and every refusal listed above, install (skins, references, a missing skin, `basic_effect` for retail and new monsters, a new monster following its donor's changed module), keying (outside a battle, the acting monster's basic and special attack, `special = false`, nobody acting, a new monster), the texture remap and the tint (rectangle, per-vertex prim, screen copy, command, through `gfx_submit`, alpha)). The stage 2 bit-field test now sets `fx_module = 298` (it set 2000, which no longer passes the module check) |
| GameCube build | `233 files OK`, `main.dol: OK`; all 486 objects byte-identical to the build before the lane |
| No mods: battle demo `PORT_SEED=5`, `--movie-file none`, paced, 11 shots from game frame 1000 to 2400 (the first attack of monster 54 at 1980) | **pixel-identical** to the build before the lane (same PNG files) |
| A mod with a skin and a module choice for a monster that is not in that battle (`FxSkinNoop`) | **pixel-identical** |
| `[monster.54] basic_effect = 172` (`FxModuleOnly`) | monster 54 (Celtic Guardian) attacks with Blue-Eyes White Dragon's funnel instead of its own b054: the motes and glow around it, the blue burst on the target, the shell and the beam |
| The same with the green skin (`FxSkinTest`) | the motes draw the green striped texture 45, the glows, the burst ring and the shell are tinted; the trace says `b172 uses battle effect texture 45 (replaced by the skin)` and the start line names the monster and the skin |
| Challenge mode, the stage 3 test drake (`NewMonTest` + `FxSkinNewMon`: `basic_effect = 172` and the skin) | the drake fights in the challenge's first battle; both of its basic attacks start b172 with `monster 187 (module made for another model), skin fxskinnewmon_green`; the funnel plays on the Red-Eyes model with green motes and tinted glows (the model shells the funnel draws are tinted too); no attachment point missing |

Review pictures (game content, not committed): `%LOCALAPPDATA%/Temp/ps/reference/effect_skin_review/` (`sheet_demo_seed5_base_module_skin.png`:
five frames, columns own module / b172 / b172 with the skin; two crops; `frames_seed5/` all runs; `challenge/` the drake's two attacks).

**Not verified:** clicks in the Mods tab (the skins show as data edits there; no new UI), Apply now while a skinned effect runs (the slot's
skin is decided at the effect's start, so a running effect keeps the old one; a skin's pictures are never freed, so nothing dangles), frame
generation above 30 fps with a skin (the tint is in the prim colours, so the replayed stream carries it; not looked at), skill cards
(unskinned by design), every one of the 183 modules on a foreign model (only b172 on Celtic Guardian and on the Red-Eyes model), a
Linux/macOS build (`port_png` needs Aurora's PNG target; without it pictures are refused with "this build reads no PNG files").

**`tint_models` (2026-10-16, user request after the review).** Checks: `--selftest` **1,421 PASS, 0 failures** (new: the flag is read,
refused when not a boolean, a later mod turns it off over an earlier mod's `true`; a prim sampling copy slot 3 is a model copy and is left
alone, one sampling slot 0 is a screen copy, a prim with an effect texture is still tinted; the afterimage colour is left alone). Battle
demo `PORT_SEED=5`, `--movie-file none`, paced: no mods still pixel-identical to the build before the lane (frames 1000 to 2015);
`tint_models` true gives the same pictures as before the switch existed; `tint_models = false` differs only where the funnel's see-through
shells are drawn (game frames 2050 and 2080: the big shells around the target keep the scene's colours, the beam, orbs, glows and the
replaced texture stay green). Shots: `effect_skin_review/tint_models_true_vs_false_f2050_f2080.png` and `frames_tint_models/`.
