/*
 * src/game/gxstate.c with a counter in front of the prim entry points (no edit of the decomp file).
 *
 * Prims enter the 2D layer through gfx_draw_prim (draw now), gfx_submit_at and gfx_submit (copy into the prim buffer
 * and queue). The three entry points are renamed inside the unit and exported again at the end of the file with a
 * check in front.
 *
 * The check is a counter and a log, not a guard: a prim of type 0 to 6 is drawn from its vertex program
 * (GfxPrim.vtx_prog, nibbles lowest first: 9 emits a vertex, 0xB takes a colour, 0xD a texture coordinate, 0 ends),
 * after gfx_draw_prim has told the GPU to expect `count` vertices. On the console a program that emits the wrong number
 * of vertices is harmless; Aurora's command processor runs on a worker thread, reads the stream by the vertex count,
 * and aborts the process on the garbage that follows. Until the decomp-side fix (the overlay structs that split the
 * 64-bit program into two 32-bit words now keep the halves in host order under TARGET_PC; gfx_draw_main_tex_fullscreen's record is
 * padded there too, so this unit no longer renames or pads anything) this file skipped such prims. Now every prim is
 * passed on and the ones whose program does not emit `count` vertices are only counted and logged (the first few),
 * so a regression of that fix shows up as a number in the status line and, if Aurora then aborts, as a name in the log
 * before the abort instead of as silent missing geometry.
 */
#include <stddef.h>

#include <game/gxstate.h>

/* The renamed entry points (gxstate.h declares them under their own names, before the macros below exist). */
void gfx_draw_prim_decomp(GfxPrim* prim);
u8* gfx_submit_at_decomp(u8* cursor, GfxPrim* prim, GfxOT* ot, u32 prio);
void gfx_submit_decomp(GfxPrim* prim, GfxOT* ot, u32 prio);
s32 gfx_draw_screen_copy_decomp(GXColor* color, f32 x, f32 y);
s32 gfx_draw_main_tex_fullscreen_decomp(s32 blend, GXColor* color);
/* The entry points that other units use to change GX state or to draw or capture something that is not a prim: on a widescreen
 * display they must see the HUD prims that are waiting drawn first (port_hud_barrier.h). */
void gfx_set_z_mode_decomp(s32 mode);
void gfx_set_dither_decomp(s32 dither);
void gfx_set_line_width_decomp(s32 width, s32 offs);
void gfx_cmd_alpha_update_decomp(uintptr_t alpha);
void gfx_cmd_color_update_decomp(uintptr_t color);
void gfx_end_frame_decomp(s32 flush);
void gfx_invalidate_hsd_state_decomp(void);
void gfx_set_2d_state_decomp(void);
void gfx_begin_frame_decomp(s32 init);
s32 tex_slot_capture_decomp(s32 slot, u8 clear, u8 sync);
s32 tex_slot_main_capture_decomp(u8 clear, u8 sync);

#define gfx_draw_prim gfx_draw_prim_decomp
#define gfx_submit_at gfx_submit_at_decomp
#define gfx_submit gfx_submit_decomp
#define gfx_draw_screen_copy gfx_draw_screen_copy_decomp
#define gfx_draw_main_tex_fullscreen gfx_draw_main_tex_fullscreen_decomp
#define gfx_set_z_mode gfx_set_z_mode_decomp
#define gfx_set_dither gfx_set_dither_decomp
#define gfx_set_line_width gfx_set_line_width_decomp
#define gfx_cmd_alpha_update gfx_cmd_alpha_update_decomp
#define gfx_cmd_color_update gfx_cmd_color_update_decomp
#define gfx_end_frame gfx_end_frame_decomp
#define gfx_invalidate_hsd_state gfx_invalidate_hsd_state_decomp
#define gfx_set_2d_state gfx_set_2d_state_decomp
#define gfx_begin_frame gfx_begin_frame_decomp
#define tex_slot_capture tex_slot_capture_decomp
#define tex_slot_main_capture tex_slot_main_capture_decomp
#include "game/gxstate.c" /* the decomp's, through its src/ on the include path */
#undef gfx_draw_prim
#undef gfx_submit_at
#undef gfx_submit
#undef gfx_draw_screen_copy
#undef gfx_draw_main_tex_fullscreen
#undef gfx_set_z_mode
#undef gfx_set_dither
#undef gfx_set_line_width
#undef gfx_cmd_alpha_update
#undef gfx_cmd_color_update
#undef gfx_end_frame
#undef gfx_invalidate_hsd_state
#undef gfx_set_2d_state
#undef gfx_begin_frame
#undef tex_slot_capture
#undef tex_slot_main_capture

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <dolphin/gx.h>

#include "crash_handler.h"
#include "port_debug.h"
#include "port_display_gx.h"
#include "port_hud_barrier.h"
#include "port_fx_skin.h"

