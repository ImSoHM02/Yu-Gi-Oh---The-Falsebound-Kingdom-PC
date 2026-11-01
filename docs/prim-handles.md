# The prim buffer on 64-bit: 32-bit handles

Decision (user, 2026-10-07): keep the prim buffer of `decomp/src/game/gxstate.c` byte-identical to the console and make
every pointer slot in it a 32-bit handle, under `#ifdef TARGET_PC`. This note is the design; the code carries the
tag `/* PC: 32-bit handle, see docs/prim-handles.md */` at every guarded site (`grep -n "32-bit handle"`).

## Why

The 2D layer builds "prims" (header plus a data area that grows with the vertex count) on the stack, copies
them into a bump buffer (`gfx_submit_at`, 0xC0000 bytes at `game_arena_base`) and links them into an ordering table
of 4096 eight-byte buckets that follows the buffer. About 150 references outside `gxstate.c` build prims with
hard-coded sizes (`tag = 0x48`, 0x30, 0x58, 0x70, 0x78, 0x90...) and field offsets, and `gxstate.c` itself finds
the blend block, the texture block and the extra texture layers by arithmetic on the byte stream
(`data + count * 12 + colours * 4 + uvs * 8 [+ 4]`). With 8-byte host pointers in the records every one of
those numbers moves. Keeping the records at their console size keeps every constant of the matched code valid.

## The handles

| Slot | Console | Host (`TARGET_PC`) |
|---|---|---|
| `GfxPrim.next`, `GfxBucket.next` | `GfxPrim*` at +4 | `GfxLink` = `u32` at +4: byte offset from `game_arena_base` plus `GFX_LINK_BIAS` (8). `0` = `GFX_LINK_NULL` (so `q.hdr.next = NULL` in the other 20 sites still means NULL), `0xFFFFFFFF` = `GFX_LINK_END` (the `(GfxPrim*)-1` that ends a table walk). The bias keeps offset 0, the first prim of the buffer, distinct from NULL. |
| `GfxPrimTex.tex` (stream slot written by `prim_set_tex`, `prim_set_tex_keep_mode`) | `GameTexBuf*` at +4 of the texture block | `GfxTexRef` = `u32`: 1-based index into a table of 256 host pointers. `0` = none. |
| `GfxRectLayer.tex` (extra texture layers) | `GameTexBuf*` at +0 | `GfxTexRef`, same table |
| `GfxCmd` (type 8 and 9 records: `fn(arg)`) | 0x18 bytes, 4-byte `fn` and `arg` | **0x20 bytes**, host `fn` and `uintptr_t arg` (the argument is a pointer for `model_draw_queued_cb`, so it cannot be a handle) |

