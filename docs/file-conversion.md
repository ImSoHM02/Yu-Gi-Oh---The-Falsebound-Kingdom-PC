# Raw big-endian game files: conversion at load (mission scripts, terrain, world map)

State (2026-10-08): the three file kinds the plain loader (request category 4 of `decomp/src/game/dvd_file.c`) hands to the
game as raw big-endian images are converted to host layout once, in place, right after the read and before the request's
callback. Story mode now runs from NEW GAME through the first mission's dialogues (about 40 messages, with the game's own
text, portraits and backgrounds), the Team Make Up menu and the world map's menu into the first mission's map scene, and
plays there under scripted input (the last sections say how far and what stops it). This is the same principle as the
archives and the TPL files (user decisions 2026-10-07 and 2026-10-08): typed fields are swapped once at load, bulk
payload bytes stay as they are, there are no byte-swap accessors in game code, and no decomp source is edited.

## Inventory: every file the game reads from the disc

The disc has 179 files (`decomp/orig/GYFEA4/files`). The game reads them through four paths: the asynchronous loader
(`dvd_request_queue` / `dvd_request_queue_simple`, `dvd_file.c`; request categories 0 to 5, `dvd_file.h`), the sound driver's own
`DVDFastOpen`/`DVDReadAsyncPrio` calls (`decomp/src/sound/sd_loader.cpp`), the effect module loader (category 1) and the
movie reader (category 5). `PORT_TRACE_DVD=1` prints every request of a run.

| Files | Count | Read by | What the game does with the bytes | Class | Status |
|---|---|---|---|---|---|
| `y01..y23.lsc`, `s01..s22.lsc`, `j01..j11.lsc` | 56 | `hub_enter` (hub), scene map init `map.c:417-437`, category 4 | `MissionScript` (`map_types.h`, 0x4130 bytes): u8 header and node records, u16/s16 header fields, 0x400 commands whose arguments are u8 or u16 by opcode; read in place | **typed conversion** | **done here**: `file_convert.c`, `script_layout.c` |
| `map000_map_000.dat` .. `map025_map_025.dat` | 26 | same, category 4 | terrain: 91 x 91 f32 heights, 90 x 90 u8 terrain ids, 24 zero bytes (0xA120 bytes); `map_terrain_at` indexes it by raw offset | **typed conversion** | **done here**: heights swapped, ids and tail untouched |
| `MAP000W.DAT` .. `MAP025W.DAT` | 26 | same, category 4 | 103 x `Vec` (309 f32, 1236 bytes, identical in all 26 files); loaded at `map_get_world_file()`, **read by no decompiled function** | **typed conversion** | **done here** (all words swapped; nothing reads it yet) |
| `icon/card_y.bin`, `card_s.bin`, `card_j.bin` | 3 | `save.c:258-262`, category 4 | 16,384 bytes of memory-card banner and icon pixels (RGB5A3), copied into the save image and written to the card | byte data | none needed (the card stores them big-endian) |
| `texture/*.MRG` | 7 | `asset_path.c`, category 3 | TPL files: three small structs relocated in place, texels and palettes | converted (descriptor-driven) | done: `tpl-textures.md` |
| `Model/MONSTER.MRG`, `SCENE.MRG`, `BATTLEnn.MRG` (20), `LOCALnn.MRG` (30) | 52 | `model.c`, category 0 | HSD archives: object graph relocated by `HSD_ArchiveParse`, display lists and vertex arrays stay for the GPU | converted (descriptor-driven) | done: `model-archives.md` |
| `sd_intr/SECTL.MRG` | 1 | `sound_if.c`, category 2 | 4-byte cues of two u16 words with a bit-field | converted (bit-field aware) | done: `dvd_host.c`, `sound-host.md` |
| `sd_intr/grp.pac`, `system.grp`, `sd_strm/str.pac` | 3 | the sound driver, direct DVD reads | pack headers, bank headers, stream headers are big-endian words, sample data is ADPCM | converted in place in the driver's read hook | done: `snd_host.cpp`, `sound-host.md` |
| `effect/B_MODULE.MRG`, `Z_MODULE.MRG` | 2 | `effect_module.c`, category 1 | REL code modules (decompiled on the decomp side, never converted) | not data | not read: `effect_module_host.c` reports every effect finished |
| `Movie/fka_opmv.thp`, `fka_trial.thp` | 2 | `thp.c`, category 5 | `thp.c` copies four big-endian header structs into `MovieState` (`MovieHeader` 0x30, `MovieCompInfo` 0x14, `MovieVideoInfo` 8, `MovieAudioInfo` 0xC; u32 fields and one f32) and reads the first u32 of every frame as the next frame's size (`thp.c:518`) and the table of u32 component sizes at frame offset 8 (`thp.c:666`, `:691`); the compressed components go to Aurora's `THPVideoDecode`/`THPAudioDecode` untouched | **typed conversion** | **done here**: `thp_convert.c`, see "THP movies" below |
| `opening.bnr` | 1 | nothing in the decomp | banner image for the GameCube menu | not read | none |

