# TPL textures and the font on 64-bit

Decisions (user, 2026-10-07): structs of a loaded archive are rebuilt in host layout at load from type descriptors,
typed fields are swapped once, texel and palette data stay big-endian for Aurora, no accessors in game code. This note
is the TPL case (`Texture/*.MRG`, the font), written 2026-10-08.

## The problem

`decomp/src/game/asset_path.c` reads a TPL (magic `0x0020AF30`) into a buffer and relocates it in place with `tpl_unpack`:
`TplPalette` (12 bytes: magic, count, descriptor table), `TplDescriptor` (8: image, clut), `TplImage` (0x24) and
`TplClut` (0xC) hold 32-bit offsets that become 32-bit pointers. On the host the structs are wider (16, 16, 0x28, 0x10:
the pointer slot is 8 bytes) and the file is big-endian, so the relocation cannot run: it fails on the magic, every
`Texture/*.MRG` load was dropped, and `asset_get_image` / the font lookup (`text.c:320`) dereferenced garbage.

There are three ways a TPL reaches the registry, and the port handles all three:

| Path | Who | Buffer | Handled by |
|---|---|---|---|
| one TPL asset (`asset_load` -> `asset_load_file`, callback `asset_on_loaded`) | every kind except the picture archive | the loader allocates it, the entry owns it | `port_tpl_loaded` |
| the whole PICTURE.MRG (`asset_load_picture_archive`, callback `asset_on_picture_archive_loaded`) | `cmenu_enter` (card menu) | the caller's buffer, 178 members at a 0x1240 stride | `port_picture_loaded` |
| a table already in memory (`asset_register`) | `text.c`: the font, `font_image` | the DOL's `.rodata`, absolute GameCube pointers | the exported `asset_register` |

## The converter

`src/tpl_convert.c` (in `port_dat`) is a thin layer over `dat_convert.c`: `dat_open_flat_ex` +
`dat_convert_root(ctx, &T_TplPalette, 0)`, where `T_TplPalette` and the three types behind it are generated from the
`DAT_*` annotations in `decomp/include/game/asset_path.h` (`docs/dat-generator.md`). Nothing about the TPL layout is
written down by hand. What it adds: `port_tpl_struct_bytes` (an upper bound of the host structs from the header's image
count, 0 for anything that is not a plausible TPL: magic, count 1..4096, descriptor table inside the file) and the checks
after the conversion (root is the first object of the arena, every image and palette has its data inside the file),
then `unpacked = 1` on the converted structs as `tpl_unpack` does after relocating.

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

`src/asset_host.c` compiles the decomp's `asset_path.c` as part of its own unit, the way `dvd_host.c` includes
`dvd_file.c` (`CMakeLists.txt` drops `asset_path.c` from `decomp_game`). Macros redirect two calls that the file makes
or exports:

* `dvd_request_queue` (queue a file read) becomes `port_asset_queue`, which swaps the completion callback: `asset_on_loaded` ->
  `port_tpl_loaded`, `asset_on_picture_archive_loaded` -> `port_picture_loaded`, then calls the real queue function. The host callbacks do
  what the originals do with `tpl_unpack` replaced by the conversion. The originals stay linked and are never called.
  The relocation function itself cannot be redirected: it is called inside the same unit as its definition, and a macro
  cannot tell the definition from the calls. Keep the two host callbacks in step with `asset_on_loaded` / `asset_on_picture_archive_loaded` if
  those ever change (they are 8 and 15 lines).
* `asset_register` (register a table) is renamed `asset_register_decomp` inside the unit (its one in-unit caller, the picture
  callback, uses that), and the exported `asset_register` that `text.c` links against converts the font table first.

Where the converted structs live:

* **A TPL asset the loader read for the entry** (`owns_buffer`): one `game_alloc` block = host structs (rounded up to 32
  bytes) + a copy of the file. `entry->palette` is the block, so the game's own `asset_free` frees everything with
  `game_free(entry->palette)` (the address is above the arena reservation, which that function checks); the loader's raw
  buffer is freed by the callback. Cost: the texels are copied once per load (the largest TPL is 0xA8F40 bytes; the raw
  buffer exists only until the callback returns). Nothing outside the callback ever sees an unconverted buffer. On a
  failed conversion the entry points at the raw buffer, as in the original, so `asset_free` frees it and drops the entry.
* **A TPL in a buffer somebody else owns** (the 178 PICTURE members; they sit at a fixed stride and the host structs do
  not fit between a member's 0x40-byte header and its texels): the structs of all members go into one `malloc` block
  (the "aside" list). A block is freed at the next such conversion when no asset entry points into it any more.
* **The font**: a `malloc` block for the life of the process; the glyph pages stay in a `malloc` copy of the disc's font bytes.

The font table is the whole run `0x80148EBC..0x80158F40` of the DOL (palette header, descriptors, two image headers and two
256x256 I4 pages, `0x10084` bytes). Until 2026-10-29 it was extracted at build time by `tools/extract_dol_data.py`; since then it is read
from the disc image's `main.dol` at start (`port_doldata_font`, `dol-data.md`). `asset_host.c` and `port_dol_data.c` know the address and
the length.

## Checks

* `yugioh_fk.exe --selftest` (`port_selftest_tpl.c`, 29 of the 71 checks): the converter on synthetic TPLs in both pointer
  forms (every field, data pointers, texels untouched) and its refusals (arena too small, bad magic, no images, table
  past the file, data outside the file); SYSTEM members 0 and 2 loaded through `asset_load` and compared image by image
  with the raw bytes read from the disc; release and reload; the font pages; PICTURE.MRG through `asset_load_picture_archive` (members in
  place, member 0xB1 at 0xD54C0, reload).
* `archive_test --files decomp/orig/GYFEA4/files --tpl`: all 293 TPL palettes in the 7 containers convert, 432 images, 6 palettes,
  no data outside its TPL.
* On screen (`--shot`): the fade's "Licensed by Nintendo" line (font, I4 glyphs) and the title scene's logo animation
  (two texture layers) and the copyright line (the title used to need the diagnostic flags `--assume-sound-ready` and
  `--assume-sound-done`; the silent host audio, `sound-host.md`, made them unnecessary and they were removed).

## Not verified / next

* The 3D parts of the title (the three models of `Model/MONSTER.MRG`) still fail in `HSD_ArchiveParse`: HSD archives need
  the `dat_convert` integration (next blocker).
* Textured prims other than the title's and the fade text: the selector icons, card pictures, minimap, event pictures all
  go through the same registry and converter, but only the TPLs of SYSTEM.MRG (members 0, 1, 2 and 5) have been drawn.
* EFB copy textures (`GameTexBuf`, `tex_buf_alloc`) are bound by the same `asset_bind_texture` as TPL descriptors, which reads
  `desc->clut` at offset 8. On the host `GameTexBuf` has 4 bytes of padding there that `game_alloc` does not clear, so
  a copy texture can look like it has a palette. Not hit yet (nothing copies the EFB in the title).
* The texel and palette formats Aurora cannot decode, and the CI formats with the `GXLoadTlut` path (C8/C4), have not been
  drawn (one palette image of SYSTEM member 0 is loaded but not shown).
