# TPL textures and the font on 64-bit

Decisions (user, 2026-10-07): structs of a loaded archive are rebuilt in host layout at load from type descriptors,
typed fields are swapped once, texel and palette data stay big-endian for Aurora, no accessors in game code. This note
is the TPL case (`Texture/*.MRG`, the font), written 2026-10-08.

## The problem

`src/game/asset_path.c` reads a TPL (magic `0x0020AF30`) into a buffer and relocates it in place with `fn_8008FDBC`:
`TplPalette` (12 bytes: magic, count, descriptor table), `TplDescriptor` (8: image, clut), `TplImage` (0x24) and
`TplClut` (0xC) hold 32-bit offsets that become 32-bit pointers. On the host the structs are wider (16, 16, 0x28, 0x10:
the pointer slot is 8 bytes) and the file is big-endian, so the relocation cannot run: it fails on the magic, every
`Texture/*.MRG` load was dropped, and `fn_8008FC84` / the font lookup (`text.c:320`) dereferenced garbage.

There are three ways a TPL reaches the registry, and the port handles all three:

| Path | Who | Buffer | Handled by |
|---|---|---|---|
| one TPL asset (`fn_8009005C` -> `fn_8008FF08`, callback `fn_8008FE98`) | every kind except the picture archive | the loader allocates it, the entry owns it | `port_tpl_loaded` |
| the whole PICTURE.MRG (`fn_80090724`, callback `fn_80090654`) | not called by any decompiled function yet (the caller is in a function that has no C) | the caller's buffer, 178 members at a 0x1240 stride | `port_picture_loaded` |
| a table already in memory (`fn_80090AA8`) | `text.c`: the font, `lbl_80148EBC` | the DOL's `.rodata`, absolute GameCube pointers | the exported `fn_80090AA8` |

## The converter

`port/src/tpl_convert.c` (in `port_dat`) is a thin layer over `dat_convert.c`: `dat_open_flat_ex` +
`dat_convert_root(ctx, &T_TplPalette, 0)`, where `T_TplPalette` and the three types behind it are generated from the
`DAT_*` annotations in `include/game/asset_path.h` (`port/docs/dat-generator.md`). Nothing about the TPL layout is
written down by hand. What it adds: `port_tpl_struct_bytes` (an upper bound of the host structs from the header's image
count, 0 for anything that is not a plausible TPL: magic, count 1..4096, descriptor table inside the file) and the checks
after the conversion (root is the first object of the arena, every image and palette has its data inside the file),
then `unpacked = 1` on the converted structs as `fn_8008FDBC` does after relocating.

Two small additions to `dat_convert` (default behaviour unchanged, `archive_test --tpl` still reports 293 palettes,
432 images, 0 bad):

* `base`: a flat file whose pointer slots hold `base + offset` (the font table has absolute addresses; `file` is then the
  bytes that start at address `base`).
* `arena`: the converted structs are bump-allocated from a block the caller owns (16-byte granules, root first) instead
  of a chunk owned by the context, so the structs live exactly as long as the caller wants. A block that is too small is
  detected (`dat_arena_overflowed`) and the result discarded.

Texel and palette bytes are never copied by the converter: `TplImage.data` and `TplClut.data` point into the big-endian
file image, which is what `GXInitTexObj` / `GXInitTlutObj` (Aurora) take.

## The hook (no edit of `asset_path.c`)

`port/src/asset_host.c` compiles the decomp's `asset_path.c` as part of its own unit, the way `dvd_host.c` includes
`dvd_file.c` (`CMakeLists.txt` drops `asset_path.c` from `decomp_game`). Macros redirect two calls that the file makes
or exports:

* `fn_80092740` (queue a file read) becomes `port_asset_queue`, which swaps the completion callback: `fn_8008FE98` ->
  `port_tpl_loaded`, `fn_80090654` -> `port_picture_loaded`, then calls the real queue function. The host callbacks do
  what the originals do with `fn_8008FDBC` replaced by the conversion. The originals stay linked and are never called.
  The relocation function itself cannot be redirected: it is called inside the same unit as its definition, and a macro
  cannot tell the definition from the calls. Keep the two host callbacks in step with `fn_8008FE98` / `fn_80090654` if
  those ever change (they are 8 and 15 lines).
