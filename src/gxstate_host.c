/*
 * src/game/gxstate.c with one stack record padded (no edit of the decomp file).
 *
 * fn_8009FCE8 (the full-screen fade quad) builds a textured rectangle prim in a local `GfxQuadPrim q` (0x40 bytes)
 * and then binds the EFB copy texture with fn_8009F69C: the texture block (GfxPrimTex, 8 bytes: blend, two nibbles,
 * the texture handle) lies at q + 0x3C, so the prim as a whole is 0x44 bytes long (tag 0x48), 4 to 8 bytes more than
 * the local. The console's stack frame has slack behind the local (frames are 8-byte aligned and the original
 * source may have had a bigger record), so the overrun was harmless there; fn_8009FB84, the other user of the same
 * prim, declares `struct { GfxQuadPrim q; u8 tail[0x10]; }` for the same reason. With /GS the cookie sits right
 * behind the array and the overrun fail-fasts the process every time the fade quad is drawn (found by the model
 * archive work: pressing A on the hero select screen; crash_handler.c names the function now).
 *
 * The record is padded for this unit only: GfxQuadPrim is renamed to a struct with the same members followed by 0x10
 * spare bytes, so every local `GfxQuadPrim` of gxstate.c has room for the whole prim. Nothing else in the file
 * changes and the matched build never sees this unit.
 */
#include <stddef.h>

#include <game/gxstate.h>

typedef struct PortQuadPrim {
    GfxPrim hdr;
    GXColor color;
    GfxUV uv0;
    GfxPos p0;
    GfxUV uv1;
    GfxPos p1;
    u8 spare[0x10]; /* the texture block and the 8-byte alignment of the prim copy */
} PortQuadPrim;

_Static_assert(offsetof(PortQuadPrim, hdr) == offsetof(GfxQuadPrim, hdr) && offsetof(PortQuadPrim, color) == offsetof(GfxQuadPrim, color) &&
                   offsetof(PortQuadPrim, uv0) == offsetof(GfxQuadPrim, uv0) && offsetof(PortQuadPrim, p0) == offsetof(GfxQuadPrim, p0) &&
                   offsetof(PortQuadPrim, uv1) == offsetof(GfxQuadPrim, uv1) && offsetof(PortQuadPrim, p1) == offsetof(GfxQuadPrim, p1) &&
                   offsetof(PortQuadPrim, spare) == offsetof(GfxQuadPrim, p1) + sizeof(GfxPos) && sizeof(PortQuadPrim) >= 0x48,
               "PortQuadPrim must be GfxQuadPrim plus spare bytes, at least the 0x48 bytes the prim tag says");

#define GfxQuadPrim PortQuadPrim
#include "../../src/game/gxstate.c"
#undef GfxQuadPrim
