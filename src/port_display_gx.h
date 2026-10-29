/*
 * The GX side of the display layer: widescreen projections and HUD anchoring (port/docs/display.md).
 *
 * Aurora's STRETCH viewport policy maps the game's logical 640x480 space onto the whole window, x and y scaled separately.
 * In widescreen mode this layer corrects what that does to the picture, from three places:
 *   - the shims on GXSetProjection / GXSetViewport / GXSetScissor / GXGetProjectionv (port/include/dolphin/gx.h redirects the
 *     decomp's calls to port_GX*): a perspective camera with a full-width viewport has its x scale multiplied by the width of
 *     the 4:3 picture as a fraction of the window (Hor+: the vertical field of view stays, the horizontal one widens), and the
 *     HUD camera (orthographic, full width) gets the same scale with an offset that anchors what is drawn to the left, the
 *     centre or the right of the screen;
 *   - port_display_hud_prim_begin / _end, called around gfx_draw_prim in gxstate_host.c: decides, per prim of the HUD pass, which
 *     anchor it gets (the rule is in port_display_gx.c);
 *   - the pass markers set by port_loop.c.
 */
#ifndef PORT_DISPLAY_GX_H
#define PORT_DISPLAY_GX_H

#ifdef __cplusplus
extern "C" {
#endif

typedef enum PortPass {
    PORT_PASS_NONE,         /* between passes */
    PORT_PASS_SCENE3D,      /* the scene's 3D pass and the walk of the prims it queued (world space) */
    PORT_PASS_SCENE3D_LATE, /* the second scene pass (scene_draw_3d_hudcam), drawn right after the first */
    PORT_PASS_HUD,          /* the 2D pass: prims are drawn at once in HUD units, x -320..320, y -240..240 */
} PortPass;

/* How a piece of the 2D layer is placed on a screen wider than 4:3. */
typedef enum PortAnchor {
    PORT_ANCHOR_CENTER,  /* in the middle, the 4:3 layout scaled to the screen's height; clipped to the 4:3 area */
    PORT_ANCHOR_LEFT,    /* the 4:3 layout's distance to the left screen edge is kept */
    PORT_ANCHOR_RIGHT,   /* the same for the right edge */
    PORT_ANCHOR_STRETCH, /* covers the whole screen (fades, solid fills, screen captures) */
    PORT_ANCHOR_TRACK,   /* like CENTER but not clipped: follows what the 3D camera shows (and is the state outside prims) */
} PortAnchor;

/* The 4:3 picture's share of the screen width while the widening is in effect (0.75 at 16:9), otherwise 1. Game-side visibility
 * tests against the 4:3 rectangle divide their limits by it (port_widescreen_game.c). */
float port_display_wide_factor(void);

/* Called once per frame by port_display_begin_frame. `wide`: display.aspect is wide; `hud_edges`: display.hud_anchor is edges. */
void port_display_gx_frame(int game_frame, int wide, int hud_edges);

void port_display_set_pass(PortPass pass);
PortPass port_display_pass(void);
void port_display_set_scene(int scene); /* the game's current scene id (g_sys.cur_scene), once per frame */

/* What the 2D layer knows about a prim before it is drawn (gxstate_host.c fills it). */
typedef struct PortHudPrim {
    float x0, y0, x1, y1; /* bounding box of its vertices, HUD units */
    int type;             /* GfxPrim type: 0-6 vertex list, 7 rectangle */
    int flags;
    int count;            /* vertices */
    int layers;           /* extra texture layers */
    int textured;
    int tex_w, tex_h, tex_fmt;
    int tex_kind;         /* 0 none, 1 file texture, 2 EFB copy (the snapshot and the scratch targets) */
    int pos_mtx;          /* position matrix index (0 view, 1 identity, 2 flipped) */
    const void* caller;   /* return address of the draw call */
    int track;            /* drawn over a 3D object (a battle target marker): follows the 3D view (TRACK), never in a group */
    int cursor;           /* a piece of the selection cursor (hud_draw_tile_cursor): it joins the window it is on and never joins two windows */
} PortHudPrim;

/* Brackets around the game's selection-cursor draw (port_widescreen_game.c): the prims submitted in between are pieces of the cursor.
 * Its pieces pulse (16 or 18 units, 7 frames of 20) and stick out of their window, so they may touch a neighbouring window for a few
 * frames: they must not make two windows one group (display.md, "Anchor changes", cause 4). */
void port_display_hud_cursor_begin(void);
void port_display_hud_cursor_end(void);
int port_display_hud_cursor_active(void);

/* Called around gfx_draw_prim for every prim drawn at once in a pass (anchoring applies to the HUD pass; the others are traced). */
void port_display_hud_prim_begin(const PortHudPrim* prim);
void port_display_hud_prim_end(void);

/*
 * The deferral of the HUD pass (port_hud_barrier.h). When port_display_hud_defer() is true gxstate_host.c keeps the prims
 * instead of drawing them; when a barrier comes it asks for the anchors of the n kept prims (port_display_hud_assign), then
 * draws each one after port_display_hud_apply(its anchor), and finally port_display_hud_apply(PORT_ANCHOR_TRACK).
 */
int port_display_hud_defer(void);
void port_display_hud_assign(const PortHudPrim* prims, int n, PortAnchor* out);
/* The anchor the HUD gave the window that covers the box (prim units: x -320..320 and y -240..240 down, the centre of the screen is the
 * origin) in the last frame that was drawn
 * (CENTER when nothing is anchored: 4:3, composed scenes, hud_anchor = center). For the mouse's menu layouts (port_mouse_ui.c). */
PortAnchor port_display_hud_anchor_at(float x0, float y0, float x1, float y1);
void port_display_hud_apply(PortAnchor anchor);
/* 1 when the six XF projection parameters `p` (m00, m03, m11, m13, m22, m23) are an orthographic projection this layer sent for
 * the HUD pass (one per anchor). Frame generation does not interpolate those (port_framegen.c, make_interp). */
int port_display_hud_projection(const float* p);
/* HUD passes that had anchored groups, the groups, the groups some of whose prims were drawn at another anchor than in the frame before,
 * and the prims kept at their previous anchor for a frame (port_display_gx.c, "One frame of patience"). */
void port_display_hud_stats(unsigned* passes, unsigned* clusters, unsigned* changes, unsigned* holds);

/* Forces an anchor for what is drawn until _end (per-call-site override of the rule: gxstate.c's own full-screen quads). */
void port_display_hud_force_begin(PortAnchor anchor);
void port_display_hud_force_end(void);

/* Widens a viewport of the game's 640x480 frame to whole pixels of a fb_w x fb_h framebuffer (left and top down, right and bottom up),
 * so that Aurora's float mapping leaves no unrendered strip at its edge (the shadow map's edge, port/docs/lighting.md). A viewport that
 * already lies on pixel borders is left as it is. For sub-viewports; port_GXSetViewport applies it. */
void port_display_snap_viewport(int fb_w, int fb_h, float* left, float* top, float* width, float* height);

/* An offscreen render pass of w x h logical pixels (the shadow map: its 512 rows do not fit the PC's 480-row EFB; port_gx_copy.c
 * starts and ends it, port/docs/lighting.md cause 6). While it is open, viewports and scissors map 1:1 to it. _end does nothing when
 * none is open; _end_stray closes one that is still open at the end of a frame (Aurora aborts on that) and logs it. */
void port_display_offscreen_begin(int w, int h);
void port_display_offscreen_end(void);
int port_display_offscreen_active(void);
void port_display_offscreen_end_stray(void);

/* A draw that is not a prim (a model's display list) happened: traced in PORT_TRACE_HUD frames. */
void port_display_note_draw(const char* what);

#ifdef __cplusplus
}
#endif

#endif
