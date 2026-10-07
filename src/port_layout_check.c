/*
 * Compile-time layout checks of the prim buffer's records on the host (port/docs/prim-handles.md).
 *
 * The decomp's own GAME_STATIC_ASSERTs describe the GameCube layout and are switched off on a 64-bit build
 * (port_prelude.h) because most of them cover structs with pointers. The records of the prim buffer are the
 * exception: gxstate.c under TARGET_PC keeps them byte-identical to the console (32-bit link and texture
 * handles), because every caller hard-codes their tags and offsets. This file turns the checks back on for
 * exactly those records, so a change to the prim types that breaks the layout fails the build.
 */
#include <stddef.h>

#include <game/gxstate.h>
#include <game/text.h>
#include <game/unit_800A9AB8.h>
#include <game/unit_800CCF1C.h>
#include <game/unit_80026718.h>

#define LAYOUT(name, cond) _Static_assert(cond, #name)

LAYOUT(GfxPrim_size, sizeof(GfxPrim) == 0x10);
LAYOUT(GfxPrim_next, offsetof(GfxPrim, next) == 4 && sizeof(((GfxPrim*)0)->next) == 4);
LAYOUT(GfxPrim_vtx_prog, offsetof(GfxPrim, vtx_prog) == 8);
LAYOUT(GfxBucket_size, sizeof(GfxBucket) == 8 && offsetof(GfxBucket, next) == 4);
LAYOUT(GfxPrimTex_size, sizeof(GfxPrimTex) == 8 && offsetof(GfxPrimTex, tex) == 4);
LAYOUT(GfxRectLayer_size, sizeof(GfxRectLayer) == 0x18 && offsetof(GfxRectLayer, in) == 4 && offsetof(GfxRectLayer, uv0) == 8);
LAYOUT(GfxQuadPrim_size, sizeof(GfxQuadPrim) == 0x40);
LAYOUT(GfxRectPrim_size, sizeof(GfxRectPrim) == 0x30);
LAYOUT(DrawQuad_size, sizeof(DrawQuad) == 0x48);
LAYOUT(DrawRect_size, sizeof(DrawRect) == 0x30);
LAYOUT(DrawQuadLayered_size, sizeof(DrawQuadLayered) == 0x90 && offsetof(DrawQuadLayered, layer) == 0x44);
LAYOUT(HudQuad2Prim_size, sizeof(HudQuad2Prim) == 0x48);
LAYOUT(HudQuad4Prim_size, sizeof(HudQuad4Prim) == 0x70);
LAYOUT(HudQuad2_size, sizeof(HudQuad2) == 0x48);
LAYOUT(HudQuad4_size, sizeof(HudQuad4) == 0x70);
LAYOUT(HudQuadC_size, sizeof(HudQuadC) == 0x58);
LAYOUT(HudQuadCT_size, sizeof(HudQuadCT) == 0x78);
