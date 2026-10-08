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
s32 fn_8009FB84_decomp(GXColor* color, f32 x, f32 y);
s32 fn_8009FCE8_decomp(s32 blend, GXColor* color);

#define fn_800A0C3C fn_800A0C3C_decomp
#define fn_800A0A5C fn_800A0A5C_decomp
#define fn_800A0BE4 fn_800A0BE4_decomp
#define fn_8009FB84 fn_8009FB84_decomp
#define fn_8009FCE8 fn_8009FCE8_decomp
#include "../../src/game/gxstate.c"
#undef fn_800A0C3C
#undef fn_800A0A5C
#undef fn_800A0BE4
#undef fn_8009FB84
#undef fn_8009FCE8

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <dolphin/gx.h>

#include "crash_handler.h"
#include "port_display_gx.h"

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

/*
 * What the display layer (port_display.c) needs to know about a prim of the HUD pass: where it is, whether it is textured and
 * with what. The layout arithmetic follows fn_800A0C3C (src/game/gxstate.c): a rectangle (type 7) is a GfxQuadPrim when it is
 * textured and a GfxRectPrim when not; the other types are vertex lists whose data area is consumed in the order of the
 * vertex program (nibble 9 a position, 0xB a colour, 0xD a texture coordinate).
 */
static void prim_hud_info(const GfxPrim* prim, PortHudPrim* out, const void* caller)
{
    const u8* data = GFX_PRIM_DATA(prim);
    u32 flags = prim->flags;
    u32 type = flags & 0xF;
    u32 count = (u32)prim->count_m1 + 1;
    int hc = (flags >> 7) & 1;
    int tm = (flags >> 11) & 1;
    int ext = (flags >> 15) & 1;
    float x0 = 1e30f, x1 = -1e30f, y0 = 1e30f, y1 = -1e30f;

    memset(out, 0, sizeof(*out));
    out->type = (int)type;
    out->flags = (int)flags;
    out->count = (int)count;
    out->layers = ext ? (int)prim->tex_layers : 0;
    out->textured = tm;
    out->pos_mtx = (int)((flags >> 4) & 7);
    out->caller = caller;
    if (type == 7) {
        if (tm) {
            const GfxQuadPrim* r = (const GfxQuadPrim*)prim;

            x0 = r->p0.x, y0 = r->p0.y, x1 = r->p1.x, y1 = r->p1.y;
        } else {
            const GfxRectPrim* r = (const GfxRectPrim*)prim;

            x0 = r->p0.x, y0 = r->p0.y, x1 = r->p1.x, y1 = r->p1.y;
        }
    } else {
        u64 prog = prim->vtx_prog;
        const u8* d = data;

        while ((prog & 0xF) != 0) {
            switch (prog & 0xF) {
            case 9: {
                const GfxPos* pos = (const GfxPos*)d;

                x0 = pos->x < x0 ? pos->x : x0;
                x1 = pos->x > x1 ? pos->x : x1;
                y0 = pos->y < y0 ? pos->y : y0;
                y1 = pos->y > y1 ? pos->y : y1;
                d += 12;
                break;
            }
            case 0xB:
                d += 4;
                break;
            case 0xD:
                d += 8;
                break;
            }
            prog >>= 4;
        }
    }
    if (x0 > x1) { /* the corners of a rectangle may come in any order */
        float t = x0;

        x0 = x1;
        x1 = t;
    }
    if (y0 > y1) {
        float t = y0;

        y0 = y1;
        y1 = t;
    }
    out->x0 = x0, out->y0 = y0, out->x1 = x1, out->y1 = y1;
    if (tm && type != 0xF) {
        const u8* q = data + count * 12 + (hc ? count : 1) * 4 + (tm ? count : 0) * 8 + 2;
        GameTexBuf* tex = gfx_tex_deref(*(const GfxTexRef*)(q + 2));

        if (tex != NULL && tex->image != NULL) {
            int slot;

            out->tex_w = tex->image->width;
            out->tex_h = tex->image->height;
            out->tex_fmt = (int)tex->image->format;
            out->tex_kind = 1;
            for (slot = 0; slot < 4; slot++) {
                if (fn_8009F4EC(slot) == tex) {
                    out->tex_kind = 2;
                }
            }
        }
    }
}

void fn_800A0C3C(GfxPrim* prim)
{
    PortHudPrim hud;
    int in_hud = port_display_pass() != PORT_PASS_NONE && (prim->flags & 0xF) != 0xF; /* every pass is traced; the HUD pass is anchored */

    if (in_hud) {
        prim_hud_info(prim, &hud, __builtin_return_address(0));
        port_display_hud_prim_begin(&hud);
    }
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
    if (in_hud) {
        port_display_hud_prim_end();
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

/*
 * The two screen-covering quads of gxstate.c (the tinted copy of the EFB that fn_8009FB84 draws and the fade of the snapshot
 * that fn_8009FCE8 draws) call fn_800A0C3C inside the unit, past the wrapper above, so their anchor is forced here: they
 * cover the whole screen on a widescreen display (port_display_gx.h, PORT_ANCHOR_STRETCH).
 */
s32 fn_8009FB84(GXColor* color, f32 x, f32 y)
{
    s32 r;

    port_display_hud_force_begin(PORT_ANCHOR_STRETCH);
    r = fn_8009FB84_decomp(color, x, y);
    port_display_hud_force_end();
    return r;
}

s32 fn_8009FCE8(s32 blend, GXColor* color)
{
    s32 r;

    port_display_hud_force_begin(PORT_ANCHOR_STRETCH);
    r = fn_8009FCE8_decomp(blend, color);
    port_display_hud_force_end();
    return r;
}
