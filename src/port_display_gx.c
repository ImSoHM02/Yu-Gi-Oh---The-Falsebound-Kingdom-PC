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

/* port/include/dolphin/gx.h redirects these four to the port_GX* functions below; here the real ones are needed. */
#undef GXSetProjection
#undef GXSetViewport
#undef GXSetScissor
#undef GXGetProjectionv

/* ---- state ------------------------------------------------------------------------------------------------------- */

#define MAX_REC 2048
#define MAX_CLUSTERS 256

typedef struct Box {
    float x0, y0, x1, y1;
} Box;

typedef struct Cluster {
    Box b;
    PortAnchor anchor;
} Cluster;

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
} G = { .anchor = PORT_ANCHOR_TRACK };

static int trace_display(void)
{
    static int on = -1;

    if (on < 0) {
        const char* v = getenv("PORT_TRACE_DISPLAY");

        on = v != NULL && v[0] != '\0' && v[0] != '0';
    }
    return on;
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
        float sx = (float)G.fb_w / 640.0f, sy = (float)G.fb_h / 480.0f;
        float x0 = floorf((float)G.sc[0] * sx), x1 = ceilf((float)(G.sc[0] + G.sc[2]) * sx);
        float y0 = floorf((float)G.sc[1] * sy), y1 = ceilf((float)(G.sc[1] + G.sc[3]) * sy);

        if (G.active && G.clip && G.vp_full && G.ptype == GX_ORTHOGRAPHIC) {
            /* held to the 4:3 area */
            float band0 = floorf((float)G.fb_w * (1.0f - G.a) * 0.5f + 0.5f);
            float band1 = (float)G.fb_w - band0;

            x0 = x0 < band0 ? band0 : x0;
            x1 = x1 > band1 ? band1 : x1;
        }
        x1 = x1 > (float)G.fb_w ? (float)G.fb_w : x1;
        y1 = y1 > (float)G.fb_h ? (float)G.fb_h : y1;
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

void port_GXSetViewport(f32 left, f32 top, f32 width, f32 height, f32 nearz, f32 farz)
{
    int full = width >= 600.0f && left <= 20.0f;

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
    G.sc[0] = left, G.sc[1] = top, G.sc[2] = width, G.sc[3] = height;
    G.have_sc = 1;
    send_scissor();
}

/* The game reads its own projection back (camera.c fn_80093180, for the effect modules): give it what it set. */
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

/* ---- per frame -------------------------------------------------------------------------------------------------------- */

void port_display_gx_frame(int game_frame, int wide, int hud_edges)
{
    u32 w = 0, h = 0;
    int was_active = G.active;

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
}

/* ---- the HUD rule ----------------------------------------------------------------------------------------------------- */

/*
 * Every prim of the HUD pass gets an anchor. Three things decide it, in this order:
 *   1. Solid fills that cover the width (fades, letterbox bars) and screen captures stretch over the whole screen.
 *   2. A full-screen *picture* (a 640x480 texture: a backdrop of a menu or of a story scene) keeps its aspect and sits in the
 *      middle. Seeing one marks the whole screen as composed for that picture: everything else on it stays in the middle too
 *      (a menu's frames, 3D previews and text were laid out against the picture and against 3D models that the camera places
 *      for 4:3), while fades still cover the whole screen.
 *   3. Everything else is anchored as a group. Prims that overlap or touch form a cluster (a window frame, its text and its
 *      icons; the pieces of the logo): the cluster's bounding box decides, and all its prims get the same anchor. A cluster
 *      whose centre is in the left third sticks to the left edge, one in the right third to the right edge, the rest stays
 *      centred; a cluster almost as wide as the screen stays centred. The clusters are those of the previous pass (the prims
 *      are drawn as the game submits them, so a cluster is only known complete afterwards; the HUD changes little from one
 *      frame to the next, and a prim that no cluster of the previous pass touches falls back to the same rule on its own box).
 * display.hud_anchor = center skips step 3 (everything centred).
 */
static Box g_rec[MAX_REC];
static int g_rec_n;
static Cluster g_prev[MAX_CLUSTERS];
static int g_prev_n;
static int g_backdrop_now; /* a picture was seen in this pass */
static int g_backdrop;     /* a picture was seen in the previous pass: the screen is composed for it */
static int g_hud_index;    /* prims of the current HUD pass so far (trace) */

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

static int g_parent[MAX_REC];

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
    float a = g_rec[*(const int*)pa].x0, b = g_rec[*(const int*)pb].x0;

    return a < b ? -1 : (a > b ? 1 : 0);
}