/*
 * PORT_TRACE_PRIM=1 (diagnostic): every prim that leaves through gfx_draw_prim is described first (its flag word, size,
 * vertex count, texture layers and vertex program; the call stack for every type except the rectangle), drawn, and
 * Aurora's command stream is drained (AuroraGXSync): if the stream is malformed Aurora aborts in its worker thread
 * during that drain, and the last prim described is the one that wrote it.
 */
static int prim_trace_enabled(void)
{
    return port_debug(PORT_DBG_TRACE_PRIM); /* PORT_TRACE_PRIM, switchable in the menu (port_debug.h) */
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
    u32 type = prim->flags & GFX_PRIM_TYPE_MASK;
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
 * with what. The layout arithmetic follows gfx_draw_prim (src/game/gxstate.c): a rectangle (type 7) is a GfxQuadPrim when it is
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
    out->cursor = port_display_hud_cursor_active();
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
                if (tex_slot_get(slot) == tex) {
                    out->tex_kind = 2;
                }
            }
        }
    }
}

/*
 * Deferral of the HUD pass (docs/display.md, "HUD anchoring"). Whether prims belong together is only known once the
 * pass has submitted them all, so on a widescreen display the prims of the HUD pass are copied here instead of being drawn,
 * and drawn together, in the same order, when something else needs the screen: a barrier (port_hud_barrier.h) or the end of the
 * pass. The copy is as long as gfx_draw_prim reads it (the layout arithmetic of that function: positions, colours and texture
 * coordinates by vertex, then the 8-byte texture block, then the extra layers) or as long as the prim's own tag says,
 * whichever is more.
 *
 * The cached state setters that game code calls between prims (line width, colour and alpha update, depth mode, dither) do
 * not end a batch: while the deferral is on they are queued among the prims as commands and replayed in order, so that a
 * window, its text and the line drawing between them stay one batch.
 */
#define HUD_DEFER_MAX 1024
#define HUD_DEFER_BYTES (160 * 1024)
#define HUD_PRIM_MAX 0x200

enum { DEFER_PRIM, DEFER_DEPTH, DEFER_DITHER, DEFER_LINE_WIDTH, DEFER_ALPHA_UPDATE, DEFER_COLOR_UPDATE };

typedef struct DeferItem {
    u8 kind;
    u32 off;   /* DEFER_PRIM: offset of the copy in g_defer_buf */
    s32 prim;  /* DEFER_PRIM: index in g_defer_info */
    intptr_t a, b;
} DeferItem;

static u8 g_defer_buf[HUD_DEFER_BYTES] __attribute__((aligned(16)));
static DeferItem g_defer_item[HUD_DEFER_MAX];
static PortHudPrim g_defer_info[HUD_DEFER_MAX];
static PortAnchor g_defer_anchor[HUD_DEFER_MAX];
static size_t g_defer_used;
static int g_defer_items;
static int g_defer_prim_count;
static unsigned g_defer_flushes;
static unsigned g_defer_prims;

/* PORT_TRACE_HUD_FLUSH=1: every batch of the deferral with what flushed it. */
static int hud_flush_trace_enabled(void)
{
    return port_debug(PORT_DBG_TRACE_HUD_FLUSH);
}

static size_t prim_copy_size(const GfxPrim* prim)
{
    u32 flags = prim->flags;
    u32 count = (u32)prim->count_m1 + 1;
    int hc = (flags >> 7) & 1;
    int tm = (flags >> 11) & 1;
    int ext = (flags >> 15) & 1;
    size_t end = sizeof(GfxPrim) + (size_t)count * 12 + (size_t)(hc ? count : 1) * 4 + (size_t)(tm ? count : 0) * 8;

    if (tm) {
        end += 8; /* blend, the two nibbles, the texture handle */
        if (ext && prim->tex_layers > 0) {
            end += (size_t)prim->tex_layers * s_tex_layer_strides[count];
        }
    } else if (flags & 0x1000) {
        end += 2; /* blend */
    }
    if (end < prim->tag) {
        end = prim->tag;
    }
    return end > HUD_PRIM_MAX ? HUD_PRIM_MAX : end;
}