* `fn_80090AA8` (register a table) is renamed `fn_80090AA8_decomp` inside the unit (its one in-unit caller, the picture
  callback, uses that), and the exported `fn_80090AA8` that `text.c` links against converts the font table first.

Where the converted structs live:

* **A TPL asset the loader read for the entry** (`owns_buffer`): one `game_alloc` block = host structs (rounded up to 32
  bytes) + a copy of the file. `entry->palette` is the block, so the game's own `fn_80090790` frees everything with
  `game_free(entry->palette)` (the address is above the arena reservation, which that function checks); the loader's raw
  buffer is freed by the callback. Cost: the texels are copied once per load (the largest TPL is 0xA8F40 bytes; the raw
  buffer exists only until the callback returns). Nothing outside the callback ever sees an unconverted buffer. On a
  failed conversion the entry points at the raw buffer, as in the original, so `fn_80090790` frees it and drops the entry.
* **A TPL in a buffer somebody else owns** (the 178 PICTURE members; they sit at a fixed stride and the host structs do
  not fit between a member's 0x40-byte header and its texels): the structs of all members go into one `malloc` block
  (the "aside" list). A block is freed at the next such conversion when no asset entry points into it any more.
* **The font**: a `malloc` block for the life of the process; the glyph pages stay in the DOL data array.

The font table is the whole run `0x80148EBC..0x80158F40` of the DOL (palette header, descriptors, two image headers and two
256x256 I4 pages, `0x10084` bytes), extracted at build time as bytes by `tools/extract_dol_data.py` (`dol_data.toml` got a
`size` key because `symbols.txt` lists the pieces as separate objects). `asset_host.c` knows the address and the length;
keep them in step with `dol_data.toml`.

## Checks

* `yugioh_fk.exe --selftest` (`port_selftest_tpl.c`, 29 of the 71 checks): the converter on synthetic TPLs in both pointer
  forms (every field, data pointers, texels untouched) and its refusals (arena too small, bad magic, no images, table
  past the file, data outside the file); SYSTEM members 0 and 2 loaded through `fn_8009005C` and compared image by image
  with the raw bytes read from the disc; release and reload; the font pages; PICTURE.MRG through `fn_80090724` (members in
  place, member 0xB1 at 0xD54C0, reload).
* `archive_test --files orig/GYFEA4/files --tpl`: all 293 TPL palettes in the 7 containers convert, 432 images, 6 palettes,
  no data outside its TPL.
* On screen (`--shot`): the fade's "Licensed by Nintendo" line (font, I4 glyphs) and, with `--assume-sound-done`, the
  title scene's logo animation (two texture layers) and the copyright line.

## Diagnostic: `--assume-sound-done`

The title state machine starts its jingle (`fn_800CA714(0x103D)`) and waits for `fn_800CA764(0x103D)`; without a sound
driver the cue never finishes and the scene stays in `TITLE_WAIT_JINGLE`, which draws nothing. `--assume-sound-ready` is
still needed for the scene fade. After the fade (`g_sys.started`), `--assume-sound-done` marks the sound interface inactive
(`lbl_801C1060.active = 0`), which makes the game's own "no sound system" paths report every cue finished. It is a
diagnostic only: scene changes wait for `ready`, which an inactive interface never reports, so use it to look at one scene.

## Not verified / next

* The 3D parts of the title (the three models of `Model/MONSTER.MRG`) still fail in `HSD_ArchiveParse`: HSD archives need
  the `dat_convert` integration (next blocker).
* Textured prims other than the title's and the fade text: the selector icons, card pictures, minimap, event pictures all
  go through the same registry and converter, but only the TPLs of SYSTEM.MRG (members 0, 1, 2 and 5) have been drawn.
* EFB copy textures (`GameTexBuf`, `fn_8009F350`) are bound by the same `fn_8008F8D4` as TPL descriptors, which reads
  `desc->clut` at offset 8. On the host `GameTexBuf` has 4 bytes of padding there that `game_alloc` does not clear, so
  a copy texture can look like it has a palette. Not hit yet (nothing copies the EFB in the title).
* The texel and palette formats Aurora cannot decode, and the CI formats with the `GXLoadTlut` path (C8/C4), have not been
  drawn (one palette image of SYSTEM member 0 is loaded but not shown).
