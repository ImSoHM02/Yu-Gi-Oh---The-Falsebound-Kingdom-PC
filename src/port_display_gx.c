/*
 * Widescreen projections and HUD anchoring. See port_display_gx.h and port/docs/display.md.
 *
 * Geometry. With Aurora's STRETCH policy the game's 640x480 space is stretched over the window: one HUD unit is W/640 pixels
 * wide and H/480 pixels high. The 4:3 picture occupies a fraction a = (4/3) / (W/H) of the width (a = 0.75 at 16:9). A
 * projection's x row works on normalised device coordinates, so
 *     x_ndc' = s * x_ndc + t
 * with s = a keeps the aspect of everything drawn through it and t places it: 0 centres it, -(1 - a) pins its left edge to the
 * left screen edge, +(1 - a) its right edge to the right one. (perspective: m00 *= s, m02 = s * m02 - t; orthographic:
 * m00 *= s, m03 = s * m03 + t.)
 */
#include "port_display_gx.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <dolphin/gx.h>

#include "crash_handler.h"
#include "port_debug.h"
#include "port_hud_barrier.h"

extern int port_gx3d_active; /* gx3d_trace.c */
static int g_viewport_snap = 1; /* set from PORT_VIEWPORT_SNAP at the first frame: 0 turns the snapping of sub-viewports off (comparison) */
void port_gx3d_log(const char* fmt, ...);

/* port/include/dolphin/gx.h redirects these to the port_GX* functions below; here the real ones are needed. */
#undef GXSetProjection
#undef GXSetViewport
#undef GXSetScissor
#undef GXGetProjectionv
#undef GXBegin

/* ---- state ------------------------------------------------------------------------------------------------------- */

#define MAX_REC 2048
#define MAX_CLUSTERS 256

typedef struct Box {
    float x0, y0, x1, y1;
} Box;

typedef struct Cluster {
    Box b;
    PortAnchor anchor; /* what the rule decided for it */
    PortAnchor shown;  /* where most of its prims were drawn (differs from `anchor` for a frame while a change is held) */
    int changed;       /* some of its prims are drawn at another anchor than in the previous frame */
    int n; /* prims in it */
    const void* caller; /* the draw call of its first prim (trace) */
} Cluster;

int port_hud_pending; /* port_hud_barrier.h */

static struct {
    int wide;        /* setting: display.aspect is wide */
    int edges;       /* setting: display.hud_anchor is edges (otherwise the HUD stays centred) */
    int active;      /* the widening is in effect: wide, and the content framebuffer is wider than 4:3 */
    float a;         /* the 4:3 picture's share of the screen width while active */
    int fb_w, fb_h;  /* content framebuffer size in pixels */

    float base[4][4]; /* the projection as the game set it */
    GXProjectionType ptype;
    int have_proj;
    float vp[6];      /* the game's viewport (logical units) */
    int have_vp;
    int vp_full;      /* it covers the full width: this is a camera of the screen, not a render to a texture or a window */
    u32 sc[4];        /* the game's scissor (logical units) */
    int have_sc;
    int render_scissor_used; /* a render scissor was sent: scissors keep going out that way (send_scissor) */

    PortAnchor anchor; /* the HUD mapping in effect */
    int clip;          /* with it, drawing is clipped to the 4:3 area */

    PortPass pass;
    int scene;
    int frame;
    int forced;        /* a port_display_hud_force_begin is open */
    int cursor;        /* inside the game's selection-cursor draw (port_display_hud_cursor_begin) */
    int defer_all;     /* PORT_DEFER_HUD=1: defer the prims of the HUD pass even when nothing is anchored (a test of the deferral) */
    int off;           /* an offscreen pass is open (port_display_offscreen_begin): logical units are its pixels */
    int off_w, off_h;  /* its size */
} G = { .anchor = PORT_ANCHOR_TRACK };

static int trace_display(void)
{
    return port_debug(PORT_DBG_TRACE_DISPLAY); /* PORT_TRACE_DISPLAY, switchable in the menu (port_debug.h) */
}

/* ---- sending the corrected state to Aurora ---------------------------------------------------------------------- */

static void hud_map(float* s, float* t)
{
    switch (G.anchor) {
    case PORT_ANCHOR_LEFT:
        *s = G.a;
        *t = -(1.0f - G.a);
        break;
    case PORT_ANCHOR_RIGHT:
        *s = G.a;
        *t = 1.0f - G.a;
        break;
    case PORT_ANCHOR_STRETCH:
        *s = 1.0f;
        *t = 0.0f;
        break;
    default: /* CENTER, TRACK */
        *s = G.a;
        *t = 0.0f;
        break;
    }
}

/*
 * The orthographic projections this layer sent for the HUD pass (one per anchor: left, centre, right, stretch), as the six XF
 * parameters GXSetProjection writes (m00, m03, m11, m13, m22, m23). Frame generation pairs projections by their order in the tick;
 * the number of anchor changes differs from tick to tick, so it would interpolate one anchor's projection towards another's and
 * slide the HUD sideways in the in-between frames. It asks port_display_hud_projection and leaves these alone. A few distinct
 * values exist per window size; the table keeps the latest ones.
 */
#define HUD_PROJ_KEEP 16
static float g_hud_proj[HUD_PROJ_KEEP][6];
static int g_hud_proj_n, g_hud_proj_next;

static void note_hud_projection(const float m[4][4])
{
    float p[6];
    int i;

    p[0] = m[0][0], p[1] = m[0][3], p[2] = m[1][1], p[3] = m[1][3], p[4] = m[2][2], p[5] = m[2][3];
    for (i = 0; i < g_hud_proj_n; i++) {
        if (memcmp(g_hud_proj[i], p, sizeof(p)) == 0) {
            return;
        }
    }
    memcpy(g_hud_proj[g_hud_proj_next], p, sizeof(p));
    g_hud_proj_next = (g_hud_proj_next + 1) % HUD_PROJ_KEEP;
    if (g_hud_proj_n < HUD_PROJ_KEEP) {
        g_hud_proj_n++;
    }
}

