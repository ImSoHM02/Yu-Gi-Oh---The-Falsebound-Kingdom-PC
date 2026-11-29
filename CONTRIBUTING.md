# Contributing to the PC port

## Goal

A native PC port of Yu-Gi-Oh! The Falsebound Kingdom (GameCube, USA, `GYFEA4`), built on the decompilation of the game (the
`decomp/` submodule) with Aurora (a GameCube SDK reimplementation). Static recompilation is out of scope: the REL effect modules are
decompiled and matched on the decomp side like the rest of the game, not translated, recompiled or emulated. Dolphin is the
reference emulator.

Feature targets: a native renderer (no emulated GPU), higher resolution, widescreen with HUD anchoring, uncapped frame rates with the
original fixed-rate game logic, mouse and keyboard, mod support (including adding new monsters without replacing existing ones), and an
in-game settings menu.

## How the two repositories fit together

- The decomp repository owns the game's code: `src/`, `include/`, its build (`configure.py`) and its docs, including the matching rules
  and the seven PC port rules that govern decomp sources (`decomp/docs/contributing.md`). Nothing there depends on this repository.
- This repository consumes the decomp through the `decomp/` submodule, pinned to a commit. Moving the pin is an ordinary commit here
  (`git -C decomp fetch && git -C decomp checkout <commit>`, then commit `decomp`), made when the port has been built and checked
  against that commit.
- Prefer hooks and wrappers here over edits to decomp sources. A port-only change that has to live in a decomp source is made in the
  decomp repository: small, guarded (`#ifdef TARGET_PC`), and keeping the console build matching (`main.dol: OK`).
- How the game works (engine, systems, data, file formats) is documented in `decomp/docs/game-engine.md`; knowledge that only
  concerns the PC port stays in this repository's `docs/`.

## Getting started

You need your own copy of the USA disc. `README.md` has the build ("Building": `tools/pcbuild.py configure`, then `build`) and
the check every change must pass: `yugioh_fk --selftest --windowed --mute --card-dir <scratch dir> --disc <image>` reports
0 failures. `docs/testing.md` describes the other test runs; `tools/content_scan.py` checks a release folder for game data
(`docs/dol-data.md`, "Content scan").

## Port design decisions

- 64-bit build, with load-time struct rebuilds from type descriptors (the `DAT_*` annotations of the decomp headers,
  `tools/gen_dat_types.py`).
- Typed byte-swap at load; GPU data (textures, display lists, vertex arrays) and keyframe streams stay big-endian; no accessors in game
  code.
- Mission scripts and map files are converted at load with a per-opcode layout table.
- The original fixed-rate game logic is kept: rendering is interpolated, tick rates are never changed.
- New input and UI are new layers that call the game's own functions; controller input is not faked.
- PC saves are PC-native (no GameCube save compatibility).
- New monsters use 16-bit ids on PC (a cap of 10,000 ids, 9,809 new monsters): the "no monster" marker is `0xFFFF` on PC, and `0xFF`
  and three ids whose text formulas collide are reserved (`decomp/docs/new-monsters.md` section 12). The GameCube build keeps the
  original 8-bit ids and stays byte-identical (type names that are `u8` there, or `TARGET_PC` blocks).
- PC saves are version 3 since the larger monster list (37 blocks; a key table maps each new id to its mod's monster). Older PC saves
  are converted at start, with a backup of the original; builds from before that cannot load a version 3 save.
- Mods are data only: effect modules (code) are never loaded from a mod; a mod picks and reskins existing effects instead. Until an
  effect module has C on the decomp side, the effect loader reports it finished at once.
- Releases carry no game content: every table, the text bank, the font and the event scripts are decoded from the user's disc at
  start, with no built-in fallback.

## Repository rules

- Never commit game assets, disc images, extracted content, or original assembly or binaries. Users supply their own disc.
- The toolkit is its own repository (linked from `README.md`), checked out at `toolkit/` when present (ignored here); the build adds it.
- Port-layer changes are reviewed by the maintainer before merge.
