# Tool ideas (backlog)

Ideas for tools beyond the port itself, collected on 2026-10-11 for later. Nothing here is scheduled; pick from it when
planning. No dedicated tools for this game were found in a web search on that date (only generic MRG descriptions and
Melee-specific HSD tools).

Every tool follows the repo rules:
- it reads the user's own disc image (or DOL) and writes its output outside the repo;
- extracted content is never committed (like `port/tools/make_test_mod.py`);
- tools that open windows follow the second-monitor rule in `CLAUDE.md`.

Most of the format knowledge already exists, because the port had to convert every file at load and the decomp shows how
the game reads each one.

## Extractors (and the way back in)

| Tool | What it does | What we already have | Effort |
|---|---|---|---|
| Archive unpacker | Splits the `.MRG` archives into their records, named where possible (`042_<monster>.dat`) | `port/src/port_mods_layouts.c`: 60 archive layouts and 1,152 records, checked against the disc by the self test; the text-bank decoder for names (`build/cw/worker_tools/text/monster_names.py`, gitignored) | Small |
| Textures to PNG | Card pictures, UI, minimaps, model textures | Standard GameCube TPL, decoded at load by `port/src/tpl_convert.c` (`port/docs/tpl-textures.md`) | Small |
| Game data to CSV/JSON | Monster stats, cards, arenas, stages | Typed tables in the decomp (`include/game/card.h`, `include/game/scene_def.h`, `docs/game-structs.md`). **Done 2026-10-13 as `yugioh_fk --dump-data <dir>`** (TOML in the data mod format, `port/docs/mods.md` "Stage 2") | Small |
| Text dump (and insert) | Every name, dialogue line and menu string | **Done 2026-10-13:** `--dump-data` writes `text.toml` (all 4,787 messages are plain ASCII) and a mod's `[text]` section replaces messages (the bank is not compressed: glyph codes, no encoder needed) | Small |
| Mission script disassembler and assembler | The 56 mission scripts as readable text, and back | `port/src/script_layout.c`, the per-command layout table checked against all 57,243 commands (`port/tools/check_script_layout.py`); command meanings partly known from `fn_8002066C`/`fn_8002E738`. The 51 event scripts in the DOL are similar | Medium; pairs with mods stage 2. The 51 event scripts have a listing and a checked replacement since 2026-10-14 (`events.txt`, `events.bin`, `port/docs/mods.md`); the mission scripts have not |
| Sound and music to WAV | Sound effects, voices, streamed music | The decompiled sound driver (`src/sound/`), the ADPCM decoder and mixer `port/src/snd_mix.cpp` (`port/docs/audio.md`, `sound-host.md`) | Medium |
| Model exporter | Monsters and arenas to glTF/OBJ for Blender | HSD archives (the HAL sysdolphin library, as in Melee), converted at load by `port/src/dat_convert.c` (`port/docs/model-archives.md`); meshes, textures and skeletons are straightforward, animations more work | Medium to large |
| Model importer | Blender to game: needed for truly new monsters | Melee community tools (HSDRawViewer) may help, but this game uses another revision of the library; see `docs/new-monsters.md` | Large (the hard one) |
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

## In-game developer tools (Developer tab)

- **Model and animation viewer.**
  - Browses every monster, arena and animation.
  - Would also settle the four unused God display models 0xB1..0xB3 and 0xB7: `docs/new-monsters.md` says seeing them
    needs a model viewer.
  - Builds the model knowledge the exporter needs.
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
  - Blocked until Dolphin can be kept on the second monitor (the Dolphin rule in `CLAUDE.md`).
- **Screenshot regression tests.** Fixed-seed frames (`PORT_SEED`, paced 30 Hz) compared automatically on every port
  change. Every port review so far did this by hand.

## Where to start (suggestion of 2026-10-11)

For value per cost:

1. **The model viewer.** It also builds the model knowledge the exporter needs.
2. **HD texture packs.** Players notice them most.
3. **The mod checker.** Mods are already live.

Once Dolphin is cleared for monitor 2, the state comparison is the most valuable for the decomp.