void port_hud_flush_deferred(void)
{
    int n = g_defer_items;
    int i;

    port_hud_pending = 0; /* first: the draws below must not come back here through a barrier */
    if (n == 0) {
        return;
    }
    g_defer_flushes++;
    g_defer_prims += (unsigned)g_defer_prim_count;
    if (hud_flush_trace_enabled()) {
        void* frames[6];
        int got = port_stack_addresses(frames, 6), k;

        printf("[hud] batch of %d prims (%d items) drawn; flushed by", g_defer_prim_count, n);
        for (k = 0; k < got; k++) {
            char name[96];

            port_symbol_name(frames[k], name, (int)sizeof(name));
            printf(" <- %s", name);
        }
        printf("\n");
    }
    port_display_hud_assign(g_defer_info, g_defer_prim_count, g_defer_anchor);
    for (i = 0; i < n; i++) {
        const DeferItem* it = &g_defer_item[i];

        switch (it->kind) {
        case DEFER_PRIM:
            port_display_hud_apply(g_defer_anchor[it->prim]);
            gfx_draw_prim_decomp((GfxPrim*)(g_defer_buf + it->off));
            break;
        case DEFER_DEPTH:
            gfx_set_z_mode_decomp((s32)it->a);
            break;
        case DEFER_DITHER:
            gfx_set_dither_decomp((s32)it->a);
            break;
        case DEFER_LINE_WIDTH:
            gfx_set_line_width_decomp((s32)it->a, (s32)it->b);
            break;
        case DEFER_ALPHA_UPDATE:
            gfx_cmd_alpha_update_decomp((uintptr_t)it->a);
            break;
        case DEFER_COLOR_UPDATE:
            gfx_cmd_color_update_decomp((uintptr_t)it->a);
            break;
        }
    }
    port_display_hud_apply(PORT_ANCHOR_TRACK);
    g_defer_items = 0;
    g_defer_prim_count = 0;
    g_defer_used = 0;
}

void port_hud_track_last_prim(float x0, float y0, float x1, float y1)
{
    PortHudPrim* p;

    if (g_defer_prim_count == 0) {
        return;
    }
    p = &g_defer_info[g_defer_prim_count - 1];
    if (p->x0 == x0 && p->y0 == y0 && p->x1 == x1 && p->y1 == y1) {
        p->track = 1;
    }
}

/* Batches drawn through the deferral and the prims in them (for the status line). */
void port_hud_defer_stats(unsigned* flushes, unsigned* prims)
{
    *flushes = g_defer_flushes;
    *prims = g_defer_prims;
}

/* Queues a state call among the prims (when the deferral is on; the caller checks); returns 0 when it cannot (the queue is full). */
static int defer_command(int kind, intptr_t a, intptr_t b)
{
    DeferItem* it;

    if (g_defer_items >= HUD_DEFER_MAX) {
        port_hud_flush_deferred();
    }
    it = &g_defer_item[g_defer_items++];
    it->kind = (u8)kind;
    it->a = a;
    it->b = b;
    port_hud_pending = 1;
    return 1;
}

void gfx_draw_prim(GfxPrim* prim)
{
    PortHudPrim hud;
    u8 tinted[HUD_PRIM_MAX] __attribute__((aligned(16)));
    int in_pass = port_display_pass() != PORT_PASS_NONE && (prim->flags & GFX_PRIM_TYPE_MASK) != GFX_PRIM_EMPTY; /* every pass is traced; the HUD pass is anchored */

    if (port_fx_skin_tint_active() && (prim->flags & GFX_PRIM_TYPE_MASK) <= GFX_PRIM_RECT) {
        /* an effect with a tinted skin draws a prim at once (port_fx_skin.h): a tinted copy is drawn, the caller's prim stays as it is */
        size_t size = prim_copy_size(prim);

        memcpy(tinted, prim, size);
        port_fx_skin_tint_prim(tinted);
        prim = (GfxPrim*)tinted;
    }
    if (in_pass) {
        prim_hud_info(prim, &hud, __builtin_return_address(0));
        if (port_display_hud_defer()) {
            size_t size = prim_copy_size(prim);
            DeferItem* it;

            prim_check(prim);
            if (g_defer_items >= HUD_DEFER_MAX || g_defer_prim_count >= HUD_DEFER_MAX || g_defer_used + size > HUD_DEFER_BYTES) {
                port_hud_flush_deferred(); /* a very full HUD: the batch is split here */
            }
            memcpy(g_defer_buf + g_defer_used, prim, size);
            it = &g_defer_item[g_defer_items++];
            it->kind = DEFER_PRIM;
            it->off = (u32)g_defer_used;
            it->prim = g_defer_prim_count;
            g_defer_info[g_defer_prim_count++] = hud;
            g_defer_used += (size + 15) & ~(size_t)15;
            port_hud_pending = 1;
            return;
        }
        port_display_hud_prim_begin(&hud);
    }
    prim_check(prim);
    if (prim_trace_enabled()) {
        printf("[prim] flags %05X tag %u count %u layers %u prog %llX\n", (unsigned)prim->flags, (unsigned)prim->tag,
               (unsigned)prim->count_m1 + 1, (unsigned)prim->tex_layers, (unsigned long long)prim->vtx_prog);
        if ((prim->flags & GFX_PRIM_TYPE_MASK) != GFX_PRIM_RECT) {
            fflush(stdout);
            port_print_stack();
        }
        fflush(stdout);
    }
    gfx_draw_prim_decomp(prim);
    if (prim_trace_enabled()) {
        AuroraGXSync();
    }
    if (in_pass) {
        port_display_hud_prim_end();
    }
}