DOL-resident data (not files): every game table, the text bank, the font and the event script tables are read from the disc
image's `main.dol` at start with a typed byte swap (`port_dol_data.c`, `port_events.c`, `dol-data.md`; until 2026-10-29 the text bank
and the event scripts were extracted at build time and the other tables compiled in). The event script player
(`event.c`) assembles every multi-byte operand from single bytes (`EVT_U16`, `EVT_S16`: `(p[i] << 8) | p[i + 1]`),
so it is endian-safe and its byte-code array stays `u8`. Region A's `.data` tables are defined in C (host order).

## The hook (`dvd_host.c`, no decomp edit)

`port_DVDReadAsyncPrio` replaces the SDK's asynchronous read: it reads synchronously through Aurora and then runs the
loader's callback in place. Right after the read, before the callback, it calls `port_convert_game_file`, next to the
sound cue conversion: for a request of category 4 whose destination is the buffer just read, whose offset is 0 and whose
length is the whole file (every conversion below needs the whole image), `port_file_convert(path, data, size)`
classifies the file **by name** (case-insensitive, any directory or `DVD:` prefix ignored: `*.lsc`,
`mapNNN_map_NNN.dat`, `mapNNNW.dat`) and converts it in place. A file of the right name and the wrong size is left alone
and logged. The converted buffer has the same size and layout as the file image, so every raw offset in game code
(the arena slots at `+0x148000` and `+0x15213F`, the 0x130-byte script header, the 91-float row stride `0x16C`,
the id grid at `+0x8164`) stays valid. `PORT_TRACE_DVD=1` prints one `[file]` line per conversion with the number of
values swapped.

Mods (`mods.md`) sit **below** this conversion: a whole-file override reaches the hook as the file's bytes (Aurora's DVD overlay serves the
loose file with its own length), and the records of mods are copied into the read buffer right after the disc read and before
`port_convert_game_file` and the callbacks run. A mod's mission script, terrain or world map file therefore must have exactly the size the
conversion needs (0x4130, 0xA120, 1236 bytes: the mod loader refuses other sizes) and is converted like the disc's.

## Mission scripts

Layout (`decomp/include/game/map_types.h`, `MissionScript`): `ScriptHeader` (17 bytes), eight `ScriptNode` (0x11 bytes), three
reward bytes, `win_msg[3]` and `lose_msg[3]` (u16 message ids, 0xFFFF = none), sixteen `ScriptPlacement` (8 bytes, s16 `x`,
`z` at +4 and +6), two u16 entry points at 0x128 and 0x12A (the hub reads them as `*(u16*)&pad128[0]` and `[2]`, the map
scene as `start_cmd`; 0xFFF0 and 0 mean "no entry" in the last script of each story), then 0x400 commands of 16 bytes
(`u8 kind, u8 op, u8 arg[14]`; kind 0 = command, 0x4C = marker whose u16 at +2 is the mode, 0xFF = skipped).