int port_display_hud_projection(const float* p)
{
    int i;

    for (i = 0; i < g_hud_proj_n; i++) {
        if (memcmp(g_hud_proj[i], p, sizeof(g_hud_proj[i])) == 0) {
            return 1;
        }
    }
    return 0;
}

static void send_projection(void)
{
    float m[4][4];
    float s = 1.0f, t = 0.0f;

    if (!G.have_proj) {
        return;
    }
    memcpy(m, G.base, sizeof(m));
    if (G.active && G.vp_full) {
        if (G.ptype == GX_PERSPECTIVE) {
            /* a quad of the 3D passes that covers the whole 4:3 view (+-8283 at the far plane) must cover the wider view too:
             * it is drawn with the camera as the game set it */
            s = G.anchor == PORT_ANCHOR_STRETCH ? 1.0f : G.a;
        } else {
            hud_map(&s, &t);
        }
    }
    if (s != 1.0f || t != 0.0f) {
        if (G.ptype == GX_PERSPECTIVE) {
            m[0][0] *= s;
            m[0][2] = m[0][2] * s - t;
        } else {
            m[0][0] *= s;
            m[0][3] = m[0][3] * s + t;
        }
    }
    if (G.ptype == GX_ORTHOGRAPHIC && G.pass == PORT_PASS_HUD) {
        note_hud_projection(m);
    }
    GXSetProjection(m, G.ptype);
}

static void send_scissor(void)
{
    if (!G.have_sc) {
        return;
    }
    /* Aurora drops a GXSetScissor whose register value did not change, so a render scissor that overrode it (the clip below)
     * would stay in force: once this layer has sent one, every scissor goes out as a render scissor, mapped as Aurora maps a
     * logical one (scale by the content framebuffer over 640x480, round outwards). The logical call still goes out first so
     * that Aurora's own state (the copy source rectangles) follows the game. */
    GXSetScissor(G.sc[0], G.sc[1], G.sc[2], G.sc[3]);
    if (G.active || G.render_scissor_used) {
        /* in an offscreen pass Aurora maps logical units 1:1 to its target, and so does this */
        int lim_w = G.off ? G.off_w : G.fb_w, lim_h = G.off ? G.off_h : G.fb_h;
        float sx = G.off ? 1.0f : (float)G.fb_w / 640.0f, sy = G.off ? 1.0f : (float)G.fb_h / 480.0f;
        float x0 = floorf((float)G.sc[0] * sx), x1 = ceilf((float)(G.sc[0] + G.sc[2]) * sx);
        float y0 = floorf((float)G.sc[1] * sy), y1 = ceilf((float)(G.sc[1] + G.sc[3]) * sy);

        if (G.active && G.clip && G.vp_full && G.ptype == GX_ORTHOGRAPHIC) {
            /* held to the 4:3 area */
            float band0 = floorf((float)G.fb_w * (1.0f - G.a) * 0.5f + 0.5f);
            float band1 = (float)G.fb_w - band0;

            x0 = x0 < band0 ? band0 : x0;
            x1 = x1 > band1 ? band1 : x1;
        }
        x1 = x1 > (float)lim_w ? (float)lim_w : x1;
        y1 = y1 > (float)lim_h ? (float)lim_h : y1;
        if (x1 < x0) {
            x1 = x0;
        }
        if (y1 < y0) {
            y1 = y0;
        }
        GXSetScissorRender((u32)x0, (u32)y0, (u32)(x1 - x0), (u32)(y1 - y0));
        G.render_scissor_used = 1;
    }
}

static void set_hud_mapping(PortAnchor anchor, int clip)
{
    if (anchor == G.anchor && clip == G.clip) {
        return;
    }
    G.anchor = anchor;
    G.clip = clip;
    if (G.active) {
        send_projection();
        send_scissor();
    }
}

/* ---- the shims ------------------------------------------------------------------------------------------------------ */

void port_GXSetProjection(f32 mtx[4][4], GXProjectionType type)
{
    port_hud_barrier();
    memcpy(G.base, mtx, sizeof(G.base));
    G.ptype = type;
    G.have_proj = 1;
    if (G.active) {
        send_projection();
        send_scissor(); /* the projection is the last call of a camera set-up: the clip state follows it */
    } else {
        GXSetProjection(mtx, type);
    }
}

/*
 * A sub-viewport (the shadow map pass: 0 0 512 512, the model previews) is mapped by Aurora from the 640x480 logical frame to the
 * framebuffer by a float scale, so at a framebuffer size whose scale is not exact, its edges fall between pixels. The viewport
 * then ends part of a pixel before the scissor and the copy rectangle (which Aurora rounds outwards): the last pixel column and
 * row of what the pass draws is never covered. For the shadow map that strip is the edge of the texture, which every receiver
 * outside the map's frustum samples (clamp to edge): it stayed black (in shadow), and the scenery of the battle arenas beyond the
 * map came out solid black at 1366x768, 853x480, 1706x960, 3413x1920 (4x internal resolution at 16:9) and so on
 * (port/docs/lighting.md, "Shadow map edge"). The viewport is therefore widened to whole physical pixels before it goes to Aurora:
 * the left and top edges down, the right and bottom edges up. A viewport that already lies on pixel borders (every size whose
 * scale is exact: 1280x720, 1920x1080, a 4:3 window of 1280x960, ...) is passed on unchanged.
 */
void port_display_snap_viewport(int fb_w, int fb_h, f32* left, f32* top, f32* width, f32* height)
{
    float sx, sy, l, t, r, b;

    if (fb_w <= 0 || fb_h <= 0) {
        return;
    }
    sx = (float)fb_w / 640.0f;
    sy = (float)fb_h / 480.0f;
    l = floorf(*left * sx + 0.001f);
    t = floorf(*top * sy + 0.001f);
    r = ceilf((*left + *width) * sx - 0.001f);
    b = ceilf((*top + *height) * sy - 0.001f);
    *left = l / sx;
    *top = t / sy;
    *width = (r - l) / sx;
    *height = (b - t) / sy;
}