Everything else in the records is already pointer-free (`GfxPrim` stays 0x10 bytes: bit-field word, link, `u64`
`vtx_prog`; `GfxBucket` 8; `GfxPrimTex` 8; `GfxRectLayer` 0x18; `GfxQuadPrim` 0x40; `GfxRectPrim` 0x30). Typed structs
that embed these (`FeatherPrim`, `BarPrim`, `GfxQuad4Prim`, `HudQuad*Prim`, `DrawQuadLayered`...) keep their console
size because the embedded types do. `src/port_layout_check.c` re-enables the size asserts for exactly these
records at compile time (the prelude switches the decomp's own asserts off on 64-bit).

Why offsets for links: every prim that is ever linked lies in the 0xC0000-byte buffer or is a bucket of the table
after it (`gfx_group_end` links the list header that `gfx_group_begin` reserved in the buffer; `gfx_submit_at` links the
copy it just made). `gfx_link_encode` panics (`OSPanic`) for anything outside a 4 GB window of the arena.

Why a per-frame table for textures: texture objects are host-layout structures that the port will create at load
(TPL conversion) and do not have to live in the arena. A handle is valid from the moment a slot is filled to the
flush that draws the prim. `gfx_begin_frame(1)` (start of the 3D pass) rewinds the buffer and the table: queued prims
are flushed at the end of the same 3D pass (`gfx_end_frame(1)`), the HUD pass draws its prims at once from the stack.
Pointers are interned (a texture used twice takes one entry), so the table also stays small in the passes that never
rewind (pause and disc error screens). 256 entries; overflow panics. The EFB copy textures (`g_efb_tex_slots`) and
`TplDescriptor` pointers go through the same table.

## Guarded sites

`decomp/include/game/gxstate.h`: `GfxLink`, `GfxTexRef`, `GFX_LINK_*`; `GfxPrim.next`; `GfxPrimTex.tex`;
`GfxRectLayer.tex`; `GfxBucket.next`; prototypes of the helpers.

`decomp/src/game/gxstate.c`:

| Function | Change |
|---|---|
| `prim_set_tex`, `prim_set_tex_keep_mode` | store `gfx_tex_ref(tex)` as a `u32` in the slot |
| `gfx_group_end_at` | list header: link through `u32` bucket slots, `gfx_link_encode(prim)` |
| `gfx_submit_at` | same for the copied prim; for type 8/9 copy `sizeof(GfxCmd)` and store that size in the copy's tag (the list walk of `gfx_replay_node` steps by the stored tag) |
| `gfx_draw_prim` | texture slots read with `gfx_tex_deref`; an unresolved handle skips the prim (log) instead of dereferencing NULL |
| `gfx_replay_ot` | table walk on handles, ends at `GFX_LINK_END` |
| `gfx_ot_init` | builds the table with `gfx_link_encode(b - 8)` and `GFX_LINK_END` |
| `gfx_begin_frame` | `gfx_tex_table_reset()` when it rebuilds buffer and table |
| end of file | `gfx_link_encode/decode`, `gfx_tex_ref/deref/table_reset`, `gfx_tex_missing` |

The `#else` branches are the existing code unchanged; stripping the `TARGET_PC` branches from both files gives the
committed text byte for byte (checked), and the decomp build matches as before (per-function `fuzzy_match_percent` of
all 2813 functions identical before and after, `main.dol: OK`).

Not guarded, on purpose: the `cursor + 0x18 > end` pre-checks in the four command builders (the real check with
the real size is in `gfx_submit_at`). The `hdr.next = NULL` stores in the other units are guarded too, see the audit
below.

## Int-conversion audit (2026-10-08)

Until now `CMakeLists.txt` built seven units with `-Wno-int-conversion` (clang's default error for a pointer
stored into an integer), which would also have hidden a real pointer truncation. The flag is gone. To list what it hid,
the seven units were compiled with the diagnostic on (`-Wno-everything -Wint-conversion`, `-fsyntax-only`, the build's
other flags) before the edits: 29 sites, all of them in a prim link or texture slot.

| Unit | Sites | What is stored | Class | Fix |
|---|---|---|---|---|
| `gxstate.c` | 9 (`w.q.hdr.next` and `q.hdr.next` in the three rectangle builders, four `cmd.hdr.next`, `empty->next` in `gfx_group_end_at`, `p->next` in `gfx_group_begin_at`) | `NULL` into a `GfxLink` | harmless (0 is `GFX_LINK_NULL`) | guarded `= GFX_LINK_NULL` |
| `battle.c` | 6 (`prim.hdr.next`) | `NULL` | harmless | same |
| `model.c` | 2 | `NULL` | harmless | same |
| `unit_8009C110.c` | 4 | `NULL` | harmless | same |
| `ui.c` | 3 | `NULL` | harmless | same |
| `card_menu.c` | 4 | `NULL` | harmless | same |
| `title.c:1331` | 1 | `q.layer.tex = (GameTexBuf*) tex2;`, a `TplDescriptor*` into the 32-bit layer slot | **bug**: stored the truncated pointer, which `gfx_tex_deref` did not know, so the layered title prims were skipped with a log line | guarded `q.layer.tex = gfx_tex_ref(tex2);` |

So there was exactly one pointer store, the one already known, and 28 NULL stores. Every site now has the form

```c
#ifdef TARGET_PC
    q.hdr.next = GFX_LINK_NULL; /* PC: 32-bit handle, see docs/prim-handles.md */
#else
    q.hdr.next = NULL;
#endif
```

(the `#else` line is the old line, byte for byte; every edit is a pure insertion, the diff has no deleted lines, and
stripping the `TARGET_PC` branches gives the previous text). With that no unit needs `-Wno-int-conversion`: clang's
default error is active for all of `decomp/src/game`, so a new prim builder that stores a pointer or `NULL` into a handle slot
fails to compile on the PC until it gets the same guard (the decomp build is unaffected). The REL effect sources under
`decomp/src/effect/` (`z310.c`, `b119.c`) have the same `q.hdr.next = NULL` stores; they are not part of the PC build yet and
need the guard when module code is pulled in. Other typed texture fields that look similar (`HudTrail.tex`,
`HudSparks.tex`, `HudBillboards.tex` in `decomp/include/game/hud_fx.h`) are ordinary game structs with host pointers, not slots
of the prim byte stream; the prim gets `gfx_tex_ref()` of them in `prim_set_tex_keep_mode` / `prim_set_tex`.

Also noted: `DrawQuad`, `DrawRect` and `DrawQuadLayered` split `vtx_prog` into two `u32` halves (`vtx_prog_hi`, `vtx_prog_lo`) in
big-endian order. Only type 7 (rectangle) prims are built that way and `gfx_draw_prim` does not read `vtx_prog` for
them, so nothing depends on it, but a non-rectangle prim built with the halves would get them swapped on a
little-endian host.

## Checks

* Decomp: `rm -f build/GYFEA4/ok; python decomp/configure.py && ninja -j4` prints `main.dol: OK`; per-function
  `fuzzy_match_percent` identical to the snapshot before the change; `decomp/tools/equiv_check.py --no-detail` keeps exactly
  the five known WARNs.
* Port, compile time: `src/port_layout_check.c` (sizes and offsets of the records above).
* Port, run time: `yugioh_fk.exe --selftest` (21 further checks: handle round trips, texture refs, the texture block
  filled by the game's own `prim_set_tex_keep_mode` / `prim_set_tex`, three rectangles and a command queued through
  `gfx_submit` / `gfx_queue_color_update` and a table walk in the order of `gfx_replay_ot`, buffer advance of 0x30 and
  `sizeof(GfxCmd)`).
* Port, on screen: `--debug-prims` (below).

## `--debug-prims`

A bring-up diagnostic in `src/port_debug_prims.c`. In the HUD pass, after the scene's 2D drawing and before the
fade overlay, it draws four untextured rectangles through the game's own functions: a red and a half transparent
green one drawn at once with `gfx_draw_prim` (blend mode 0), and a yellow one (priority 10) and a blue one (priority 5)
queued with `gfx_submit`, plus a type-9 command, then the pass walks the ordering table. Expected picture: the red
and green rectangles are hidden while the title's fade-in overlay is black, appear as it fades, and show the green
blend over red; the blue rectangle is on top of the yellow one (the walk draws the highest bucket first). The colours
look doubled because the game's TEV stage 0 doubles colour and alpha (0x80 is neutral), which is the console's
behaviour. Screenshots of a run:

```
yugioh_fk.exe --disc <image> --skip-text --debug-prims --frames 200 --shot-dir <dir> --shot 40,120,195
```