Converted: the six message ids, the 32 placement coordinates, the two entry points, the u16 of every marker, and the
16-bit argument fields of every command, from the table. Everything else is a byte (or text the authoring tool left in
the unused tail of most commands) and stays as it is. That is 397 values for `y01.lsc` and 10,657 over the 56 scripts
(8,417 command fields, 2,240 header values).

**The table** (`script_layout.c`, 49 rows, 161 fields) lists, per opcode, the offset and width of every argument the
interpreters read, and what the interpreter does with the value (`SEM_MSG`, `SEM_JUMP`, `SEM_BRANCH`, `SEM_FLAG`,
`SEM_SIDE`, `SEM_UNIT`, `SEM_NODE`; only the self test uses it). Provenance: it is the set of reads of every `case` of
the two interpreters, the map scene's `map_script_step` (`map.c`; arguments through `CB_066c(o)` byte, `CW_066c(o)`
u16, `CS_066c(o)` s16 at command offset `o`) and the hub's `hub_script_step` (`hub.c`; `arg.b[i]`, `arg.w[i]`). The
two never read an offset with different widths (the checker enforces it, and that no two fields of an opcode overlap), and the
hub's reads are a subset of the map scene's for the opcodes they share (12, 13, 14, 22, 25, 27, 28, 35, 36, 40, 43, 64); 37 and 38
(location icons) exist only in the hub. Opcodes 15, 16, 17, 30, 31 read
no argument and have no row; opcode 0 is the empty command that fills the unused part of every script. `tools/check_script_layout.py` re-derives the
table from the two functions (with the macro forms above and the raw `arg` forms) and fails on any difference, so a decomp
change of an interpreter cannot silently outdate it (`python tools/check_script_layout.py`; it also fails on a
deliberately broken copy of the table, which was tried).

Two shapes the table has to know:

* **Opcode 41 (an enemy squad appears) is two records long.** It reads `CB_066c(0x10)` to `CB_066c(0x14)`, which is
  bytes 0 to 4 of the next record, and the interpreter steps `pc += 2`. The second record is data (a level byte where
  `kind` would be, a monster id where `op` would be, skill ids), not a command, and the converter's linear walk skips it. Taking it
  for a command would swap bytes that opcode 41 reads as `u8`. It is the only opcode that reads past offset 15.
* **The same bytes are read as `s16` and `u16`** in different opcodes (24, 33, 45, 54 read coordinates as `s16`; the
  reach, branch targets and ids as `u16`). A swap is the same for both; the table keeps the distinction (`S`, `W`) for
  documentation and for the checker.

**Validation** (`port_selftest_files.c`, run by `yugioh_fk --disc <iso> --selftest`): all 56 scripts of the disc are loaded
through the game's own loader (so the hook is what runs), compared against a raw read of the same file through Aurora,
and checked against what the interpreters rely on: 57,243 commands, 51 distinct opcodes seen, 8,417 command fields and 2,240
header values; every message id (`win_msg`, `lose_msg`, opcode 22) is 0xFFFF or below 4,791 (the size of the text table
`text_msg_index`); every jump and branch target (opcode 27, and the 19 branch opcodes 32 to 34 and 48 to 63) is 0, 0xFFFF
(return, branches only) or the file offset of a real command that is not the second record of opcode 41; every unit, base and flag index
is in range (`g_map_units[side][unit]`, `g_map_units[2][node]`, the 16 flags); every command has kind 0, 0x4C or 0xFF
and an opcode with a table row (or one of the argument-less ones); both entry points are a command, 0 or 0xFFF0;
placements: mode 0 names one of eight bases, mode 1 lies inside the 90 x 32 map; no byte outside the listed fields
differs from the raw file. **0 violations.** A layout that took a 16-bit field for two bytes (or the reverse) fails these at once (a swapped
message id is above 0x4700, a swapped target is not 0x130 plus a multiple of 16). The value ranges of every field over the 56
scripts, tabulated while the table was built, agree with how the interpreters use them: for instance opcode 27's targets run from
0x2D0 to 0xE60, opcode 35's `w2` from 0 to 0xB0 (monster ids are below 0xBB), opcode 61's `w2` and `w4` are marshal and monster
ids (at most 0x37 and 0xA9) and its `w6` and `w8` are targets.
The synthetic part checks the exact swaps through the game's own types (`MissionScript`, `HubCmd`), that the unlisted
tail bytes and opcode 41's second record are untouched, and the wrong-size refusal.