/* At the end of a HUD pass: group the prims of the pass into clusters, for the next pass. */
static void build_clusters(void)
{
    static int order[MAX_REC];
    static Cluster next[MAX_CLUSTERS];
    static int root_to_cluster[MAX_REC];
    int next_n = 0;
    int i, j;

    for (i = 0; i < g_rec_n; i++) {
        g_parent[i] = i;
        order[i] = i;
    }
    qsort(order, (size_t)g_rec_n, sizeof(order[0]), cmp_x0);
    for (i = 0; i < g_rec_n; i++) {
        const Box* a = &g_rec[order[i]];

        for (j = i + 1; j < g_rec_n; j++) {
            const Box* b = &g_rec[order[j]];

            if (b->x0 > a->x1 + 2.0f) {
                break; /* sorted by x0: nothing further to the right can touch a */
            }
            if (boxes_touch(a, b, 2.0f)) {
                int ra = uf_find(order[i]), rb = uf_find(order[j]);

                if (ra != rb) {
                    g_parent[rb] = ra;
                }
            }
        }
    }
    for (i = 0; i < g_rec_n; i++) {
        root_to_cluster[i] = -1;
    }
    for (i = 0; i < g_rec_n; i++) {
        int r = uf_find(i);
        Cluster* c;

        if (root_to_cluster[r] < 0) {
            if (next_n >= MAX_CLUSTERS) {
                continue; /* more groups than expected: the rest falls back to the per-prim rule */
            }
            root_to_cluster[r] = next_n;
            next[next_n].b = g_rec[i];
            next_n++;
            continue;
        }
        c = &next[root_to_cluster[r]];
        c->b.x0 = fminf(c->b.x0, g_rec[i].x0);
        c->b.y0 = fminf(c->b.y0, g_rec[i].y0);
        c->b.x1 = fmaxf(c->b.x1, g_rec[i].x1);
        c->b.y1 = fmaxf(c->b.y1, g_rec[i].y1);
    }
    for (i = 0; i < next_n; i++) {
        int previous = -1;
        float best = 0.0f;

        for (j = 0; j < g_prev_n; j++) {
            float o = overlap_area(&next[i].b, &g_prev[j].b);

            if (o > best) {
                best = o;
                previous = (int)g_prev[j].anchor;
            }
        }
        next[i].anchor = anchor_rule(&next[i].b, previous);
    }
    memcpy(g_prev, next, sizeof(next[0]) * (size_t)next_n);
    g_prev_n = next_n;
}

