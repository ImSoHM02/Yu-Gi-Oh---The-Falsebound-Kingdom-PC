# Tool ideas (backlog)

Ideas for tools beyond the port itself, collected on 2026-10-11 for later. Nothing here is scheduled; pick from it when
planning. No dedicated tools for this game were found in a web search on that date (only generic MRG descriptions and
Melee-specific HSD tools).

Every tool follows the repo rules:
- it reads the user's own disc image (or DOL) and writes its output outside the repo;
- extracted content is never committed (like `port/tools/make_test_mod.py`);
- tools that open windows during automated test runs keep them on the second monitor.

Most of the format knowledge already exists, because the port had to convert every file at load and the decomp shows how
the game reads each one.

## Extractors (and the way back in)

| Tool | What it does | What we already have | Effort |
|---|---|---|---|
| Archive unpacker | Splits the `.MRG` archives into their records, named where possible (`042_<monster>.dat`) | `port/src/port_mods_layouts.c`: 60 archive layouts and 1,152 records, checked against the disc by the self test; the text-bank decoder for names (`build/cw/worker_tools/text/monster_names.py`, gitignored) | Small |
| Textures to PNG | Card pictures, UI, minimaps, model textures | Standard GameCube TPL, decoded at load by `port/src/tpl_convert.c` (`port/docs/tpl-textures.md`) | Small |
| Game data to CSV/JSON | Monster stats, cards, arenas, stages | Typed tables in the decomp (`include/game/card.h`, `include/game/scene_def.h`, `docs/game-structs.md`). **Done 2026-10-13 as `yugioh_fk --dump-data <dir>`** (TOML in the data mod format, `port/docs/mods.md` "Stage 2") | Small |
| Text dump (and insert) | Every name, dialogue line and menu string | **Done 2026-10-13:** `--dump-data` writes `text.toml` (all 4,787 messages are plain ASCII) and a mod's `[text]` section replaces messages (the bank is not compressed: glyph codes, no encoder needed) | Small |
| Mission script disassembler and assembler | The 56 mission scripts as readable text, and back | `port/src/script_layout.c`, the per-command layout table checked against all 57,243 commands (`port/tools/check_script_layout.py`); command meanings partly known from `map_script_step`/`hub_script_step`. The 51 event scripts in the DOL are similar | Medium; pairs with mods stage 2. The 51 event scripts have a listing and a checked replacement since 2026-10-14 (`events.txt`, `events.bin`, `port/docs/mods.md`). **Mission scripts, phase 1 done 2026-10-15 as `fk_script`** (`port/toolkit/script/`, `port/toolkit/SCRIPTS.md`, branch `tk-script` of the toolkit repository): dump, build, check, round trip (all 56 byte-identical), names and message texts from the disc, labels, a validator (control flow of the hub and the map interpreter, call depth). Phase 2 is the toolkit's Scripts tab. Left: the 51 event scripts in the same tool (their own `events.txt` format), a graph view of a mission's blocks, a diff of two scripts |
| Sound and music to WAV | Sound effects, voices, streamed music | The decompiled sound driver (`src/sound/`), the ADPCM decoder and mixer `port/src/snd_mix.cpp` (`port/docs/audio.md`, `sound-host.md`) | Medium |
| Model exporter | Monsters and arenas to glTF/OBJ for Blender | **Stage 1 done 2026-10-15 as `fk_modelview --export-all`, now the Model Viewer tab of the Falsebound Kingdom Toolkit `fk_toolkit`** (`port/toolkit/README.md`, its own repository): all 187 monsters, 24 event scenes and 390 scenery pieces to glTF 2.0 with textures, skeleton, skin weights and baked animation clips; checked against the game's own renderer. Stage 2: morph targets, arenas as whole scenes, camera and light animations | Medium to large |
| Model importer | Blender to game: needed for truly new monsters | **Stage 1 done 2026-10-15** (`port/toolkit/IMPORT.md`): `fk_toolkit --import` (and its Import tab since 2026-10-15) puts a glTF mesh on a donor monster's skeleton and animations (skinned and rigid donors, new textures), the Patch tab and `fk_isotool` write a patched copy of the disc, a PC mod folder and shareable `.fkp` patches; checked on PC and in Dolphin. Stage 2: new skeletons and animations, scenery, new monster ids | Large (the hard one) |
| Movies | THP | ffmpeg already decodes THP | Nothing to build |

Suggested order: unpacker, PNG textures, data tables and text dump as one small task; the script tools with mods stage 2;
the model exporter; the importer last, with the new-monsters work.

## Modding tools

- **Monster editor.**
  - Edits stats, special attacks, traits, the card number (which picture and model a monster uses) and growth.
  - Writes the result as a mod.
  - Builds on the data tables, mods stage 2, and stage 3 (new monsters, `docs/new-monsters.md`).
- **Mission and map editor.** A visual editor for a map's castles, routes, enemy armies and events, built on the script
  tools and the terrain and world-map layouts (`port/docs/file-conversion.md`).
- **Mod checker and packager.**
  - Checks a mod folder before release, using the same rules as the loader (`port/src/port_mods.c`).
  - Runs every model and texture record through `dat_convert`/`tpl_convert`, so errors show up there and not as an
    in-game load failure. This is the open stage 2 point in `port/docs/mods.md`.
  - Packs the mod as one zip.