Not pinned down: nothing in the 49 rows was a guess, but the **meaning** of some bytes is not worked out
(opcode 12's two u16 combine as `w4 + w2 * 10000`, opcode 22's `w6`, the unread bytes 8 to 13 of opcode 24, the whole of the
node records beyond the fields `map_build_bases` copies). They are converted or left correctly because the widths are known; the meaning is for
the decomp's names. One row of the table is used by no script of the disc, opcode 20 (damage an army slot by a percentage); its
row comes from the interpreters alone (the self test prints the unused rows).

## Terrain and world map files

`mapNNN_map_NNN.dat` (0xA120 bytes): `f32 height[91][91]` (0x8164 bytes, row stride 0x16C: `map_terrain_at` reads
`g[gz + 1][gx]` through a `f32 (*)[91]` cast of the buffer), `u8 id[90][90]` at +0x8164 (0x1FA4 bytes, terrain id of each
32-unit cell), 24 zero bytes. The 8,281 heights are swapped; the ids and the tail are bytes. Over the 26 files the heights lie in
-56.94 to 402.56 (map 25 is a flat dummy of zeros), every one finite and equal to the raw big-endian value. The three buffers (terrain at `+0x148000`, the world map file behind it
at `+0x152120`, the script at `+0x152720`) lie in the arena range that `effect_module.h` gives to the effect work areas
(`+0x148000 + j * 0x8000`). That overlap is the original's: a battle's effects overwrite them, which is why the map scene
reloads all three files when it is entered again in engagement mode (`map_enter`, `mode == 9`). Every reload goes through
the hook again, so the converted copy is never stale; with the effect modules stubbed nothing overwrites them in the first place.

`mapNNNW.dat` (1236 bytes): 103 `Vec`s of `f32` (every word is a float; the 26 files are byte-identical). Nothing in the
decompiled code reads the buffer `map_get_world_file()` returns (the loads in `hub_enter` and the map scene init are the only
users), so this is converted on the strength of its contents (every word is a plausible coordinate); a REL effect module may be
the reader.

## THP movies (2026-10-09)

The movie player (`decomp/src/game/thp.c`) reads a THP 1.0 file in pieces through the loader's request category 5 (the stream category,
`DVD_ID_CATEGORY_STREAM`), and every piece except the compressed components is a run of big-endian u32 words that the player copies into
its own state or uses as a number. The hook calls `port_thp_convert_read` (`thp_convert.c`) right after the read, before the callback, for a
category 5 request, with the request's own `path`, `offset` and `size` (not the 32-byte rounded length of the disc read). The file's place
decides what a read is, and the header read at offset 0 remembers the layout that the later reads are placed by (a movie is always
opened header first, `thp.c` stage 3):

| Read | Offset, size | Converted |
|---|---|---|
| `MovieHeader` | 0, 0x30 | 11 words from +4 on (version, buffer sizes, `fps` as the bits of an f32, frame count and sizes, the offsets); `"THP\0"` stays a string |
| `MovieCompInfo` | `component_offset`, 0x14 | the u32 count; the 16 kind bytes (0 video, 1 audio, 0xFF unused) stay bytes |
| `MovieVideoInfo` | behind the table, 8 | width, height |
| `MovieAudioInfo` | behind the table, 0xC | channels, frequency, samples |
| a frame | `first_frame_offset` or later, the frame's size | the next-frame and previous-frame sizes and one size per component (`2 + num_components` words); the video and audio components stay as they are |