static void snap_viewport(f32* left, f32* top, f32* width, f32* height)
{
    if (g_viewport_snap != 0 && !G.off) { /* an offscreen pass has no scale: its viewports are whole pixels already */
        port_display_snap_viewport(G.fb_w, G.fb_h, left, top, width, height);
    }
}

void port_GXSetViewport(f32 left, f32 top, f32 width, f32 height, f32 nearz, f32 farz)
{
    int full = width >= 600.0f && left <= 20.0f;

    port_hud_barrier();
    G.vp[0] = left, G.vp[1] = top, G.vp[2] = width, G.vp[3] = height, G.vp[4] = nearz, G.vp[5] = farz;
    G.have_vp = 1;
    if (trace_display() && !full) {
        static float seen[8][4];
        static int n;
        int i, known = 0;

        for (i = 0; i < n; i++) {
            known |= seen[i][0] == left && seen[i][1] == top && seen[i][2] == width && seen[i][3] == height;
        }
        if (!known && n < 8) {
            seen[n][0] = left, seen[n][1] = top, seen[n][2] = width, seen[n][3] = height;
            n++;
            printf("[display] sub-viewport %g %g %g %g (frame %d, pass %d, scene %d)\n", left, top, width, height, G.frame,
                   (int)G.pass, G.scene);
        }
    }
    if (!full) {
        snap_viewport(&left, &top, &width, &height);
    }
    GXSetViewport(left, top, width, height, nearz, farz);
    if (full != G.vp_full) {
        G.vp_full = full;
        if (G.active) {
            send_projection();
            send_scissor();
        }
    }
    G.vp_full = full;
}

void port_GXSetScissor(u32 left, u32 top, u32 width, u32 height)
{
    port_hud_barrier();
    if (port_gx3d_active) {
        port_gx3d_log("GXSetScissor %u %u %u %u", left, top, width, height);
    }
    G.sc[0] = left, G.sc[1] = top, G.sc[2] = width, G.sc[3] = height;
    G.have_sc = 1;
    send_scissor();
}

/*
 * The offscreen pass (port/docs/lighting.md cause 6). The console's EFB has 528 rows; the PC's is the window's 640x480 frame, so a
 * pass that draws below row 480 (the shadow map: viewport, scissor and copy 0 0 512 512) lost its bottom 32 rows, and Aurora,
 * which clamps the copy rectangle to the frame, stretched the 480 rows it had over the 512 of the texture: the shadows were
 * displaced by up to 6 % of the map, and the map's bottom edge held caster pixels, which every receiver beyond it samples (clamp to
 * edge) as long streaks. port_gx_copy.c opens such a pass in a framebuffer of its own (Aurora's GXCreateFrameBuffer) and closes it
 * at the copy that clears it. It is drawn at the console's size: Aurora maps logical units 1:1 in an offscreen framebuffer.
 */
void port_display_offscreen_begin(int w, int h)
{
    if (w <= 0 || h <= 0) {
        return;
    }
    port_hud_barrier();
    if (G.off) {
        GXRestoreFrameBuffer();
    }
    GXCreateFrameBuffer((u32)w, (u32)h);
    G.off = 1;
    G.off_w = w;
    G.off_h = h;
    if (trace_display()) {
        printf("[display] offscreen pass %dx%d (frame %d)\n", w, h, G.frame);
    }
}

void port_display_offscreen_end(void)
{
    if (!G.off) {
        return;
    }
    port_hud_barrier();
    GXRestoreFrameBuffer();
    G.off = 0;
}

int port_display_offscreen_active(void)
{
    return G.off;
}

void port_display_offscreen_end_stray(void)
{
    static int logged;

    if (G.off) {
        if (!logged) {
            logged = 1;
            printf("[display] an offscreen pass (%dx%d) was still open at the end of frame %d: closed\n", G.off_w, G.off_h, G.frame);
        }
        port_display_offscreen_end();
    }
}

/* Every draw of the game that is not a prim of the 2D layer starts with GXBegin: it must come after the prims waiting. */
void port_GXBegin(GXPrimitive type, GXVtxFmt fmt, u16 nverts)
{
    port_hud_barrier();
    if (port_gx3d_active) {
        port_gx3d_log("GXBegin type %d fmt %d n %u", (int)type, (int)fmt, (unsigned)nverts);
    }
    GXBegin(type, fmt, nverts);
}

/* The game reads its own projection back (camera.c cam_get_projection_mtx44, for the effect modules): give it what it set. */
void port_GXGetProjectionv(f32* p)
{
    if (!G.have_proj) {
        GXGetProjectionv(p);
        return;
    }
    p[0] = G.ptype == GX_PERSPECTIVE ? 0.0f : 1.0f;
    p[1] = G.base[0][0];
    p[2] = G.ptype == GX_PERSPECTIVE ? G.base[0][2] : G.base[0][3];
    p[3] = G.base[1][1];
    p[4] = G.ptype == GX_PERSPECTIVE ? G.base[1][2] : G.base[1][3];
    p[5] = G.base[2][2];
    p[6] = G.base[2][3];
}

float port_display_wide_factor(void)
{
    return G.active ? G.a : 1.0f;
}

/* ---- per frame -------------------------------------------------------------------------------------------------------- */