- **HD texture packs.**
  - The port loads replacement PNGs by texture hash at load time, like Dolphin's texture packs, so upscaled or redrawn
    textures need no archive edits.
  - It is a port feature; the hook is next to the TPL conversion in `port/src/asset_host.c`.
  - Likely the most popular feature with players.

## Player tools

- **Save editor.** PC saves are a port-native format (`port/docs/playability.md`). The user's save and RAM research sheet
  (see the `save-research-sheet` memory) maps much of `GameData`.
- **Randomizer.** Shuffles monster stats, starting teams and enemy armies. Mostly data tables plus mission scripts.
- **Game encyclopedia.** A generated website or document of every monster, card, special attack, mission and map, built
  from the game's own data, so it is complete and exact.

## The Falsebound Kingdom Toolkit (`fk_toolkit`)

A GUI all-in-one tool (user request 2026-10-15), its own repository at `port/toolkit` (`port/toolkit/README.md`). Double-click it, open
the disc image (checked: `GYFEA4`, retail `main.dol`; background loading, recent images, the last one reopened), and use the tabs:

- **Model Viewer** (the former `fk_modelview`): every model archive and texture file, HSD drawing, animation sets, glTF/PNG exports as
  background jobs with progress and cancel.
- **Import**: glTF/glb onto a donor monster (searchable list), options, the importer's messages and refusals in the tab, original/imported
  preview, Save .dat, Add to patch, Show in Model Viewer.
- **Patch** (fk_isotool built in, both on `isotool/fk_iso.c`): the disc's file table, a pending list (imports, files or records replaced by
  hand; reorder, remove), patched ISO (never the source, free-space check, `.partial` then rename), PC-port mod folder (shown disabled, "Not available yet", user decision 2026-10-15), `.fkp` patch files,
  applying `.fkp` to the list or straight to an output, verify.

The tab framework (`port/toolkit/tk_tab.h`: a tab is one `*_tab.cpp` file and one `TK_REGISTER_TAB` line; context for the disc,
settings, log, background jobs, file dialogs and the pending list) is meant for the tools above that are not done yet. In progress: a
**Scripts** tab (mission-script disassembler and assembler, `port/toolkit/script/`). Candidates: Sound and music to WAV, a text and data
editor (the `--dump-data` TOML and text mods with a table view), a randomizer, an effect gallery (needs the game's runtime), HD texture
packs. Every tab is driven by the `--test-ui` hooks and `TK_TEST_PICK_<ID>` dialog answers (no clicks, no native dialog in tests).

## In-game developer tools (Developer tab)

- **Model and animation viewer.**
  - **Stage 1 done 2026-10-15 as a separate program, `fk_modelview`, since then the Model Viewer tab of the Falsebound Kingdom Toolkit** (`port/toolkit/README.md`, its own repository): browses every monster (by id and name), event scene,
    arena and stage piece and texture file, draws them with the game's HSD library, plays their animation sets and exports glTF and PNG.
  - It settled the four unused God display models: 0xB1..0xB3 are appearance cut-scene animations of Obelisk, Slifer and Ra, 0xB7 is Ra's golden sphere
    opening (`docs/game-engine.md` 4.2).
  - Stage 2 (not done): morph targets, material and texture animations, camera and light animations in glTF; arenas and stages placed as whole scenes with
    the game's `ModelPlacement` lists; one index file for a batch export of everything; wireframe and normals views; per-scene lighting presets; naming the
    animation sets; new skeletons for new monsters (the importer onto a donor skeleton is done). The viewer inside `yugioh_fk.exe` (a Developer-tab panel) is still open.
- **Effect gallery panel.** The `PORT_FX_GALLERY` tool (`port/src/port_fx_gallery.c`, `port/docs/effects.md`) as a menu
  panel: pick any of the 233 effects and play it.
- **Debug panels.** A free camera, a warp to any mission, spawning monsters, a unit inspector, and stepping through a
  mission script live.
- **Input recording and replay.**
  - Records real play into the format of `--input-script` (`port/docs/input.md`).
  - Gives repeatable bug reports, regression tests and tool-assisted runs.

## Decomp and port verification

- **Console-against-PC state comparison.**
  - Runs the same input in Dolphin and on PC and compares game memory (battle state, unit stats) frame by frame.
  - It is the strongest check that non-matching C behaves like the original, stronger than `tools/equiv_check.py`.
  - Blocked until Dolphin can be kept on the second monitor (the second-monitor rule for test runs).
- **Screenshot regression tests.** Fixed-seed frames (`PORT_SEED`, paced 30 Hz) compared automatically on every port
  change. Every port review so far did this by hand.

## Where to start (suggestion of 2026-10-11)

For value per cost:

1. **The model viewer.** Stage 1 done 2026-10-15 (`port/toolkit/README.md`, its own repository); it also built the model knowledge the exporter needs.
2. **HD texture packs.** Players notice them most.
3. **The mod checker.** Mods are already live.

Once Dolphin is cleared for monitor 2, the state comparison is the most valuable for the decomp.