The components are Aurora's: `THPVideoDecode` and `THPAudioDecode` read them as the big-endian streams they are (the audio record
header's own fields are read byte-wise), so nothing in them is swapped. A read before the header, or one that is none of the file's
parts, is left as read and logged. `PORT_TRACE_DVD=1` prints one `[file]` line per header-type read. A frame whose next-size word exceeds the
header's `max_buffer_size` is counted (`port_thp_bad_frames`) and logged: it would overrun the player's buffer; none of the 1,024 frames of
`fka_opmv.thp` or the first 900 of `fka_trial.thp` does.

Checked in `--selftest` (`port_selftest_thp.c`): the four header reads through the game's loader compared with the disc's big-endian bytes
(every field, the `f32`), six frames' words, the component bytes untouched, and the refusal of a read before the header or of another file.
The player itself runs on the real opening movie (next section of `audio.md`, "THP"): 1,024 frames, 640 x 480, 32,000 Hz stereo ADPCM.

Which movies the game plays: the title scene's opening movie (`Movie/fka_opmv.thp`, table `movie_names` of `thp.c`, one entry) and the
debug movie viewer (scene 10, same table). **`fka_trial.thp` (150 MB, 3,840 frames) is referenced by nothing in the DOL** (the string table
has the one name) and no event script starts a THP movie: the event script player's "movie" scripts (opcode 12 of the mission scripts, ids
`category * 10000 + number`) are its own cut-scenes of dialogue windows, pictures and models, not THP files (`event.h`). The trial
movie is playable for testing: `--movie-file Movie/fka_trial.thp` (or `PORT_MOVIE_FILE`) makes the title open it where it opens the opening
movie (`thp_host.c`, `playability.md`).

## Run commands, screens and soaks

Build as in `boot-bringup.md` (`pcbuild.py configure`, `build yugioh_fk`). `python tools/story_input.py` prints the
`--input-script` that plays story mode into the map scene: a timetable (START, A, A, A at the title; A every 30 frames through
the dialogues; B at the Team Make Up menu; START at the world map's menu; A every 40 frames to the map scene's first window; see
its docstring for the frames). `PORT_TURBO=1` (new, `sdk_vi.c`, `boot-bringup.md`) skips the 30 Hz pacing of the virtual retrace.
The run is the same frame for frame (the game counts retraces, not host time: a paced and an unpaced run of the same script
gave the same scene changes and the same `GXSetArray` count, 72,162 calls over 11,000 frames) but takes 10 to 40 seconds per 10,000
frames instead of five minutes. Screenshots go to a directory outside the repo.

    yugioh_fk.exe --disc <iso> --selftest                       # includes the file checks: 0 failures
    PORT_TURBO=1 PORT_TRACE_DVD=1 yugioh_fk.exe --disc <iso> --frames 8300 --log-every 100 ^
        --input-script <output of tools/story_input.py> ^
        --shot-dir <dir> --shot 860,1100,1350,4050,6400,6750,7000,7200,8000,8300

`PORT_TRACE_DVD=1` shows `[file] "y01.lsc": mission script, 397 multi-byte value(s) converted to host order` and the two map
lines when the hub loads the first mission. The screens (all under `<home>/AppData/Local/Temp/ps/fbkg_run/`, never in
the repo; frame numbers are game frames of the scripted run):