void port_display_gx_frame(int game_frame, int wide, int hud_edges)
{
    u32 w = 0, h = 0;
    int was_active = G.active;

    if (g_viewport_snap == 1 && game_frame == 0) {
        const char* v = getenv("PORT_VIEWPORT_SNAP");

        g_viewport_snap = !(v != NULL && v[0] == '0');
    }
    G.frame = game_frame;
    G.wide = wide;
    G.edges = hud_edges;
    AuroraGetRenderSize(&w, &h);
    G.fb_w = (int)w;
    G.fb_h = (int)h;
    G.active = wide && w != 0 && h != 0 && (float)w / (float)h > 4.0f / 3.0f + 0.01f;
    G.a = G.active ? (4.0f / 3.0f) * (float)h / (float)w : 1.0f;
    if (G.active != was_active && trace_display()) {
        printf("[display] widescreen correction %s (framebuffer %ux%u, 4:3 share %.3f)\n", G.active ? "on" : "off", w, h,
               (double)G.a);
    }
    G.defer_all = port_debug(PORT_DBG_DEFER_HUD) ? 1 : -1; /* read at the start of every frame: the menu can switch it */
}

/* ---- the HUD rule ----------------------------------------------------------------------------------------------------- */

/*
 * Every prim of the HUD pass gets an anchor. Three things decide it, in this order:
 *   1. Solid fills that cover the width (fades, letterbox bars) and screen captures stretch over the whole screen; a low
 *      resolution full-screen texture (the title's vignette) is a fill too.
 *   2. A full-screen *picture* (a 640x480 texture: the backdrop of a menu or of a story scene) keeps its aspect and sits in the
 *      middle. A screen that has one is composed for it: everything else on that screen stays in the middle too (the frames,
 *      text and 3D previews were laid out against the picture), while fades still cover the whole screen.
 *   3. Everything else is anchored as a group. Prims that overlap or touch form a cluster (a window frame, its text and its
 *      icons; the pieces of the logo): the cluster's bounding box decides, and all its prims get the same anchor. A cluster
 *      whose centre is in the left third sticks to the left edge, one in the right third to the right edge, the rest stays
 *      centred; a cluster almost as wide as the screen stays centred.
 * display.hud_anchor = center skips step 3 (everything centred). Scenes that are one 4:3 composition (scene_composed) skip it
 * too. Step 3 needs the whole pass in view, so on a widescreen display gxstate_host.c keeps the prims of the HUD pass and draws
 * them together (port_display_hud_defer, _assign, _apply; port_hud_barrier.h says what flushes them early).
 */
static int g_hud_index; /* prims of the current HUD pass so far (trace) */

/* The clusters (box in HUD units, anchor) of the HUD pass being drawn and of the one before it: the mouse asks where a window of
 * the last drawn frame ended up (port_display_hud_anchor_at). */
static Cluster g_pass_now[MAX_CLUSTERS], g_pass_last[MAX_CLUSTERS];
static int g_pass_now_n, g_pass_last_n;

typedef enum Kind {
    KIND_NORMAL,
    KIND_FILL,    /* covers the screen: stretches */
    KIND_PICTURE, /* full-screen picture: keeps its aspect, centred, and makes the screen composed */
} Kind;

static Kind prim_kind(const PortHudPrim* p, const char** why)
{
    float w = p->x1 - p->x0, h = p->y1 - p->y0;

    if (!p->textured && w >= 600.0f) {
        *why = "solid fill";
        return KIND_FILL;
    }
    if (p->tex_kind == 2 && w >= 600.0f && h >= 440.0f) {
        *why = "screen capture";
        return KIND_FILL;
    }
    if (p->textured && w >= 600.0f && h >= 440.0f) {
        if (p->tex_w >= 600) {
            *why = "picture";
            return KIND_PICTURE;
        }
        *why = "overlay"; /* a low-resolution full-screen texture (a vignette): meant to cover */
        return KIND_FILL;
    }
    *why = "-";
    return KIND_NORMAL;
}

static int boxes_touch(const Box* a, const Box* b, float margin)
{
    return a->x0 <= b->x1 + margin && b->x0 <= a->x1 + margin && a->y0 <= b->y1 + margin && b->y0 <= a->y1 + margin;
}

static float overlap_area(const Box* a, const Box* b)
{
    float w = fminf(a->x1, b->x1) - fmaxf(a->x0, b->x0);
    float h = fminf(a->y1, b->y1) - fmaxf(a->y0, b->y0);

    return w > 0.0f && h > 0.0f ? w * h : 0.0f;
}

static PortAnchor anchor_rule(const Box* b, int previous)
{
    float w = b->x1 - b->x0, cx = (b->x0 + b->x1) * 0.5f;
    float left_edge = previous == PORT_ANCHOR_LEFT ? -80.0f : -110.0f; /* a little hysteresis for windows that slide */
    float right_edge = previous == PORT_ANCHOR_RIGHT ? 80.0f : 110.0f;

    if (w > 540.0f) {
        return PORT_ANCHOR_CENTER;
    }
    if (cx < left_edge) {
        return PORT_ANCHOR_LEFT;
    }
    if (cx > right_edge) {
        return PORT_ANCHOR_RIGHT;
    }
    return PORT_ANCHOR_CENTER;
}

/*
 * Scenes whose HUD is laid out as one 4:3 composition: the card menu (the team editor places 3D previews of monsters inside
 * its frames, and the 3D camera knows nothing about them), and the story and event scenes (portrait frame, text and picture
 * belong together). Their HUD stays in the middle, as if on a 4:3 screen; fades and screen captures still cover the screen.
 */
static int scene_composed(int scene)
{
    return scene == 1 || scene == 2 || scene == 5;
}

static const char* anchor_name(PortAnchor a)
{
    static const char* const names[] = { "center", "left", "right", "stretch", "track" };

    return names[a];
}

static int g_parent[MAX_REC];
static Box g_box[MAX_REC];
static const void* g_box_caller[MAX_REC];
static u8 g_box_cursor[MAX_REC]; /* the box is a piece of the selection cursor */

static int uf_find(int i)
{
    while (g_parent[i] != i) {
        g_parent[i] = g_parent[g_parent[i]];
        i = g_parent[i];
    }
    return i;
}

static int cmp_x0(const void* pa, const void* pb)
{
    float a = g_box[*(const int*)pa].x0, b = g_box[*(const int*)pb].x0;

    return a < b ? -1 : (a > b ? 1 : 0);
}

