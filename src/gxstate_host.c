/*
 * src/game/gxstate.c with one stack record padded and a guard in front of the prim entry points (no edit of the
 * decomp file).
 *
 * 1. fn_8009FCE8 (the full-screen fade quad) builds a textured rectangle prim in a local `GfxQuadPrim q` (0x40 bytes)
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
 *
 * 2. Prims enter the 2D layer through fn_800A0C3C (draw now), fn_800A0A5C and fn_800A0BE4 (copy into the prim buffer
 * and queue); this unit's own prims (the fades) are built here and are well formed. The three entry points are
 * renamed inside the unit and exported again at the end of the file with a check in front.
 *
 * The check: a prim of type 0 to 6 is drawn from its vertex program (GfxPrim.vtx_prog, nibbles lowest first: 9 emits
 * a vertex, 0xB takes a colour, 0xD a texture coordinate, 0 ends), after fn_800A0C3C has told the GPU to expect
 * `count` vertices. On the console a program that emits the wrong number of vertices is harmless; Aurora's command
 * processor runs on a worker thread, reads the stream by the vertex count, and aborts the process on the garbage that
 * follows. Many units build prims as overlay structs that split the 64-bit program into two 32-bit words in console
 * order (`unk8` high, `unkC` low: DrawQuad in gxstate.h, the Hud* prims of unit_80026718.h, text.h, light.c,
 * unit_800CCF1C.h): on this little-endian host the halves come out swapped, so the program is 0 in its low nibble,
 * i.e. it draws no vertex at all (found with the trail effect, fn_8002A048: a line strip, type 2). Type 7 (the
 * rectangle) does not use the program, which is why the title, the menus and every text draw correctly. A prim whose
 * program does not emit `count` vertices is therefore skipped and logged (the first few), never sent. The proper fix
 * is on the decomp side (the overlay structs need the two words in host order, or a u64 member: see
 * port/docs/model-archives.md, "decomp-side findings").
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

/* The renamed entry points (gxstate.h declares them under their own names, before the macros below exist). */
void fn_800A0C3C_decomp(GfxPrim* prim);
u8* fn_800A0A5C_decomp(u8* cursor, GfxPrim* prim, GfxOT* ot, u32 prio);
void fn_800A0BE4_decomp(GfxPrim* prim, GfxOT* ot, u32 prio);

#define GfxQuadPrim PortQuadPrim
#define fn_800A0C3C fn_800A0C3C_decomp
#define fn_800A0A5C fn_800A0A5C_decomp
#define fn_800A0BE4 fn_800A0BE4_decomp
#include "../../src/game/gxstate.c"
#undef fn_800A0C3C
#undef fn_800A0A5C
#undef fn_800A0BE4
#undef GfxQuadPrim

#include <stdio.h>
#include <stdlib.h>

#include <dolphin/gx.h>

#include "crash_handler.h"

/*
 * PORT_TRACE_PRIM=1 (diagnostic): every prim that leaves through fn_800A0C3C is described first (its flag word, size,
 * vertex count, texture layers and vertex program; the call stack for every type except the rectangle), drawn, and
 * Aurora's command stream is drained (AuroraGXSync): if the stream is malformed Aurora aborts in its worker thread
 * during that drain, and the last prim described is the one that wrote it.
 */
static int prim_trace_enabled(void)
{
    static int on = -1;

    if (on < 0) {
        const char* v = getenv("PORT_TRACE_PRIM");

        on = v != NULL && v[0] != '\0' && v[0] != '0';
    }
    return on;
}

static unsigned g_prims_checked;
static unsigned g_prims_skipped;

/* Prims submitted so far through the three entry points and how many of them were skipped (bad vertex program). */
void port_prim_stats(unsigned* checked, unsigned* skipped)
{
    *checked = g_prims_checked;
    *skipped = g_prims_skipped;
}

/* 1 when the prim can be drawn: not a type that runs a vertex program, or a program that emits `count` vertices. */
static int prim_program_ok(const GfxPrim* prim)
{
    u32 type = prim->flags & 0xF;
    u64 prog = prim->vtx_prog;
    u32 vertices = 0;
    int i;

    if (type > 6) {
        return 1; /* the rectangle (7), commands (8, 9), lists (0xA) and empty prims (0xF) run no vertex program */
    }
    for (i = 0; i < 16; i++) {
        u32 nib = (u32)(prog >> (4 * i)) & 0xF;

        if (nib == 0) {
            if ((prog >> (4 * i)) != 0) {
                return 0; /* something after the end of the program */
            }
            break;
        }
        if (nib == 9) {
            vertices++;
        } else if (nib != 0xB && nib != 0xD) {
            return 0;
        }
    }
    return vertices == (u32)prim->count_m1 + 1;
}

static int prim_accept(const GfxPrim* prim)
{
    g_prims_checked++;
    if (prim_program_ok(prim)) {
        return 1;
    }
    if (++g_prims_skipped <= 8) {
        printf("[prim] skipped: type %u, %u vertices, vertex program %llX does not emit them (flags %05X, tag %u)\n",
               (unsigned)(prim->flags & 0xF), (unsigned)prim->count_m1 + 1, (unsigned long long)prim->vtx_prog,
               (unsigned)prim->flags, (unsigned)prim->tag);
    }
    return 0;
}

void fn_800A0C3C(GfxPrim* prim)
{
    if (!prim_accept(prim)) {
        return;
    }
    if (prim_trace_enabled()) {
        printf("[prim] flags %05X tag %u count %u layers %u prog %llX\n", (unsigned)prim->flags, (unsigned)prim->tag,
               (unsigned)prim->count_m1 + 1, (unsigned)prim->tex_layers, (unsigned long long)prim->vtx_prog);
        if ((prim->flags & 0xF) != 7) {
            fflush(stdout);
            port_print_stack();
        }
        fflush(stdout);
    }
    fn_800A0C3C_decomp(prim);
    if (prim_trace_enabled()) {
        AuroraGXSync();
    }
}

u8* fn_800A0A5C(u8* cursor, GfxPrim* prim, GfxOT* ot, u32 prio)
{
    if (!prim_accept(prim)) {
        return cursor;
    }
    return fn_800A0A5C_decomp(cursor, prim, ot, prio);
}

void fn_800A0BE4(GfxPrim* prim, GfxOT* ot, u32 prio)
{
    if (!prim_accept(prim)) {
        return;
    }
    fn_800A0BE4_decomp(prim, ot, prio);
}