| Frame | Screen | File |
|---|---|---|
| 860 | "WAR CAMPAIGN" | `base/frame_00860.png` |
| 1100 | the quotation card (text from the message table through the converted script) | `story1/frame_01100.png` |
| 1350, 2100, 3000 | the story scene: DOMINO Lab backdrop, portraits, dialogue windows | `story2/frame_01350.png`, `story2/frame_02100.png`, `story3/frame_03000.png` |
| 4050 | the duel disk picture with Joey and the guard; the text is a message change caught mid fade (two texts overlap) | `story2/frame_04050.png` |
| 6400 | the world map with the Marshal's dialogue | `story3/frame_06400.png` |
| 6750 | Team Make Up (card menu, scene 1): 12 unknown-card slots, three monster previews | `story4/frame_06750.png` |
| 7000 | the world map's menu: ASSEMBLE TEAM, CONFIG, SAVE, START BATTLE | `turbo3/frame_07000.png` |
| 7300 | the formation view of Team Make Up (Celtic Guardian, 800 hp, level 1) | `turbo3/frame_07300.png` |
| 7200 | **the map scene (scene 6)**: the Marshal's first-battle window over the (black) stage | `turbo4/frame_07200.png` |
| 8000, 8300 | the stage with the resistance's castle, the minimap, the TIME LIMIT gauge and the command window "Where should the team go?" | `turbo4/frame_08000.png`, `turbo5/frame_08300.png` |
| 8750, 8580 | the cursor moved with the stick (the path line from the castle); "Choose a team." with the base panel JAKHUD | `move1/frame_08750.png`, `exp1/frame_08580.png` |
| 19600 | a base panel (RUTHUM: "a prosperous agricultural village...") | `soak1/frame_19600.png` |

Soaks (every one exits 0 with no crash and no FIFO abort, 0 prims skipped, 0 `GXSetArray` calls without an extent):

* the story path into the map scene and then 20,000 frames of random pad actions in the map scene (`story_input.py --random-soak`:
  525 events, A, B, d-pad, both sticks, L, R, X, Y every 20 to 60 frames; the screens show the command windows, base panels, camera and
  cursor changes);
* scripted cursor moves with the team selection (12,000 and 20,000 frames);
* 150,000 frames idle in the map scene (`end1`: 143,000 frames of map time, 10 minutes unpaced): the TIME LIMIT gauge runs out
  at frame 123,000 and the mission is lost, see the next section; the process working set stays at about 575 MB from frame 50,000 to
  frame 99,000, and `voices N running of 64` (the voice pool) stays at 4 while idle.

## How far story mode gets, and what is next

`NEW GAME -> STORY -> Yugi -> WAR CAMPAIGN -> the first story segment (about 30 messages with fades, sound cues, a movie request and
location icons) -> Team Make Up -> the world map's menu -> START BATTLE -> the map scene of mission 1`: the opening window (a map
interpreter dialogue, opcode 22, read through the converted script), the command windows, cursor and camera control, base panels,
the clock and the time limit, and the minimap. The hub interpreter ran its commands (the first 70 commands of `y01.lsc` hold opcodes
13, 22, 25, 35, 36, 37, 38, 40, 43, 64 and the markers; opcode 12 asks for a movie the port does not play and falls through), and the
map interpreter ran, on converted data and traced with `PORT_TRACE_EVT=1` (`[script]` lines): the mission's opening segment (opcodes
13, 22, 23, 26, 40 and the markers: the camera moves to bases, the Marshal's windows), and, when the TIME LIMIT ran out at about frame
123,000 (idling), the defeat segment: a wait (25), a sound (64), two dialogue windows (22: "Our forces are falling apart! We can't keep
fighting!", screen `idle2/frame_134900.png`), a fade (13), the windows closing (40) and the end of the mission (39). The map scene
then ends (map mode 4), the hub returns (scene 5, command 71) and the world map's menu works again (an A opens Team Make Up; screen
`end1/frame_133500.png`). The other opcodes of the map interpreter (41 to 63, 65: units appear, the conditions) did not run: the idle
map scene never leaves its entry marker until the time runs out.

Next blockers (none needs the scripts again):

1. **The stage's ground is not drawn** (the map scene shows the castle, the cursor and the path line on black). The stage and its
   scenery come from the `Model/LOCALnn.MRG` archives converted at load (the minimap picture of the same stage is right), so this is a
   rendering problem of the 3D pass (lighting, colour, or state the ground model needs), the same family as the known dark or tinted 3D
   models (`model-archives.md`, "Not verified"). Not investigated here.