static const char* anchor_name(PortAnchor a)
{
    static const char* const names[] = { "center", "left", "right", "stretch", "track" };

    return names[a];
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

/* Picks the anchor of a prim of the HUD pass and records it for the clusters of the next pass. */
static PortAnchor classify_prim(const PortHudPrim* p, int* clip, const char** why)
{
    float w = p->x1 - p->x0, h = p->y1 - p->y0;
    Box b = { p->x0, p->y0, p->x1, p->y1 };
    PortAnchor anchor;
    int i, best_i = -1;
    float best = 0.0f;

    *clip = 1;
    if (!p->textured && w >= 600.0f) {
        *why = "solid fill";
        *clip = 0;
        return PORT_ANCHOR_STRETCH;
    }
    if (p->tex_kind == 2 && w >= 600.0f && h >= 440.0f) {
        *why = "screen capture";
        *clip = 0;
        return PORT_ANCHOR_STRETCH;
    }
    if (p->textured && w >= 600.0f && h >= 440.0f) {
        if (p->tex_w >= 600) {
            g_backdrop_now = 1;
            *why = "picture";
            return PORT_ANCHOR_CENTER;
        }
        *why = "overlay";
        *clip = 0;
        return PORT_ANCHOR_STRETCH; /* a low-resolution full-screen texture (a vignette): meant to cover */
    }
    if (g_rec_n < MAX_REC) {
        g_rec[g_rec_n++] = b;
    }
    if (!G.edges || g_backdrop || scene_composed(G.scene)) {
        *why = !G.edges ? "hud centered" : "composed screen";
        return PORT_ANCHOR_CENTER;
    }
    b.x0 -= 1.0f, b.x1 += 1.0f, b.y0 -= 1.0f, b.y1 += 1.0f;
    for (i = 0; i < g_prev_n; i++) {
        float o = overlap_area(&b, &g_prev[i].b);

        if (o > best) {
            best = o;
            best_i = i;
        }
    }
    if (best_i >= 0) {
        *why = "cluster";
        anchor = g_prev[best_i].anchor;
    } else {
        *why = "new";
        anchor = anchor_rule(&b, -1);
    }
    return anchor;
}

/* ---- passes and prims ---------------------------------------------------------------------------------------- */

static int trace_hud_frame(void)
{
    static int first = -2, last = -2;

    if (first == -2) {
        const char* v = getenv("PORT_TRACE_HUD");

        first = last = -1;
        if (v != NULL && v[0] != '\0') {
            char* end;

            first = (int)strtol(v, &end, 10);
            last = *end == '-' ? (int)strtol(end + 1, NULL, 10) : first;
        }
    }
    return first >= 0 && G.frame >= first && G.frame <= last;
}

void port_display_set_scene(int scene)
{
    G.scene = scene;
}

PortPass port_display_pass(void)
{
    return G.pass;
}

void port_display_set_pass(PortPass pass)
{
    if (G.pass == PORT_PASS_HUD && pass != PORT_PASS_HUD) {
        build_clusters();
        g_backdrop = g_backdrop_now;
    }
    if (pass == PORT_PASS_HUD) {
        g_rec_n = 0;
        g_backdrop_now = 0;
        g_hud_index = 0;
    }
    G.pass = pass;
    set_hud_mapping(PORT_ANCHOR_TRACK, 0);
}

/* PORT_TRACE_BIGPRIMS=1: every distinct screen-sized or very wide prim, once (scene, caller, texture, flags). */
static void trace_big_prim(const PortHudPrim* p)
{
    static int on = -1;
    static unsigned long long seen[256];
    static int seen_count;
    unsigned long long sig;
    int i;

    if (on < 0) {
        const char* v = getenv("PORT_TRACE_BIGPRIMS");

        on = v != NULL && v[0] != '\0' && v[0] != '0';
    }
    if (!on || p->x1 - p->x0 < 500.0f) {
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

void port_display_hud_prim_begin(const PortHudPrim* p)
{
    PortAnchor anchor = PORT_ANCHOR_TRACK;
    int clip = 0;
    const char* why = "-";

    trace_big_prim(p);
    if (G.pass == PORT_PASS_HUD && !G.forced) {
        anchor = classify_prim(p, &clip, &why);
        if (!G.edges && anchor != PORT_ANCHOR_STRETCH) {
            anchor = PORT_ANCHOR_CENTER;
        }
        clip = anchor == PORT_ANCHOR_CENTER; /* only what stays in the middle is held to the 4:3 area */
        if (G.active) {
            set_hud_mapping(anchor, clip);
        }
    } else if (G.pass != PORT_PASS_NONE && !G.forced && p->x1 - p->x0 > 10000.0f) {
        /* the screen-covering quads of the 3D passes (screen captures, dimming: +-8283 wide) */
        anchor = PORT_ANCHOR_STRETCH;
        why = "3D screen quad";
        if (G.active) {
            set_hud_mapping(anchor, 0);
        }
    }
    if (trace_hud_frame()) {
        char caller[96];

        port_symbol_name(p->caller, caller, (int)sizeof(caller));
        printf("[hud] f%d p%d #%d type %d (%.1f,%.1f)-(%.1f,%.1f) w%.1f h%.1f n%d L%d  tex %s %dx%d fmt %d mtx %d flags %05X -> %s (%s) from %s\n",
               G.frame, (int)G.pass, g_hud_index, p->type, p->x0, p->y0, p->x1, p->y1, p->x1 - p->x0, p->y1 - p->y0, p->count,
               p->layers, p->tex_kind == 0 ? "-" : (p->tex_kind == 2 ? "efb" : "file"), p->tex_w, p->tex_h, p->tex_fmt, p->pos_mtx,
               (unsigned)p->flags, G.pass == PORT_PASS_HUD ? anchor_name(anchor) : "-", why, caller);
    }
    g_hud_index++;
}

void port_display_hud_prim_end(void)
{
    if (G.pass != PORT_PASS_NONE && !G.forced) {
        set_hud_mapping(PORT_ANCHOR_TRACK, 0);
    }
}

void port_display_hud_force_begin(PortAnchor anchor)
{
    G.forced = 1;
    if (G.active) {
        set_hud_mapping(anchor, anchor == PORT_ANCHOR_CENTER);
    }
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
