/*
 * Bring-up diagnostic (--debug-prims): a few untextured rectangles submitted through the game's own prim
 * functions, so that a screenshot shows the prim system (gxstate.c) working even when the scene itself draws
 * nothing visible yet (the title scene's fade overlay is black on black).
 *
 *   direct   built on the stack and drawn at once by gfx_draw_prim, the way the HUD helpers do it
 *   queued   copied into the prim buffer and linked into the ordering table by gfx_submit, drawn by the
 *            table walk (gfx_end_frame(1)); this exercises the 32-bit link handles, the bucket priorities and
 *            the type-9 command record (port/docs/prim-handles.md)
 *
 * Layout on the 640 x 480 HUD plane (origin at the centre): a red and a half transparent green rectangle
 * overlap on the left (direct, blend mode 0 = alpha blend); on the right a blue rectangle at priority 5 and a
 * yellow one at priority 10 overlap (queued). The table walk draws the highest bucket first, so the blue one,
 * which has the lower priority, ends up on top. The caller submits them after the scene's 2D drawing and
 * before the fade overlay: the direct rectangles then sit under the fade (they fade in with the scene), the
 * queued ones are drawn by the table walk at the end of the pass, over it. Nothing here is part of the game.
 */
#include "port_loop.h"

#include <dolphin/gx.h>
#include <game/camera.h>
#include <game/gxstate.h>

static void init_rect(GfxRectPrim* q, int blend, GXColor color, f32 x0, f32 y0, f32 x1, f32 y1)
{
    f32 z = cam_hud_depth(0);

    q->hdr.flags = 7; /* type 7: axis-aligned rectangle, untextured, one colour */
    q->hdr.tag = 0x30;
    q->hdr.count_m1 = 1;
    q->hdr.tex_layers = 0;
    q->hdr.vtx_prog = 0x99B;
    q->hdr.next = GFX_LINK_NULL;
    prim_set_blend_mode(&q->hdr, blend);
    prim_set_mtx(&q->hdr, 2);
    q->color = color;
    q->p0.x = x0;
    q->p0.y = y0;
    q->p0.z = z;
    q->p1.x = x1;
    q->p1.y = y1;
    q->p1.z = z;
}

/* Called in the HUD pass, after the scene's own 2D drawing and before the pass is flushed. */
void port_debug_prims_hud(void)
{
    GfxRectPrim q;
    GfxOT* ot = fn_800A1998();
    GXColor red = { 0xFF, 0x30, 0x30, 0xFF };
    GXColor green = { 0x30, 0xFF, 0x30, 0x40 }; /* the game's TEV stage 0 doubles colour and alpha (0x80 is neutral) */
    GXColor blue = { 0x30, 0x60, 0xFF, 0xFF };
    GXColor yellow = { 0xFF, 0xE0, 0x30, 0xFF };

    init_rect(&q, 4, red, -280.0f, -200.0f, -80.0f, -60.0f);
    gfx_draw_prim(&q.hdr);
    init_rect(&q, 0, green, -200.0f, -130.0f, 0.0f, 10.0f);
    gfx_draw_prim(&q.hdr);

    init_rect(&q, 4, yellow, 80.0f, -150.0f, 280.0f, 10.0f);
    gfx_submit(&q.hdr, ot, 10);
    gfx_queue_color_update(1, ot, 7); /* type-9 command: GXSetColorUpdate(1), harmless */
    init_rect(&q, 4, blue, 40.0f, -190.0f, 240.0f, -30.0f);
    gfx_submit(&q.hdr, ot, 5);
}