/*
 * A piece of the selection cursor (box c) belongs to the window it is on: the one whose prims it overlaps most (when it overlaps none,
 * the nearest one within the touch margin). It is attached to that window's group and never joins two groups to each other: its
 * pieces pulse between 16 and 18 units for 7 frames of every 20 and stick out of their window, so in some layouts one comes within
 * the margin of the window next to its own for a few frames (the REPLENISH and HEALING screens), and as a bridge it made the two
 * windows one group, wider than 540 units, that was drawn in the middle for those frames.
 */
static void attach_cursor(int c, int nbox)
{
    int best = -1, j;
    float best_area = -1.0f, best_gap = 0.0f;

    for (j = 0; j < nbox; j++) {
        float area, gap;

        if (g_box_cursor[j] || !boxes_touch(&g_box[c], &g_box[j], 2.0f)) {
            continue;
        }
        area = overlap_area(&g_box[c], &g_box[j]);
        gap = fmaxf(0.0f, fmaxf(g_box[j].x0 - g_box[c].x1, g_box[c].x0 - g_box[j].x1)) +
              fmaxf(0.0f, fmaxf(g_box[j].y0 - g_box[c].y1, g_box[c].y0 - g_box[j].y1));
        if (area > best_area || (area == best_area && gap < best_gap)) {
            best_area = area;
            best_gap = gap;
            best = j;
        }
    }
    if (best >= 0) {
        g_parent[c] = uf_find(best);
    }
}

static int g_trace_hud_first = -2, g_trace_hud_last = -2; /* PORT_TRACE_HUD=<frame>[-<last>], or the menu's button */

static int trace_hud_frame(void)
{
    if (g_trace_hud_first == -2) {
        const char* v = getenv("PORT_TRACE_HUD");

        g_trace_hud_first = g_trace_hud_last = -1;
        if (v != NULL && v[0] != '\0') {
            char* end;

            g_trace_hud_first = (int)strtol(v, &end, 10);
            g_trace_hud_last = *end == '-' ? (int)strtol(end + 1, NULL, 10) : g_trace_hud_first;
        }
    }
    return g_trace_hud_first >= 0 && G.frame >= g_trace_hud_first && G.frame <= g_trace_hud_last;
}

/* The Developer tab's "trace the next frames" button (needs the PDB next to the exe for the names of the callers). */
void port_display_trace_hud_frames(int first, int last)
{
    g_trace_hud_first = first;
    g_trace_hud_last = last;
}

static void trace_prim_line(const PortHudPrim* p, PortAnchor anchor, const char* why)
{
    char caller[96];

    port_symbol_name(p->caller, caller, (int)sizeof(caller));
    printf("[hud] f%d p%d #%d type %d (%.1f,%.1f)-(%.1f,%.1f) w%.1f h%.1f n%d L%d  tex %s %dx%d fmt %d mtx %d flags %05X -> %s (%s) from %s\n",
           G.frame, (int)G.pass, g_hud_index, p->type, p->x0, p->y0, p->x1, p->y1, p->x1 - p->x0, p->y1 - p->y0, p->count,
           p->layers, p->tex_kind == 0 ? "-" : (p->tex_kind == 2 ? "efb" : "file"), p->tex_w, p->tex_h, p->tex_fmt, p->pos_mtx,
           (unsigned)p->flags, G.pass == PORT_PASS_HUD ? anchor_name(anchor) : "-", why, caller);
    g_hud_index++;
}

int port_display_hud_defer(void)
{
    if (G.pass != PORT_PASS_HUD || G.forced) {
        return 0;
    }
    return (G.active && G.edges && !scene_composed(G.scene)) || G.defer_all > 0;
}

/*
 * One frame of patience. The rule decides from the boxes of one frame, so a frame in which two windows touch while one of them
 * opens or closes (the map's menus: a text window growing into its neighbour), or an icon blinks at a window's edge, gives a group
 * whose box is different for that frame only: it was drawn at another anchor for one frame and jumped back (measured in the map's
 * menus). So each prim remembers where it was drawn: the prim of the previous HUD pass whose box matches it best (the HUD's prims stay
 * where they are or move a little; their identity is their place). When the rule gives most of a group's remembered prims an anchor
 * that is new for them (neither where they were drawn nor what the rule proposed for them the frame before), the group waits a frame:
 * each prim is drawn where it was, a prim new on the screen goes with the nearest remembered prim of its group (so a merged group falls
 * apart into its old windows, and a group that moves moves whole: deciding prim by prim tore sliding menu entries). A real change (a
 * window slid across a third) is therefore drawn one frame (33 ms) later, a change that lasts one frame is never drawn; a group with no
 * remembered prim (new on the screen) takes the rule at once.
 */
typedef struct PrimMemo {
    Box b;
    u8 shown;    /* the anchor it was drawn at */
    u8 proposed; /* the anchor the rule gave it */
} PrimMemo;

static PrimMemo g_memo[2][MAX_REC]; /* [g_memo_cur] this pass, the other one the previous pass */
static int g_memo_n[2];
static int g_memo_cur;

static Box grown(const Box* b)
{
    Box g = { b->x0 - 1.0f, b->y0 - 1.0f, b->x1 + 1.0f, b->y1 + 1.0f }; /* lines have no height */

    return g;
}

static const PrimMemo* memo_match(const Box* box)
{
    const PrimMemo* prev = g_memo[g_memo_cur ^ 1];
    const PrimMemo* best = NULL;
    Box b = grown(box);
    float area = (b.x1 - b.x0) * (b.y1 - b.y0), best_iou = 0.3f; /* at least 30 percent intersection over union */
    int i;

    for (i = 0; i < g_memo_n[g_memo_cur ^ 1]; i++) {
        Box q = grown(&prev[i].b);
        float o = overlap_area(&b, &q), iou;

        if (o <= 0.0f) {
            continue;
        }
        iou = o / (area + (q.x1 - q.x0) * (q.y1 - q.y0) - o);
        if (iou > best_iou) {
            best_iou = iou;
            best = &prev[i];
        }
    }
    return best;
}

