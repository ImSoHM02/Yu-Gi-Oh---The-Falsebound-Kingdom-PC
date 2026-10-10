# Mods, stage 1: loose files and archive records

State (2026-10-10): a modder drops folders into `mods/` next to `yugioh_fk.exe`. The game then uses their files instead of the
disc's, with no change to the disc image: whole files (any file the game reads, within the limits of its buffers) and single
records inside the big `.MRG` archives (a monster's model, a card picture, a scenery model, a texture, a sound cue slot). Stage 1 is
data only: nothing a mod contains is ever run. Stage 2 (data and script mods) and stage 3 (new monsters, `docs/new-monsters.md`)
build on the record layer and the layout table described here ("What stages 2 and 3 build on").

Code: `port/src/port_mods.c` (scan, load order, hooks, the menu's back end), `port_mods_layouts.c` (the table of archive layouts and
size rules, each row citing the decomp site), `port_mods_fs.c` (link resolution, the self test's helpers), `port_menu_mods.cpp` (the
Mods tab), `port_selftest_mods.c`, the hook in `dvd_host.c`, `port/tools/make_test_mod.py`. No decomp source is edited.

**Only install mods you trust.** A mod cannot run code, but the game reads its files the way it read the disc: its loaders
trust what a file says (sizes, counts, offsets inside models, textures, scripts, sound packs and movies). A broken or crafted
file can crash the game or corrupt its memory. The loader refuses what it can check cheaply (sizes against the game's buffers,
record room, path escapes, effect code, and every frame of a replacement movie); it cannot check the inside of every format.

## Quick start (for modders)

    <folder of yugioh_fk.exe>/
      mods/                             (or the folder you pass with --mods-dir)
        MyMod/
          mod.ini                       optional: name, author, version, description
          files/                        mirrors the disc
            Model/MONSTER.MRG/042.dat   record 42 of Model/MONSTER.MRG: the model of monster 42
            Texture/PICTURE.MRG/042.tpl record 42 of Texture/PICTURE.MRG: its picture
            Movie/fka_opmv.thp          a whole file: replaces the opening movie

* The folder name is the mod's name. A folder whose name starts with `.` or `_` is ignored (a place for work in progress).
* `mod.ini` is `key = value` lines (`name`, `author`, `version`, `description`; `#` and `;` start comments). The menu shows them.
* `files/` mirrors the disc: `files/y01.lsc`, `files/Model/MONSTER.MRG/042.dat`. Upper and lower case do not matter, slashes can be
  either kind. `python port/tools/make_test_mod.py --disc <iso> list` prints the disc's files.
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
| `Model/BATTLE00..19.MRG`, `LOCAL00..29.MRG` (50) | the scene loader, whole file | arena + 0xB68000, 0x1D0000 bytes below the heap; the game cuts the file by an offset table in its `.data` | at most 0x1D0000 bytes; bytes past the table's last offset are never used |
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
| `Model/MONSTER.MRG` | 187 on the disc (indices 0..186); up to 254 accepted | the **monster id** (below) | 0x80000 bytes, **including the archive's own size word** | `model.c` `fn_8009B414`: offset `index << 19`, size 0x80000 |
| `Model/BATTLE00..19.MRG` | 20 each | position `i` in the arena's 20 scenery placements (`scene_def.h`, `ArenaDef.place`), loaded into model slot `0x14 + i` | `t[i+1] - t[i]` of the offset table `lbl_8018B69C[arena]` (0 = an empty slot: refused) | `model.c` `fn_8009B7FC`, `fn_8009B610` |
| `Model/LOCAL00..29.MRG` | 20 each | position `i` in the stage's placements (`StageDef.place`) | `lbl_8018C0C4[stage]` | the same |
| `Model/SCENE.MRG` | 24 | the event script's model id (below 0x18) | `lbl_8018CD94[id+1] - lbl_8018CD94[id]` | `unit_800CFFBC.c:255` |
| `Texture/PICTURE.MRG` | 188 on the disc (0..187); up to 256 accepted | the **monster id**; 0xBB is the blank picture | 0x1240 bytes (a 96x96 CMPR TPL) | `asset_path.c` `fn_8009005C` case 1 |
| `Texture/MINIMAP.MRG` | 23 | the stage id | 0x1240 | case 2 |
| `Texture/SYSTEM.MRG` | 7 | 0 icon, 1 loc_eff, 2 worldmap, 3 build, 4 loading, 5 title, 6 demo | `lbl_8018ADE0` | case 0 |
| `Texture/EVENT.MRG` | 9 | position in `lbl_8018AE00` (ids 0x17, 0x19, 0x65, 0xCA..0xCE, 0x190) | table | case 3, `unit_800CFFBC.c:319` |
| `Texture/EFFECT.MRG` | 1 | 0 | `lbl_8018AE28` | case 4 |
| `Texture/GENERAL.MRG` | 57 | the id of asset kind 5 (below 0x39) | 0x1840 | case 5 |
| `Texture/BASE.MRG` | 18 | 0..9 are ids 0..9, 10..17 are ids 0..7 of the subs from 10 | 0x1840 | case 6 |
| `sd_intr/SECTL.MRG` | 248 on the disc; up to 256 accepted | the cue slot: monster id 0..0xBA, items from 0xBB, etc from 0xF8 | 0x100 bytes (64 cues of 4 bytes) | `sound_if.c` `fn_800CA944` |

The offset tables are the game's own arrays (`extern` in `port_mods_layouts.c`), so the layout cannot drift from the code that reads it;
the self test checks, for every layout, that the original size it implies is the disc file's length and that the records tile the file.

**The record index and the monster id.** The game finds a monster's model and picture through its **card number**:
`fn_8009B414(slot, card)` and `fn_8009005C(1, id, card)` turn the card number back into a table position with `fn_800A55C0` (the first match
in `lbl_80179092`, `src/game/card_tables.c`) and use that position as the record index. The table has no duplicates, so the record index
**is the monster id** (the position of the card number in that table). Ids 0..0xB0 (177) are the roster monsters, 0xB1..0xBA are model-only
entries (variants of the Egyptian god monsters, the three title models are 0xB8..0xBA), 0xBB (card number 0x378) is "none" and, in
`PICTURE.MRG`, the blank picture. Card numbers 0x372..0x37C draw the pictures of 0xA1..0xA3 (`asset_path.c` remaps them to 0x360..0x362 before
the lookup), so records 0xB1..0xBA of `PICTURE.MRG` are never read. `docs/new-monsters.md` has the whole id flow; `python
port/tools/make_test_mod.py` takes ids and does the copying.

**Appending records.** `MONSTER.MRG` (up to index 254), `PICTURE.MRG` (255) and `SECTL.MRG` (255) accept record indices past the disc's last one:
the file the game sees is as long as the highest appended record needs (`DVDFileInfo.length` grows; the bytes between are zeros; reads of
the appended part never touch the disc). The game's own range checks (`index >= 0xBB` in `fn_8009B414` and so on) keep it from asking for
such records until stage 3 widens them; the self test reads appended `SECTL.MRG` records through the game's own loader.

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
| `mods.dir` | the mods folder, empty = `mods` next to the executable; `--mods-dir <path>` / `PORT_MODS_DIR`; read at start |
| `mods.order` | mod folder names separated by `\|`, **first loaded first**; mods not in the list follow alphabetically, so a newly installed mod loads last and wins |
| `mods.disabled` | folder names separated by `\|` that are installed but not loaded |

Where two mods change the same file or record, **the later mod in the order wins**, and every such place is logged
(`[mods] conflict: Model/MONSTER.MRG record 42: "B" replaces "A"`) and listed in the Mods tab. A whole file in a later mod replaces the
earlier mods' records of that archive (they are listed as not used); records of a later mod go on top of an earlier mod's whole file. A
folder name with a `|` in it is ignored (a message says so); the settings value holds up to 1023 characters (about 70 mods).

The index is built once at start (`port_mods_resolve`: disc path to override, archive to sorted records), so the per-read check is a
lookup by path and a walk over the few records of that archive; with no mods installed the hooks return at once.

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

* `port/tools/make_test_mod.py --disc <iso> --out <dir> modelswap --from 1 --to 184` writes `modelswap_1_over_184/` (a `mod.ini` and
  `files/Model/MONSTER.MRG/184.dat`: monster 1's model as monster 184's); `pictureswap`, `movie` (a 150 MB replacement for the 21 MB opening
  movie), `texture` (a damaged `Texture/SYSTEM.MRG`), `all`, `list` (the disc's files). It reads the plain disc image (`--disc`) or a folder of
  extracted files (`--files`, for example `orig/GYFEA4/files`; the output is identical); the output is game content: never commit it.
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
  runs on `SECTL.MRG`; no game code asks for them yet (the game's own bounds, stage 3).
* A mod file that changes on disk after the scan is read as it is at that moment (a record is read each time it is needed, a whole file
  when it is opened); the size seen by the game is the size at scan time.
* The sound driver is not asked to convert anything for mods: `grp.pac`, `system.grp` and `str.pac` replacements are read by the same
  driver code as the disc's files and must be in the disc's own (big-endian) format. The identity of its output was checked with the
  disc's own bytes as the mod, not with changed sound data.
* The settings value that holds the load order is 1,023 characters (about 70 mods with short names); more is cut off at 128 mods anyway.

## What stages 2 and 3 build on

* **The layout table is the foundation.** Every archive with a regular layout is described once, with its source; stage 2's data mods (the
  game's tables in `.data` made data-driven on PC: the scenery offset tables, the card number table, monster definitions) change what the
  layouts read, and the records and the index rules follow because the layouts point at the same arrays.
* **New monsters** (`docs/new-monsters.md`): a monster's record index is its id, so a new monster `n` is `MONSTER.MRG/<n>.dat`,
  `PICTURE.MRG/<n>.tpl` and (with the audio backend) `SECTL.MRG/<n>.bin`, all appendable up to the indices above; what remains is the game's
  own bounds, ids and tables (the 110 lines of groundwork in that document) and the card-number table. The loader side needs nothing more.
* **Script and event mods.** Mission scripts (`*.lsc`) and the map and world files are already whole-file overrides, converted at load by
  their layouts (the exact sizes above). The event scripts and the text bank live in the DOL, not in files: stage 2 needs the port to
  extract them (it already does, `extract_dol_data.py`) and to let a mod replace them.
* **Loose-file loads.** The game has a load mode that reads loose `m%03d.dat` / `p%03d.tpl` / `sys%03d.tpl` files instead of the archives
  (`lbl_8018AD90`, `asset_path.c`, `model.c`). A mod can already add such files as whole files; using them is a decomp-side switch.