/*
 * While an effect with a tinted skin runs (port_fx_skin.h), the copy a prim gets in the prim buffer is tinted, never the caller's prim:
 * the effect code reuses its stack prim for the next one (only positions change), so tinting the original would tint twice.
 */
u8* gfx_submit_at(u8* cursor, GfxPrim* prim, GfxOT* ot, u32 prio)
{
    u8* next;

    prim_check(prim);
    next = gfx_submit_at_decomp(cursor, prim, ot, prio);
    if (next != cursor && port_fx_skin_tint_active()) {
        port_fx_skin_tint_prim(cursor);
    }
    return next;
}

void gfx_submit(GfxPrim* prim, GfxOT* ot, u32 prio)
{
    u8* before;

    prim_check(prim);
    if (!port_fx_skin_tint_active()) {
        gfx_submit_decomp(prim, ot, prio);
        return;
    }
    before = game_cmdbuf_get_cursor();
    gfx_submit_decomp(prim, ot, prio);
    if (game_cmdbuf_get_cursor() != before) {
        port_fx_skin_tint_prim(before);
    }
}

/*
 * The two screen-covering quads of gxstate.c (the tinted copy of the EFB that gfx_draw_screen_copy draws and the fade of the snapshot
 * that gfx_draw_main_tex_fullscreen draws) call gfx_draw_prim inside the unit, past the wrapper above, so their anchor is forced here: they
 * cover the whole screen on a widescreen display (port_display_gx.h, PORT_ANCHOR_STRETCH).
 */
s32 gfx_draw_screen_copy(GXColor* color, f32 x, f32 y)
{
    s32 r;

    port_display_hud_force_begin(PORT_ANCHOR_STRETCH);
    r = gfx_draw_screen_copy_decomp(color, x, y);
    port_display_hud_force_end();
    return r;
}

s32 gfx_draw_main_tex_fullscreen(s32 blend, GXColor* color)
{
    s32 r;

    port_display_hud_force_begin(PORT_ANCHOR_STRETCH);
    r = gfx_draw_main_tex_fullscreen_decomp(blend, color);
    port_display_hud_force_end();
    return r;
}

/* The entry points of gxstate.c that change state or draw something that is not a prim (renamed at the top): each first
 * draws the HUD prims that are waiting. */
void gfx_set_z_mode(s32 mode)
{
    if (port_display_hud_defer()) {
        defer_command(DEFER_DEPTH, (intptr_t)mode, 0);
        return;
    }
    port_hud_barrier();
    gfx_set_z_mode_decomp(mode);
}

void gfx_set_dither(s32 dither)
{
    if (port_display_hud_defer()) {
        defer_command(DEFER_DITHER, (intptr_t)dither, 0);
        return;
    }
    port_hud_barrier();
    gfx_set_dither_decomp(dither);
}

void gfx_set_line_width(s32 width, s32 offs)
{
    if (port_display_hud_defer()) {
        defer_command(DEFER_LINE_WIDTH, (intptr_t)width, (intptr_t)offs);
        return;
    }
    port_hud_barrier();
    gfx_set_line_width_decomp(width, offs);
}

void gfx_cmd_alpha_update(uintptr_t alpha)
{
    if (port_display_hud_defer()) {
        defer_command(DEFER_ALPHA_UPDATE, (intptr_t)alpha, 0);
        return;
    }
    port_hud_barrier();
    gfx_cmd_alpha_update_decomp(alpha);
}

void gfx_cmd_color_update(uintptr_t color)
{
    if (port_display_hud_defer()) {
        defer_command(DEFER_COLOR_UPDATE, (intptr_t)color, 0);
        return;
    }
    port_hud_barrier();
    gfx_cmd_color_update_decomp(color);
}

void gfx_end_frame(s32 flush)
{
    port_hud_barrier();
    gfx_end_frame_decomp(flush);
}

void gfx_invalidate_hsd_state(void)
{
    port_hud_barrier();
    gfx_invalidate_hsd_state_decomp();
}

void gfx_set_2d_state(void)
{
    port_hud_barrier();
    gfx_set_2d_state_decomp();
}

void gfx_begin_frame(s32 init)
{
    port_hud_barrier();
    gfx_begin_frame_decomp(init);
}

s32 tex_slot_capture(s32 slot, u8 clear, u8 sync)
{
    port_hud_barrier();
    return tex_slot_capture_decomp(slot, clear, sync);
}

s32 tex_slot_main_capture(u8 clear, u8 sync)
{
    port_hud_barrier();
    return tex_slot_main_capture_decomp(clear, sync);
}