/*
 * Anchor changes: groups of which some prims are drawn at another anchor (left, centre or right) than in the previous frame: they moved
 * sideways on the screen by 320 / a - 320 units at once. Counted always (port_display_hud_stats), printed with PORT_TRACE_HUD_ANCHOR. A
 * window that slides across a third changes once, legitimately; an item that changes back and forth is the jitter of
 * port/docs/known-issues.md. Holds are the prims kept at their previous anchor for a frame.
 */
static unsigned g_stat_passes, g_stat_clusters, g_stat_changes, g_stat_holds;

static void note_anchor_changes(const Cluster* next, int next_n)
{
    int i;

    g_stat_clusters += (unsigned)next_n;
    for (i = 0; i < next_n; i++) {
        if (!next[i].changed) {
            continue;
        }
        g_stat_changes++;
        if (port_debug(PORT_DBG_TRACE_HUD_ANCHOR)) {
            char caller[96];

            port_symbol_name(next[i].caller, caller, (int)sizeof(caller));
            printf("[hud-anchor] f%d scene %d: group (%.1f,%.1f)-(%.1f,%.1f) n%d drawn %s (rule %s), changed from the previous frame; first prim from %s\n",
                   G.frame, G.scene, next[i].b.x0, next[i].b.y0, next[i].b.x1, next[i].b.y1, next[i].n, anchor_name(next[i].shown),
                   anchor_name(next[i].anchor), caller);
        }
    }
    if (trace_hud_frame()) {
        for (i = 0; i < next_n; i++) {
            printf("[hud] f%d group (%.1f,%.1f)-(%.1f,%.1f) w%.1f centre %.1f n%d -> %s (rule %s)\n", G.frame, next[i].b.x0, next[i].b.y0,
                   next[i].b.x1, next[i].b.y1, next[i].b.x1 - next[i].b.x0, (next[i].b.x0 + next[i].b.x1) * 0.5f, next[i].n,
                   anchor_name(next[i].shown), anchor_name(next[i].anchor));
        }
    }
}

/* HUD passes with anchored groups, groups, and anchor changes from one pass to the next (for the exit summary and the self test). */
void port_display_hud_stats(unsigned* passes, unsigned* clusters, unsigned* changes, unsigned* holds)
{
    *passes = g_stat_passes;
    *clusters = g_stat_clusters;
    *changes = g_stat_changes;
    *holds = g_stat_holds;
}