2. **Sending a team out and the first engagement: solved (2026-10-08, `team-departure-notes.md`).** The team never left because the
   scripted input never closed the base menu (the game's own `map_unit_leave_base` refuses to send a unit out while the base menu is in
   phase 0xA or 0xB; the order itself is accepted), and once it did, the battle stalled because the battle command menu table of
   `battle.c` was a zero placeholder (fixed on the decomp side). `python tools/story_input.py --battle 30000` now plays the first
   team to the enemy castle, through the wolf event, the engagement (mode 9, scene 3 pushed over the map scene), a whole battle, the
   results, and back into the map scene (the three map files reload through the hook): the push, the pop and the re-entry are exercised.
3. **THP movies: done (2026-10-09)**, see "THP movies" above. The first mission's opcode 12 is not a THP movie (an event script).
4. **Saves**: the memory card save writes `GameData` and friends as host structs (little-endian, 64-bit layout): not compatible with the
   console's saves and not stable across layout changes. The card icon files are fine.

## Decomp-side findings (none edited; for decomp workers)

1. `decomp/include/game/map_types.h`, `MissionScript`: `u8 pad128[2]` is read as a u16 by the hub (`hub.c:511-512`:
   `*(u16*)&script->pad128[0]` and `*(u16*)&script->pad128[2]`; the second index is past the array and is `start_cmd`). Both are command
   offsets (entry A and B); the last script of each story has 0xFFF0 and 0. A `u16 entry_a` member in front of `start_cmd` would say so.
   `pad12C[4]` holds `00 00 00 5A` in every script and nothing reads it.
2. No struct types the terrain and world map files: `map_terrain_at` (`map.c`) reads them through `u8*` and an `f32 (*)[91]` cast.
   A `MapTerrainFile { f32 height[91][91]; u8 id[90][90]; u8 pad[24]; }` (0xA120 bytes, pointer-free) and a `MapWorldFile { Vec p[103]; }`
   in `map_types.h` would let `file_convert.c` use them. They were not added here: a header edit means a full decomp rebuild and objdiff
   comparison for a layout that the files fix anyway.
3. `HubScript` (`hub.h`) and `MapScriptCtx` (`map_types.h`) are two views of one object; their `cmd` pointers put `flag` at 0x20 on x64
   (0x1C on the console) in both, so the two views still agree. A raw offset into the context would not (none found).
4. `ScriptCmd` (`map_types.h`) and `HubCmd` (`hub.h`) describe the same record and only `HubCmd` has the `u16` view the interpreters use.
   The opcode table in `script_layout.c` could become the shared description.
5. Opcode 41 reads five bytes of the following record through `CB_066c(0x10)` to `(0x14)` (an `arg.b[]` index past the array): a struct for the
   two-record command would say what the second record is. The interpreter also *writes* `CB_066c(7) = 0xBB` and friends into the loaded script.

## Not verified

* That the converted data is what Dolphin shows: the text, portraits, backgrounds and menu flow look right and the checks above prove the
  layouts against the interpreters' own reads and invariants, but there was no side-by-side with the console.
* Messages whose dialogue window changes style (opcode 22's `b4`, `b5`, `w6`): the windows shown have the right portraits and texts for the
  messages looked at, not for all 107 messages of mission 1.
* Opcodes 41 to 63 and 65 (units appear, battle triggers, the condition opcodes) were not traced in a run: the table is checked against the
  interpreters and the 56 scripts' invariants only. The map interpreter's executed commands were not logged. Opcode 20 is in no script of
  the disc.
* Reading the world map file (nothing in the decompiled code does) and the reload in engagement mode.
* The two-message overlap at frame 4050 is, as far as the screens go, the windows' own fade between two messages; seen once, not compared
  with the console.
* Paced (30 Hz) runs: the story into the map scene was run paced up to frame 6600 before the merge of `main` (the dialogue part) and the
  rest, after the merge, unpaced (`PORT_TURBO=1`), which gives the same game time.
