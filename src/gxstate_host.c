/*
 * src/game/gxstate.c with a counter in front of the prim entry points (no edit of the decomp file).
 *
 * Prims enter the 2D layer through fn_800A0C3C (draw now), fn_800A0A5C and fn_800A0BE4 (copy into the prim buffer
 * and queue). The three entry points are renamed inside the unit and exported again at the end of the file with a
 * check in front.
 *
 * The check is a counter and a log, not a guard: a prim of type 0 to 6 is drawn from its vertex program
 * (GfxPrim.vtx_prog, nibbles lowest first: 9 emits a vertex, 0xB takes a colour, 0xD a texture coordinate, 0 ends),
 * after fn_800A0C3C has told the GPU to expect `count` vertices. On the console a program that emits the wrong number
 * of vertices is harmless; Aurora's command processor runs on a worker thread, reads the stream by the vertex count,
 * and aborts the process on the garbage that follows. Until the decomp-side fix (the overlay structs that split the
 * 64-bit program into two 32-bit words now keep the halves in host order under TARGET_PC; fn_8009FCE8's record is
 * padded there too, so this unit no longer renames or pads anything) this file skipped such prims. Now every prim is
 * passed on and the ones whose program does not emit `count` vertices are only counted and logged (the first few),
 * so a regression of that fix shows up as a number in the status line and, if Aurora then aborts, as a name in the log
 * before the abort instead of as silent missing geometry.
 */
#include <stddef.h>

#include <game/gxstate.h>

/* The renamed entry points (gxstate.h declares them under their own names, before the macros below exist). */
void fn_800A0C3C_decomp(GfxPrim* prim);
u8* fn_800A0A5C_decomp(u8* cursor, GfxPrim* prim, GfxOT* ot, u32 prio);
void fn_800A0BE4_decomp(GfxPrim* prim, GfxOT* ot, u32 prio);

#define fn_800A0C3C fn_800A0C3C_decomp
#define fn_800A0A5C fn_800A0A5C_decomp
#define fn_800A0BE4 fn_800A0BE4_decomp
#include "../../src/game/gxstate.c"
#undef fn_800A0C3C
#undef fn_800A0A5C
#undef fn_800A0BE4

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
static unsigned g_prims_bad;

/* Prims submitted so far through the three entry points and how many of them had a vertex program that does not emit their
 * vertices (counted and logged, not skipped). */
void port_prim_stats(unsigned* checked, unsigned* bad)
{
    *checked = g_prims_checked;
    *bad = g_prims_bad;
}

/* 1 when the prim's vertex program is fine: not a type that runs a vertex program, or a program that emits `count` vertices. */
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

static void prim_check(const GfxPrim* prim)
{
    g_prims_checked++;
    if (prim_program_ok(prim)) {
        return;
    }
    if (++g_prims_bad <= 8) {
        printf("[prim] bad vertex program (drawn anyway): type %u, %u vertices, program %llX does not emit them (flags %05X, tag %u)\n",
               (unsigned)(prim->flags & 0xF), (unsigned)prim->count_m1 + 1, (unsigned long long)prim->vtx_prog,
               (unsigned)prim->flags, (unsigned)prim->tag);
        fflush(stdout);
    }
}

void fn_800A0C3C(GfxPrim* prim)
{
    prim_check(prim);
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
    prim_check(prim);
    return fn_800A0A5C_decomp(cursor, prim, ot, prio);
}

void fn_800A0BE4(GfxPrim* prim, GfxOT* ot, u32 prio)
{
    prim_check(prim);
    fn_800A0BE4_decomp(prim, ot, prio);
}