/* Anchors for the n prims of a batch (see the rule above). */
void port_display_hud_assign(const PortHudPrim* prims, int n, PortAnchor* out)
{
    static int order[MAX_REC];
    static int root_to_cluster[MAX_REC];
    static Cluster next[MAX_CLUSTERS];
    static int box_of[MAX_REC]; /* batch index -> box index, or -1 */
    static const char* why[MAX_REC];
    static int votes[MAX_CLUSTERS][3]; /* prims of a cluster drawn centre, left, right */
    static int matched[MAX_CLUSTERS], accept[MAX_CLUSTERS]; /* prims of a cluster that were on the screen; those for which the rule's anchor is not new */
    static const PrimMemo* was[MAX_REC];
    int nbox = 0, next_n = 0, picture = 0;
    int i, j;

    if (n > MAX_REC) {
        n = MAX_REC; /* gxstate_host.c flushes before this */
    }
    for (i = 0; i < n; i++) {
        Kind k = prim_kind(&prims[i], &why[i]);

        box_of[i] = -1;
        if (prims[i].track) {
            /* placed over a 3D object by the game's own projection (focal length 633: the centre mapping): it follows the widened 3D
             * view, so it is not anchored and not grouped (it moves with the camera and would change its group's anchor) */
            out[i] = PORT_ANCHOR_TRACK;
            why[i] = "over a 3D object";
        } else if (k == KIND_FILL) {
            out[i] = PORT_ANCHOR_STRETCH;
        } else if (k == KIND_PICTURE) {
            out[i] = PORT_ANCHOR_CENTER;
            picture = 1;
        } else {
            out[i] = PORT_ANCHOR_CENTER;
            box_of[i] = nbox;
            g_box[nbox].x0 = prims[i].x0, g_box[nbox].y0 = prims[i].y0;
            g_box[nbox].x1 = prims[i].x1, g_box[nbox].y1 = prims[i].y1;
            g_box_caller[nbox] = prims[i].caller;
            g_box_cursor[nbox] = prims[i].cursor != 0;
            nbox++;
        }
    }
    if (!G.edges || picture || scene_composed(G.scene)) {
        for (i = 0; i < n; i++) {
            if (box_of[i] >= 0) {
                why[i] = !G.edges ? "hud centered" : "composed screen";
            }
            if (prims[i].track) {
                out[i] = PORT_ANCHOR_CENTER; /* as everything else on a centred screen */
            }
        }
    } else {
        for (i = 0; i < nbox; i++) {
            g_parent[i] = i;
            order[i] = i;
        }
        qsort(order, (size_t)nbox, sizeof(order[0]), cmp_x0);
        for (i = 0; i < nbox; i++) {
            const Box* a = &g_box[order[i]];

            for (j = i + 1; j < nbox; j++) {
                const Box* b = &g_box[order[j]];

                if (b->x0 > a->x1 + 2.0f) {
                    break; /* sorted by x0: nothing further to the right can touch a */
                }
                if (!g_box_cursor[order[i]] && !g_box_cursor[order[j]] && boxes_touch(a, b, 2.0f)) {
                    int ra = uf_find(order[i]), rb = uf_find(order[j]);

                    if (ra != rb) {
                        g_parent[rb] = ra;
                    }
                }
            }
        }
        for (i = 0; i < nbox; i++) {
            if (g_box_cursor[i]) {
                attach_cursor(i, nbox);
            }
        }
        for (i = 0; i < nbox; i++) {
            root_to_cluster[i] = -1;
        }
        for (j = 0; j < 2; j++) { /* the windows' own prims first, then the pieces of the cursor (they do not change a window's box) */
            for (i = 0; i < nbox; i++) {
                int r = uf_find(i);
                Cluster* c;

                if (g_box_cursor[i] != j) {
                    continue;
                }
                if (root_to_cluster[r] < 0) {
                    if (next_n >= MAX_CLUSTERS) {
                        continue;
                    }
                    root_to_cluster[r] = next_n;
                    next[next_n].b = g_box[i];
                    next[next_n].n = 1;
                    next[next_n].caller = g_box_caller[i];
                    next_n++;
                    continue;
                }
                c = &next[root_to_cluster[r]];
                c->n++;
                if (j == 0) {
                    c->b.x0 = fminf(c->b.x0, g_box[i].x0);
                    c->b.y0 = fminf(c->b.y0, g_box[i].y0);
                    c->b.x1 = fmaxf(c->b.x1, g_box[i].x1);
                    c->b.y1 = fmaxf(c->b.y1, g_box[i].y1);
                }
            }
        }
        for (i = 0; i < next_n; i++) {
            int previous = -1;
            float best = 0.0f;

            for (j = 0; j < g_pass_last_n; j++) { /* the same window in the previous frame: a little hysteresis */
                float o = overlap_area(&next[i].b, &g_pass_last[j].b);

                if (o > best) {
                    best = o;
                    previous = (int)g_pass_last[j].anchor;
                }
            }
            next[i].anchor = anchor_rule(&next[i].b, previous);
            next[i].changed = 0;
            votes[i][0] = votes[i][1] = votes[i][2] = 0;
            matched[i] = accept[i] = 0;
        }
        /* where each prim was drawn in the previous frame, and whether its group may take the rule's anchor now */
        for (i = 0; i < n; i++) {
            was[i] = NULL;
            if (box_of[i] >= 0) {
                int c = root_to_cluster[uf_find(box_of[i])];

                was[i] = memo_match(&g_box[box_of[i]]);
                if (c >= 0 && was[i] != NULL) {
                    matched[c]++;
                    accept[c] += next[c].anchor == (PortAnchor)was[i]->shown || next[c].anchor == (PortAnchor)was[i]->proposed;
                }
            }
        }
        for (i = 0; i < n; i++) {
            if (box_of[i] >= 0) {
                const Box* b = &g_box[box_of[i]];
                int c = root_to_cluster[uf_find(box_of[i])];
                PortAnchor rule, shown;

                if (c >= 0) {
                    rule = next[c].anchor;
                    why[i] = prims[i].cursor ? "cluster (cursor)" : "cluster";
                } else {
                    rule = anchor_rule(b, -1);
                    why[i] = "too many clusters";
                }
                shown = rule;
                if (c >= 0 && matched[c] > 0 && accept[c] * 2 < matched[c]) {
                    /* the rule changed its mind for most of this group this frame: every prim stays where it was drawn (a prim new
                     * on the screen goes with the nearest prim of its group that was there) and the group waits for a second frame */
                    const PrimMemo* from = was[i];

                    if (from == NULL) {
                        float best = 1e30f;

                        for (j = 0; j < n; j++) {
                            if (was[j] != NULL && box_of[j] >= 0 && root_to_cluster[uf_find(box_of[j])] == c) {
                                const Box* q = &g_box[box_of[j]];
                                float dx = fmaxf(0.0f, fmaxf(q->x0 - b->x1, b->x0 - q->x1));
                                float dy = fmaxf(0.0f, fmaxf(q->y0 - b->y1, b->y0 - q->y1));

                                if (dx + dy < best) {
                                    best = dx + dy;
                                    from = was[j];
                                }
                            }
                        }
                    }
                    if (from != NULL) {
                        shown = (PortAnchor)from->shown;
                        why[i] = "held one frame";
                        g_stat_holds += shown != rule;
                    }
                }
                out[i] = shown;
                if (c >= 0) {
                    votes[c][shown == PORT_ANCHOR_LEFT ? 1 : (shown == PORT_ANCHOR_RIGHT ? 2 : 0)]++;
                    next[c].changed |= was[i] != NULL && shown != (PortAnchor)was[i]->shown;
                }
                if (g_memo_n[g_memo_cur] < MAX_REC) {
                    PrimMemo* m = &g_memo[g_memo_cur][g_memo_n[g_memo_cur]++];

                    m->b = *b;
                    m->shown = (u8)shown;
                    m->proposed = (u8)rule;
                }
            }
        }
        for (i = 0; i < next_n; i++) {
            next[i].shown = votes[i][1] > votes[i][0] && votes[i][1] >= votes[i][2]
                                ? PORT_ANCHOR_LEFT
                                : (votes[i][2] > votes[i][0] && votes[i][2] > votes[i][1] ? PORT_ANCHOR_RIGHT : PORT_ANCHOR_CENTER);
        }
        note_anchor_changes(next, next_n);
        for (i = 0; i < next_n && g_pass_now_n < MAX_CLUSTERS; i++) {
            g_pass_now[g_pass_now_n++] = next[i];
        }
    }
    if (trace_hud_frame()) {
        for (i = 0; i < n; i++) {
            trace_prim_line(&prims[i], out[i], why[i]);
        }
    }
}

/*
 * Where the HUD placed a window of the last frame that was drawn: the anchor of the cluster that overlaps the box (prim units: x
 * -320..320 and y -240..240 down, as prims have them) the most. Everything that is not in an anchored cluster is in the middle.
 */
PortAnchor port_display_hud_anchor_at(float x0, float y0, float x1, float y1)
{
    Box b = { x0, y0, x1, y1 };
    float best = 0.0f;
    PortAnchor anchor = PORT_ANCHOR_CENTER;
    int i;

    if (!G.active || !G.edges || scene_composed(G.scene)) {
        return PORT_ANCHOR_CENTER;
    }
    for (i = 0; i < g_pass_last_n; i++) {
        float o = overlap_area(&b, &g_pass_last[i].b);

        if (o > best) {
            best = o;
            anchor = g_pass_last[i].shown;
        }
    }
    return anchor;
}

void port_display_hud_apply(PortAnchor anchor)
{
    if (G.active) {
        set_hud_mapping(anchor, anchor == PORT_ANCHOR_CENTER);
    }
}

/* ---- passes and prims ---------------------------------------------------------------------------------------- */

void port_display_set_scene(int scene)
{
    if (scene != G.scene) {
        g_memo_n[0] = g_memo_n[1] = 0; /* a new screen: nothing to keep */
    }
    G.scene = scene;
}

PortPass port_display_pass(void)
{
    return G.pass;
}

void port_display_set_pass(PortPass pass)
{
    port_hud_barrier(); /* prims still waiting belong to the pass that is ending */
    G.pass = pass;
    if (pass == PORT_PASS_HUD) {
        g_hud_index = 0;
        g_stat_passes += g_pass_now_n > 0;
        memcpy(g_pass_last, g_pass_now, sizeof(g_pass_now[0]) * (size_t)g_pass_now_n);
        g_pass_last_n = g_pass_now_n;
        g_pass_now_n = 0;
        g_memo_cur ^= 1;
        g_memo_n[g_memo_cur] = 0;
    }
    set_hud_mapping(PORT_ANCHOR_TRACK, 0);
}

/* PORT_TRACE_BIGPRIMS=1: every distinct screen-sized or very wide prim, once (scene, caller, texture, flags). */
static void trace_big_prim(const PortHudPrim* p)
{
    static unsigned long long seen[256];
    static int seen_count;
    unsigned long long sig;
    int i;

    if (!port_debug(PORT_DBG_TRACE_BIGPRIMS) || p->x1 - p->x0 < 500.0f) {
        return;
    }
    sig = ((unsigned long long)(unsigned)G.scene << 56) ^ ((unsigned long long)(uintptr_t)p->caller << 8) ^
          ((unsigned long long)(unsigned)p->tex_w * 2654435761u) ^ ((unsigned long long)(unsigned)p->tex_h << 20) ^
          ((unsigned long long)(unsigned)p->flags << 32) ^ (unsigned long long)(unsigned)(int)(p->y1 - p->y0);
    for (i = 0; i < seen_count; i++) {
        if (seen[i] == sig) {
            return;
        }
    }
    if (seen_count < 256) {
        char caller[96];

        seen[seen_count++] = sig;
        port_symbol_name(p->caller, caller, (int)sizeof(caller));
        printf("[big] frame %d scene %d pass %d: (%.0f,%.0f)-(%.0f,%.0f) type %d tex %s %dx%d fmt %d flags %05X from %s\n", G.frame,
               G.scene, (int)G.pass, p->x0, p->y0, p->x1, p->y1, p->type,
               p->tex_kind == 0 ? "-" : (p->tex_kind == 2 ? "efb" : "file"), p->tex_w, p->tex_h, p->tex_fmt, (unsigned)p->flags, caller);
    }
}

/*
 * A prim that is drawn at once (everything outside the deferral: the 3D passes, composed scenes, display modes without
 * anchoring). In the HUD pass fills stretch and everything else stays in the middle.
 */
void port_display_hud_prim_begin(const PortHudPrim* p)
{
    PortAnchor anchor = PORT_ANCHOR_TRACK;
    const char* why = "-";

    trace_big_prim(p);
    if (G.pass == PORT_PASS_HUD && !G.forced) {
        Kind k = prim_kind(p, &why);

        anchor = k == KIND_FILL ? PORT_ANCHOR_STRETCH : PORT_ANCHOR_CENTER;
        if (why[0] == '-') {
            why = !G.edges ? "hud centered" : "composed screen";
        }
        port_display_hud_apply(anchor);
    } else if (G.pass != PORT_PASS_NONE && !G.forced && p->x1 - p->x0 > 10000.0f) {
        /* the screen-covering quads of the 3D passes (screen captures, dimming: +-8283 wide) */
        anchor = PORT_ANCHOR_STRETCH;
        why = "3D screen quad";
        if (G.active) {
            set_hud_mapping(anchor, 0);
        }
    }
    if (trace_hud_frame()) {
        trace_prim_line(p, anchor, why);
    }
}

void port_display_hud_prim_end(void)
{
    if (G.pass != PORT_PASS_NONE && !G.forced) {
        set_hud_mapping(PORT_ANCHOR_TRACK, 0);
    }
}

void port_display_hud_force_begin(PortAnchor anchor)
{
    port_hud_barrier();
    G.forced = 1;
    if (G.active) {
        set_hud_mapping(anchor, anchor == PORT_ANCHOR_CENTER);
    }
}

/* The game's selection-cursor draw is open (port_widescreen_game.c wraps hud_draw_tile_cursor): the prims submitted meanwhile are its pieces. */
void port_display_hud_cursor_begin(void)
{
    G.cursor++;
}

void port_display_hud_cursor_end(void)
{
    if (G.cursor > 0) {
        G.cursor--;
    }
}

int port_display_hud_cursor_active(void)
{
    return G.cursor > 0;
}

void port_display_hud_force_end(void)
{
    G.forced = 0;
    if (G.active) {
        set_hud_mapping(PORT_ANCHOR_TRACK, 0);
    }
}

/* Other draws that interleave with the prims of a pass (display lists of models): traced so that the order is visible. */
void port_display_note_draw(const char* what)
{
    if (G.pass != PORT_PASS_NONE && trace_hud_frame()) {
        printf("[hud] f%d p%d     -- %s\n", G.frame, (int)G.pass, what);
    }
}
