/*
 * Frame generation: presents each game tick more than once, with interpolated matrices (port_framegen.h, docs/frame-rate.md).
 *
 * How it works, in the order things happen:
 *
 *  1. Capture. Aurora's GX calls write a GX hardware command stream into one FIFO buffer; a worker thread interprets it once
 *     the frame is active. In frame generation mode the port does not make Aurora's frame active while the game's tick runs
 *     (aurora_begin_frame comes later), so nothing is published or drawn; the commands pile up in the buffer. The game's
 *     GXDrawDone (HSD_VIGXSetDrawDone, end of every game frame) is redirected to port_GXDrawDone, which appends the buffer to
 *     the tick's capture and empties it, and port_framegen_tick_end takes whatever is left.
 *  2. Walk. The capture is walked command by command (port_framegen_walk), the way Aurora's command processor reads it, to find
 *     the matrix writes: position matrices (XF 0x0000..), normal matrices (XF 0x0400..) and the projection (XF 0x1020..). The
 *     walk has to know the size of every draw, so it tracks the vertex descriptor and attribute table registers; a stream it
 *     cannot walk to its exact end is shown as it is (the tick is not interpolated).
 *  3. Pair. Each matrix write gets an identity from the stream itself: its kind and slot, the draw that follows it (a hash of the
 *     draw command and its first vertex bytes: HSD loads a primitive object's matrices right before its display list), and how
 *     many writes with the same identity came before in the tick. The same identity in the previous tick's stream is the same
 *     object's matrix one tick earlier. A pair that jumped (a teleport, a camera cut) is not interpolated.
 *  4. Present. The stream is handed to Aurora as one big display list (GXCallDisplayList writes the bytes into the FIFO
 *     verbatim) inside aurora_begin_frame/aurora_end_frame, with the matrices of the paired writes replaced by the
 *     interpolation at alpha (0 = the previous tick's, 1 = this tick's). The first present of a tick happens right after the
 *     tick; the others fall into the retrace waits (VIWaitForRetrace), so the game's own timing does not move. After the stream the replay
 *     writes the exact matrices again, so Aurora's matrix state at the end of a replay is the one the live frame would leave.
 *
 * Nothing in the game's code sees any of this: it runs once per tick, in the same order, and waits for the same retraces.
 */
#include "port_fastfwd.h"
#include "port_framegen.h"
#include "port_framegen_inst.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <aurora/aurora.h>
#include <aurora/gfx.h>
#include <dolphin/gx.h>

#include "port_debug.h"
#include "port_display.h"
#include "port_display_gx.h"
#include "port_flight.h"
#include "port_hud_barrier.h"
#include "port_loop.h"
#include "port_menu.h"
#include "port_screenshot.h"
#include "port_settings.h"
#include "port_time.h"

/* The shims in include/dolphin/gx.h redirect these; this file wants Aurora's own. */
#undef GXCallDisplayList
#undef GXDrawDone

/* port_fifo_tap.cpp */
const uint8_t* port_fifo_data(void);
uint32_t port_fifo_size(void);
void port_fifo_discard(void);

/* ---- settings ------------------------------------------------------------------------------------------------------------ */

static const char* const k_fps_names[] = { "30", "60", "90", "120", "144", "165", "240", "display", "unlimited", NULL };
static const int k_fps_hz[] = { 30, 60, 90, 120, 144, 165, 240, 0, 0 };
#define FPS_DISPLAY 7
#define FPS_UNLIMITED 8

static const PortSettingDef k_framegen_settings[] = {
    { "graphics.fps", PORT_SETTING_ENUM, "Enhancements", "Frame rate", 0, 0, NULL, 0, 0, 0, 0, k_fps_names,
      "EXPERIMENTAL (docs/frame-rate.md). How many frames per second are shown. The game's logic always runs at its original 30 ticks per second; the frames in "
      "between are the last tick drawn again with its motion interpolated. 30 is the original. A rate above the refresh of the monitor "
      "the window is on is capped to it. display is that refresh (turns VSync on), unlimited draws as fast as it can (VSync in fullscreen)." },
    { "graphics.interpolation", PORT_SETTING_BOOL, "Enhancements", "Interpolate frames", 1, 0, NULL, 0, 0, 0, 0, NULL,
      "On: the frames between two ticks show the movement interpolated (the picture is one tick, 33 ms, behind the game). Off: "
      "they repeat the latest tick unchanged (only useful for comparing)." },
};

void port_framegen_define_settings(void)
{
    size_t i;

    for (i = 0; i < sizeof(k_framegen_settings) / sizeof(k_framegen_settings[0]); i++) {
        port_settings_define(&k_framegen_settings[i]);
    }
}

int port_framegen_wants_vsync(void)
{
    return port_settings_get_int("graphics.fps") == FPS_DISPLAY;
}

/* ---- the stream walker -------------------------------------------------------------------------------------------------- */

typedef struct Interp {
    uint8_t mode;    /* 0 as written, 1 linear on nlerp words, 2 decomposed 3x4, 3 decomposed 3x3, 4 only the camera's motion (the previous pose in a[]) */
    uint8_t nlerp;
    uint8_t cam;     /* the pose is interpolated in the previous tick's view space and the camera's motion is applied on top (CamDelta) */
    float a[12];     /* mode 1: the previous tick's words; mode 4: the previous tick's matrix */
    float bp[12];    /* with cam, mode 1: this tick's matrix taken back into the previous tick's view space */
    float t0[3], t1[3];
    float q0[4], q1[4];
    float s0[9], s1[9];
    float dt_rel;    /* statistics for the trace: the translation moved, as a fraction of the object's distance, and the turn in degrees */
    float rot_deg;
} Interp;

/* A host pointer the stream carries that names an EFB copy texture (see "copy textures" below). */
enum { REF_TEX_READ, REF_COPY_DEST, REF_COPY_DESTROY };

typedef struct PtrRef {
    uint32_t off;       /* offset of the 8-byte pointer */
    uint32_t off_ver;   /* REF_TEX_READ: offset of the texture data version word */
    uint64_t ptr;
    uint32_t bytes;     /* REF_COPY_DEST: size of the destination image (an upper bound) */
    uint32_t ver;       /* REF_TEX_READ: the version word as written */
    uint8_t kind;
    uint8_t after_copy; /* REF_TEX_READ: the stream copied into this image before this point */
} PtrRef;

/*
 * The camera's own motion between two ticks. A model-view matrix is the view times the model: everything that stands still in the world
 * moves in view space by the same rigid motion when the camera moves, A' = R A and t' = R t + c (R a rotation, c a translation, the
 * same for all of them). The estimate takes the most common (R, c) among the paired position matrices; what has it is "static"
 * and glides with the camera, whatever the speed of the camera, and the rest is judged by its own motion in the previous tick's view
 * space (b' = R^T (b - c)). Before this, every object was judged by how far it moved in view space as a fraction of its own distance,
 * so a fast dolly or pan stopped the near objects (refused as jumps) and not the far ones.
 */
typedef struct CamDelta {
    int ok;           /* a motion was found (a camera that stood still is no motion: ok = 0 and nothing is done) */
    float q[4];       /* the rotation as a quaternion (x, y, z, w) */
    float t[3];       /* the translation */
    int inliers, samples;
    double rot_deg;   /* statistics: the rotation's angle and the translation as a fraction of the inliers' mean distance */
    double rel_trans;
} CamDelta;

/*
 * A shadow texture matrix: the matrix HSD loads for a receiver of a shadow map (tobj.c, TEX_COORD_SHADOW: the shadow camera's
 * projection times its view, times the inverse of the current camera's view, so that it takes the receiver's view-space position to
 * the shadow map's texture coordinates). It is an XF write in the post-transform texture matrix range (0x500..0x5FF) like the
 * texture matrices of every UV scroll, so the stream does not tell it apart: the port marks it where the game computes it
 * (port_shadow_gx.c, "notes" below) and the walker takes only the writes that carry a noted value.
 *
 * Why it is interpolated: the shadow map is rendered by a pass of the stream that is itself interpolated (the casters' model-view matrices
 * and the shadow camera's projection are matrix writes), so an in-between frame draws the map as it looked between the two ticks, while
 * the receivers looked it up with the matrix of the tick's end: the shadows slid and changed size against their monsters at every tick
 * (docs/frame-rate.md, "Shadows"). The matrix is paired with the previous tick's like the others (kind, slot, draw that follows,
 * occurrence) and interpolated linearly: it is the product of an orthographic or perspective projection, a view with a fixed rotation
 * (the light's direction) and the inverse of the camera's view, each of which is linear in time over one tick up to second order terms
 * (a fraction of a texel for what moves in a battle), and both end points are exact.
 */
typedef struct ShadowRec {
    uint32_t off;    /* offset of the first data word in the stream */
    uint32_t ctx;    /* hash of the draw that follows the write */
    uint16_t slot;   /* XF address - 0x500 */
    uint16_t occ;    /* how many writes with the same (slot, ctx) came before in the tick */
    int32_t pair;    /* index of the same write in the previous tick, -1 */
    uint8_t moving;  /* paired, different, and not a jump: interpolated at every present */
    float v[12];     /* this tick's values as the game wrote them */
    float a[12];     /* the previous tick's values (when paired) */
} ShadowRec;

typedef struct Tick {
    CamDelta cam;
    ShadowRec* sh;
    int nsh, shcap;
    int nsh_moving;
    PtrRef* refs;
    int nrefs, refcap;
    uint8_t* data;       /* the commands, then the suffix that puts the matrix state right again */
    size_t size, cap;
    size_t stream_size;  /* without the suffix */
    MatRec* mats;
    Interp* it;
    int nmats, mcap;
    int* paired;         /* indices of the records that are interpolated */
    int npaired;
    uint32_t* dd_off;    /* offsets of the DRAWDONE commands (5 bytes each) */
    int ndd, ddcap;
    int walk_ok;
    int valid;           /* walked, ready to be presented / used as the previous tick */
    int pairs, moving, jumps, cut;
    float mot_dt_max, mot_dt_avg, mot_rot_max; /* trace: how far the position matrices moved this tick */
    uint32_t n_indx;
    FgBlocks fg;         /* blocks, groups and rounds of the matrix writes (identical models, port_framegen_inst.h) */
    int blocks_ok;       /* fg is built for the current records */
    FgMatchInfo minfo;   /* what the matching of identical models decided in this tick */
} Tick;

typedef struct Walker {
    const uint8_t* s;
    size_t n;
    uint32_t copy_w, copy_h; /* the latest GX_AURORA_LOAD_COPY_DST */
    uint32_t vcd_lo, vcd_hi;
    uint32_t vat_a[8], vat_b[8], vat_c[8];
    uint32_t vp_hash;
    uint32_t draw_no;    /* number of the next draw (the blocks of matrix writes) */
    int pend_start;
    int sh_pend;         /* first shadow texture matrix write that waits for the draw that follows it */
    const char* fail;
    size_t fail_pos;
} Walker;

static void read_params(void);
static void strip_drawdone(void);
static void pair_ticks(Tick* cur, Tick* prev, uint32_t** tabp, size_t* tabsizep);

static uint32_t rd16(const uint8_t* p)
{
    return ((uint32_t)p[0] << 8) | p[1];
}

static uint32_t rd32(const uint8_t* p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static uint64_t rd64(const uint8_t* p)
{
    return ((uint64_t)rd32(p) << 32) | rd32(p + 4);
}

static void wr64(uint8_t* p, uint64_t v)
{
    int i;

    for (i = 0; i < 8; i++) {
        p[i] = (uint8_t)(v >> (56 - 8 * i));
    }
}

static void wr32(uint8_t* p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24), p[1] = (uint8_t)(v >> 16), p[2] = (uint8_t)(v >> 8), p[3] = (uint8_t)v;
}

static float rdf(const uint8_t* p)
{
    uint32_t b = rd32(p);
    float f;

    memcpy(&f, &b, 4);
    return f;
}

static void wrf(uint8_t* p, float f)
{
    uint32_t b;

    memcpy(&b, &f, 4);
    p[0] = (uint8_t)(b >> 24);
    p[1] = (uint8_t)(b >> 16);
    p[2] = (uint8_t)(b >> 8);
    p[3] = (uint8_t)b;
}

static uint32_t fnv(uint32_t h, const uint8_t* p, size_t n)
{
    size_t i;

    for (i = 0; i < n; i++) {
        h = (h ^ p[i]) * 16777619u;
    }
    return h;
}

static uint32_t fnv32(uint32_t h, uint32_t v)
{
    uint8_t b[4];

    b[0] = (uint8_t)v, b[1] = (uint8_t)(v >> 8), b[2] = (uint8_t)(v >> 16), b[3] = (uint8_t)(v >> 24);
    return fnv(h, b, 4);
}

/* Size in bytes of one vertex of format `fmt`, from the registers the stream has set so far (the arithmetic of Aurora's
 * calc_vtx_size and attr_fmt.cpp). Returns -1 for a combination Aurora treats as fatal. */
static int comp_type_size(int type)
{
    switch (type) {
    case 0:
    case 1:
        return 1;
    case 2:
    case 3:
        return 2;
    case 4:
        return 4;
    default:
        return -1;
    }
}

static int color_size(int type)
{
    switch (type) {
    case 0: /* RGB565 */
    case 3: /* RGBA4 */
        return 2;
    case 1: /* RGB8 */
    case 4: /* RGBA6 */
        return 3;
    case 2: /* RGBX8 */
    case 5: /* RGBA8 */
        return 4;
    default:
        return -1;
    }
}

static int vtx_size(const Walker* w, int fmt)
{
    uint32_t lo = w->vcd_lo, hi = w->vcd_hi;
    uint32_t va = w->vat_a[fmt], vb = w->vat_b[fmt], vc = w->vat_c[fmt];
    int size = 0;
    int i;
    int type, cnt, d, ts;
    int nbt3 = (int)((va >> 31) & 1);

    for (i = 0; i < 9; i++) { /* PNMTXIDX, TEX0MTXIDX..TEX7MTXIDX: one byte when present */
        size += (int)((lo >> i) & 1);
    }
    /* POS */
    d = (int)((lo >> 9) & 3);
    if (d == 1) {
        ts = comp_type_size((int)((va >> 1) & 7));
        if (ts < 0) {
            return -1;
        }
        size += ts * (((va >> 0) & 1) ? 3 : 2);
    } else if (d == 2) {
        size += 1;
    } else if (d == 3) {
        size += 2;
    }
    /* NRM */
    d = (int)((lo >> 11) & 3);
    if (d == 1) {
        ts = comp_type_size((int)((va >> 10) & 7));
        if (ts < 0) {
            return -1;
        }
        size += ts * 3 * ((((va >> 9) & 1) || nbt3) ? 3 : 1);
    } else if (d == 2) {
        size += nbt3 ? 3 : 1;
    } else if (d == 3) {
        size += nbt3 ? 6 : 2;
    }
    /* CLR0, CLR1 */
    for (i = 0; i < 2; i++) {
        d = (int)((lo >> (13 + 2 * i)) & 3);
        type = (int)((va >> (14 + 4 * i)) & 7);
        if (d == 1) {
            ts = color_size(type);
            if (ts < 0) {
                return -1;
            }
            size += ts;
        } else if (d == 2) {
            size += 1;
        } else if (d == 3) {
            size += 2;
        }
    }
    /* TEX0..TEX7 */
    for (i = 0; i < 8; i++) {
        d = (int)((hi >> (2 * i)) & 3);
        if (d == 1) {
            switch (i) {
            case 0: cnt = (int)((va >> 21) & 1), type = (int)((va >> 22) & 7); break;
            case 1: cnt = (int)((vb >> 0) & 1), type = (int)((vb >> 1) & 7); break;
            case 2: cnt = (int)((vb >> 9) & 1), type = (int)((vb >> 10) & 7); break;
            case 3: cnt = (int)((vb >> 18) & 1), type = (int)((vb >> 19) & 7); break;
            case 4: cnt = (int)((vb >> 27) & 1), type = (int)((vb >> 28) & 7); break;
            case 5: cnt = (int)((vc >> 5) & 1), type = (int)((vc >> 6) & 7); break;
            case 6: cnt = (int)((vc >> 14) & 1), type = (int)((vc >> 15) & 7); break;
            default: cnt = (int)((vc >> 23) & 1), type = (int)((vc >> 24) & 7); break;
            }
            ts = comp_type_size(type);
            if (ts < 0) {
                return -1;
            }
            size += ts * (cnt ? 2 : 1);
        } else if (d == 2) {
            size += 1;
        } else if (d == 3) {
            size += 2;
        }
    }
    return size;
}

/* ---- tick storage -------------------------------------------------------------------------------------------------------- */

static void tick_reserve(Tick* t, size_t need)
{
    if (need > t->cap) {
        size_t cap = t->cap != 0 ? t->cap : 1u << 20;

        while (cap < need) {
            cap *= 2;
        }
        t->data = (uint8_t*)realloc(t->data, cap);
        if (t->data == NULL) {
            fprintf(stderr, "[framegen] out of memory (%zu bytes)\n", cap);
            abort();
        }
        t->cap = cap;
    }
}

static void tick_add_dd(Tick* t, uint32_t off)
{
    if (t->ndd == t->ddcap) {
        t->ddcap = t->ddcap != 0 ? t->ddcap * 2 : 8;
        t->dd_off = (uint32_t*)realloc(t->dd_off, (size_t)t->ddcap * sizeof(uint32_t));
    }
    t->dd_off[t->ndd++] = off;
}

static void add_ref(Tick* t, int kind, uint32_t off, uint32_t off_ver, uint64_t ptr, uint32_t bytes, uint32_t ver)
{
    PtrRef* r;

    if (t->nrefs == t->refcap) {
        t->refcap = t->refcap != 0 ? t->refcap * 2 : 64;
        t->refs = (PtrRef*)realloc(t->refs, (size_t)t->refcap * sizeof(PtrRef));
    }
    r = &t->refs[t->nrefs++];
    memset(r, 0, sizeof(*r));
    r->kind = (uint8_t)kind, r->off = off, r->off_ver = off_ver, r->ptr = ptr, r->bytes = bytes, r->ver = ver;
}

static MatRec* tick_add_rec(Tick* t)
{
    if (t->nmats == t->mcap) {
        t->mcap = t->mcap != 0 ? t->mcap * 2 : 1024;
        t->mats = (MatRec*)realloc(t->mats, (size_t)t->mcap * sizeof(MatRec));
        t->it = (Interp*)realloc(t->it, (size_t)t->mcap * sizeof(Interp));
        t->paired = (int*)realloc(t->paired, (size_t)t->mcap * sizeof(int));
    }
    memset(&t->mats[t->nmats], 0, sizeof(MatRec));
    t->mats[t->nmats].pair = -1;
    t->mats[t->nmats].cand = -1;
    t->mats[t->nmats].blk = FG_NO_BLK;
    t->mats[t->nmats].bi = -1;
    memset(&t->it[t->nmats], 0, sizeof(Interp));
    return &t->mats[t->nmats++];
}

static ShadowRec* tick_add_shadow(Tick* t)
{
    ShadowRec* r;

    if (t->nsh == t->shcap) {
        t->shcap = t->shcap != 0 ? t->shcap * 2 : 64;
        t->sh = (ShadowRec*)realloc(t->sh, (size_t)t->shcap * sizeof(ShadowRec));
    }
    r = &t->sh[t->nsh++];
    memset(r, 0, sizeof(*r));
    r->pair = -1;
    return r;
}

static void tick_free(Tick* t)
{
    free(t->data);
    free(t->mats);
    free(t->it);
    free(t->paired);
    free(t->dd_off);
    free(t->refs);
    free(t->sh);
    fg_blocks_free(&t->fg);
    memset(t, 0, sizeof(*t));
}

/* Occurrence counter per (kind, slot, ctx) during one walk: open addressing, the epoch tag avoids clearing the table. */
typedef struct OccEntry {
    uint32_t epoch;
    uint32_t ctx;
    uint16_t slot;
    uint16_t count;
    uint8_t kind;
} OccEntry;

#define OCC_SIZE (1u << 15)
static OccEntry g_occ[OCC_SIZE];
static uint32_t g_occ_epoch;

static uint32_t key_hash(uint32_t kind, uint32_t slot, uint32_t ctx)
{
    uint32_t h = 2166136261u;

    h = fnv32(h, kind);
    h = fnv32(h, slot);
    h = fnv32(h, ctx);
    return h;
}

static uint16_t occ_next(int kind, int slot, uint32_t ctx)
{
    uint32_t i = key_hash((uint32_t)kind, (uint32_t)slot, ctx) & (OCC_SIZE - 1);
    uint32_t probes;

    for (probes = 0; probes < OCC_SIZE; probes++, i = (i + 1) & (OCC_SIZE - 1)) {
        OccEntry* e = &g_occ[i];

        if (e->epoch != g_occ_epoch) {
            e->epoch = g_occ_epoch;
            e->ctx = ctx, e->slot = (uint16_t)slot, e->kind = (uint8_t)kind, e->count = 1;
            return 0;
        }
        if (e->ctx == ctx && e->slot == slot && e->kind == kind) {
            return e->count++;
        }
    }
    return 0xFFFF;
}

static void walker_fail(Walker* w, const char* why, size_t pos)
{
    if (w->fail == NULL) {
        w->fail = why;
        w->fail_pos = pos;
    }
}

/* The values of the shadow texture matrices the game computed in this tick (port_framegen_note_shadow_mtx, called from the hook in
 * port_shadow_gx.c where tobj.c loads one): the walker takes the post-transform texture matrix writes with exactly these values. */
#define SHADOW_NOTES 64
#define KIND_SHADOW 3 /* the occurrence counter's kind of a shadow texture matrix (KIND_POS, _NRM and _PROJ are 0, 1, 2) */
static float g_shadow_notes[SHADOW_NOTES][12];
static int g_shadow_nnotes;

static int shadow_note_match(const float* v)
{
    int i;

    for (i = 0; i < g_shadow_nnotes; i++) {
        if (memcmp(g_shadow_notes[i], v, 12 * sizeof(float)) == 0) {
            return 1;
        }
    }
    return 0;
}

/* Gives the matrix writes waiting for a draw the identity of that draw. */
static void assign_ctx(Walker* w, Tick* t, uint32_t ctx)
{
    int i;

    for (i = w->sh_pend; i < t->nsh; i++) {
        ShadowRec* s = &t->sh[i];

        s->ctx = ctx;
        s->occ = occ_next(KIND_SHADOW, s->slot, ctx);
    }
    w->sh_pend = t->nsh;
    for (i = w->pend_start; i < t->nmats; i++) {
        MatRec* r = &t->mats[i];

        if (r->kind == KIND_PROJ) {
            continue; /* a projection took its identity from the viewport when it was written */
        }
        r->ctx = ctx;
        r->occ = occ_next(r->kind, r->slot, ctx);
        r->blk = w->draw_no;
    }
    w->draw_no++;
    w->pend_start = t->nmats;
}

static void note_matrix(Walker* w, Tick* t, size_t pos, uint32_t addr, uint32_t count)
{
    MatRec* r;
    uint32_t i;

    if (addr >= 0x500 && addr < 0x600 && count == 12) {
        /* a post-transform texture matrix: only the shadow matrices the game noted are of interest (UV transforms are not interpolated) */
        float v[12];

        if (g_shadow_nnotes == 0) {
            return;
        }
        for (i = 0; i < 12; i++) {
            v[i] = rdf(w->s + pos + 5 + 4 * i);
        }
        if (shadow_note_match(v)) {
            ShadowRec* s = tick_add_shadow(t);

            s->slot = (uint16_t)(addr - 0x500);
            s->off = (uint32_t)(pos + 5);
            memcpy(s->v, v, sizeof(v));
        }
        return;
    }
    if (addr < 0x78 && count == 12 && addr % 12 == 0) {
        r = tick_add_rec(t);
        r->kind = KIND_POS;
        r->slot = (uint16_t)(addr / 12);
    } else if (addr >= 0x400 && addr < 0x45A && count == 9 && (addr - 0x400) % 9 == 0) {
        r = tick_add_rec(t);
        r->kind = KIND_NRM;
        r->slot = (uint16_t)((addr - 0x400) / 9);
    } else if (addr == 0x1020 && count == 7) {
        r = tick_add_rec(t);
        r->kind = KIND_PROJ;
        r->slot = 0;
        r->ctx = w->vp_hash;
        r->occ = occ_next(KIND_PROJ, 0, r->ctx);
        r->nwords = 7;
        r->off = (uint32_t)(pos + 5);
        for (i = 0; i < 7; i++) {
            r->v[i] = rdf(w->s + pos + 5 + 4 * i);
        }
        return; /* a projection is not waiting for a draw: its identity is complete */
    } else {
        return;
    }
    r->nwords = (uint8_t)count;
    r->off = (uint32_t)(pos + 5);
    for (i = 0; i < count; i++) {
        r->v[i] = rdf(w->s + pos + 5 + 4 * i);
    }
}

static int walk_aurora(Walker* w, Tick* t, size_t pos, size_t* len)
{
    const uint8_t* s = w->s;
    size_t n = w->n;
    uint32_t sub, bytes, count, idx, fmt;
    int vs;

    if (pos + 3 > n) {
        return 0;
    }
    sub = rd16(s + pos + 1);
    if (sub >= 0x0010 && sub <= 0x001F) {
        *len = 3 + 13;
        return 1;
    }
    switch (sub) {
    case 0x0001: *len = 3 + 24; return 1;
    case 0x0002: *len = 3 + 16; return 1;
    case 0x0003: *len = 3 + 64; return 1;
    case 0x0020:
    case 0x0022:
        if (pos + 5 > n) {
            return 0;
        }
        *len = 3 + 2 + rd16(s + pos + 3);
        return 1;
    case 0x0021: *len = 3; return 1;
    case 0x0030: /* GX_AURORA_LOAD_TEXOBJ: u8 map, u64 data, ..., u32 texObjId, u32 data version */
        *len = 3 + 34;
        if (pos + *len <= n) {
            add_ref(t, REF_TEX_READ, (uint32_t)(pos + 4), (uint32_t)(pos + 3 + 30), rd64(s + pos + 4), 0, rd32(s + pos + 3 + 30));
        }
        return 1;
    case 0x0031: *len = 3 + 23; return 1;
    case 0x0032:
    case 0x0033: *len = 3 + 4; return 1;
    case 0x0034: /* GX_AURORA_DESTROY_COPY_TEX: u64 destination */
        *len = 3 + 8;
        if (pos + *len <= n) {
            add_ref(t, REF_COPY_DESTROY, (uint32_t)(pos + 3), 0, rd64(s + pos + 3), 0, 0);
        }
        return 1;
    case 0x0035: *len = 3 + 16; return 1;
    case 0x0036: /* GX_AURORA_LOAD_COPY_DST: u32 width, u32 height, u32 format, u8 mipmap */
        *len = 3 + 13;
        if (pos + *len <= n) {
            w->copy_w = rd32(s + pos + 3), w->copy_h = rd32(s + pos + 7);
        }
        return 1;
    case 0x0037: /* GX_AURORA_LOAD_COPY_DEST: u64 destination of the next EFB copy */
        *len = 3 + 8;
        if (pos + *len <= n) {
            uint64_t bytes = (uint64_t)w->copy_w * w->copy_h * 4 + 256;

            add_ref(t, REF_COPY_DEST, (uint32_t)(pos + 3), 0, rd64(s + pos + 3), (uint32_t)(bytes > 0x4000000u ? 0x4000000u : bytes), 0);
        }
        return 1;
    case 0x0038: *len = 3; return 1;
    case 0x0039: *len = 3 + 8; return 1;
    case 0x003A: *len = 3; return 1;
    case 0x1000: *len = 3 + 20; return 1;
    case 0x0040: /* GX_AURORA_DRAW_SIZED: u8 draw opcode, u32 byte length, vertex bytes */
        if (pos + 8 > n) {
            return 0;
        }
        bytes = rd32(s + pos + 4);
        *len = 8 + (size_t)bytes;
        if (bytes != 0) {
            uint32_t h = 2166136261u;
            size_t take = bytes < 96 ? bytes : 96;

            if (pos + *len > n) {
                return 0;
            }
            h = fnv32(h, s[pos + 3]);
            h = fnv32(h, bytes);
            h = fnv(h, s + pos + 8, take);
            assign_ctx(w, t, h);
        }
        return 1;
    case 0x0041: /* GX_AURORA_DRAW_INDEXED: u8 draw opcode, u16 vertex count, u32 index count, indices, vertices */
        if (pos + 10 > n) {
            return 0;
        }
        fmt = s[pos + 3] & 7;
        count = rd16(s + pos + 4);
        idx = rd32(s + pos + 6);
        vs = vtx_size(w, (int)fmt);
        if (vs < 0) {
            return 0;
        }
        *len = 10 + (size_t)idx * 2 + (size_t)count * (size_t)vs;
        if (pos + *len > n) {
            return 0;
        }
        {
            uint32_t h = 2166136261u;
            size_t vpos = pos + 10 + (size_t)idx * 2;
            size_t take = (size_t)count * (size_t)vs;

            take = take < 96 ? take : 96;
            h = fnv32(h, s[pos + 3]);
            h = fnv32(h, count);
            h = fnv32(h, idx);
            h = fnv(h, s + vpos, take);
            assign_ctx(w, t, h);
        }
        return 1;
    default:
        return 0;
    }
}

/* Walks t->data[0..stream_size); fills the matrix records and the DRAWDONE offsets. Returns 1 when the stream ended exactly where
 * it should. */
static int walk_stream(Tick* t, const uint8_t* s, size_t n)
{
    Walker w;
    size_t pos = 0;
    uint32_t addr, count, reg;

    memset(&w, 0, sizeof(w));
    w.s = s;
    w.n = n;
    t->nmats = 0;
    t->nsh = 0;
    t->nsh_moving = 0;
    t->ndd = 0;
    t->nrefs = 0;
    t->n_indx = 0;
    t->blocks_ok = 0;
    g_occ_epoch++;
    while (pos < n && w.fail == NULL) {
        uint8_t cmd = s[pos];
        uint8_t op = cmd & 0xF8;
        size_t len = 0;

        if (cmd >= 0x80) { /* draw */
            uint32_t cnt;
            int vs;

            if (pos + 3 > n) {
                walker_fail(&w, "draw header overrun", pos);
                break;
            }
            cnt = rd16(s + pos + 1);
            vs = vtx_size(&w, cmd & 7);
            if (vs < 0) {
                walker_fail(&w, "bad vertex format", pos);
                break;
            }
            len = 3 + (size_t)cnt * (size_t)vs;
            if (pos + len > n) {
                walker_fail(&w, "draw data overrun", pos);
                break;
            }
            {
                uint32_t h = 2166136261u;
                size_t take = (size_t)cnt * (size_t)vs;

                take = take < 96 ? take : 96;
                h = fnv32(h, cmd);
                h = fnv32(h, cnt);
                h = fnv(h, s + pos + 3, take);
                assign_ctx(&w, t, h);
            }
            {
                static int kill_vs = -2; /* experiment: PORT_FRAMEGEN_KILL_VS=<vertex size> turns the draws with that vertex size into NOPs */

                if (kill_vs == -2) {
                    const char* kv = getenv("PORT_FRAMEGEN_KILL_VS");

                    kill_vs = kv != NULL ? atoi(kv) : -1;
                }
                if (kill_vs == vs) {
                    memset((uint8_t*)(uintptr_t)(s + pos), 0, len);
                }
            }
            pos += len;
            continue;
        }
        switch (op) {
        case 0x00:
            pos += 1;
            break;
        case 0x08: /* CP register */
            if (pos + 6 > n) {
                walker_fail(&w, "CP overrun", pos);
                break;
            }
            {
                uint32_t a = s[pos + 1], v = rd32(s + pos + 2);

                if (a == 0x50) {
                    w.vcd_lo = v;
                } else if (a == 0x60) {
                    w.vcd_hi = v;
                } else if (a >= 0x70 && a < 0x78) {
                    w.vat_a[a - 0x70] = v;
                } else if (a >= 0x80 && a < 0x88) {
                    w.vat_b[a - 0x80] = v;
                } else if (a >= 0x90 && a < 0x98) {
                    w.vat_c[a - 0x90] = v;
                }
            }
            pos += 6;
            break;
        case 0x10: /* XF registers */
            if (pos + 5 > n) {
                walker_fail(&w, "XF header overrun", pos);
                break;
            }
            reg = rd32(s + pos + 1);
            count = ((reg >> 16) & 0xFFFF) + 1;
            addr = reg & 0xFFFF;
            len = 5 + (size_t)count * 4;
            if (pos + len > n) {
                walker_fail(&w, "XF data overrun", pos);
                break;
            }
            if (addr == 0x101A && count == 6) {
                w.vp_hash = fnv(2166136261u, s + pos + 5, 24);
            }
            note_matrix(&w, t, pos, addr, count);
            pos += len;
            break;
        case 0x20:
        case 0x28:
        case 0x30:
        case 0x38:
            t->n_indx++;
            pos += 5;
            break;
        case 0x40:
            pos += 9;
            break;
        case 0x48:
            pos += 1;
            break;
        case 0x50:
            if (!walk_aurora(&w, t, pos, &len) || pos + len > n) {
                walker_fail(&w, "unknown or truncated Aurora command", pos);
                break;
            }
            pos += len;
            break;
        case 0x60: /* BP register */
            if (pos + 5 > n) {
                walker_fail(&w, "BP overrun", pos);
                break;
            }
            if ((rd32(s + pos + 1) >> 24) == 0x45) { /* GX_BP_REG_DRAWDONE */
                tick_add_dd(t, (uint32_t)pos);
            }
            pos += 5;
            break;
        default:
            walker_fail(&w, "unknown opcode", pos);
            break;
        }
    }
    if (w.fail == NULL && pos != n) {
        walker_fail(&w, "stream does not end on a command", pos);
    }
    if (w.fail != NULL) {
        if (port_debug(PORT_DBG_TRACE_DISPLAY)) {
            printf("[framegen] stream walk failed: %s at %zu of %zu (opcode %02X)\n", w.fail, w.fail_pos, n,
                   w.fail_pos < n ? s[w.fail_pos] : 0);
        }
        return 0;
    }
    /* position matrices waiting for a draw that never came belong to no draw */
    assign_ctx(&w, t, 0);
    return 1;
}

int port_framegen_test_walk(const uint8_t* stream, uint32_t size, int* mats, int* drawdone)
{
    Tick t;
    int ok;

    memset(&t, 0, sizeof(t));
    ok = walk_stream(&t, stream, size);
    *mats = t.nmats;
    *drawdone = t.ndd;
    tick_free(&t);
    return ok;
}

int port_framegen_test_pair(const uint8_t* prev, uint32_t pn, const uint8_t* cur, uint32_t cn, int* pairs, int* moving, int* jumps)
{
    Tick a, b;
    uint32_t* tab;
    size_t tabsize = 1024;
    int ok;

    read_params();
    memset(&a, 0, sizeof(a));
    memset(&b, 0, sizeof(b));
    ok = walk_stream(&a, prev, pn);
    a.valid = ok;
    ok = ok && walk_stream(&b, cur, cn);
    if (ok) {
        tab = (uint32_t*)calloc(tabsize, sizeof(uint32_t));
        pair_ticks(&b, &a, &tab, &tabsize);
        free(tab);
        *pairs = b.pairs;
        *moving = b.moving;
        *jumps = b.jumps;
    }
    tick_free(&a);
    tick_free(&b);
    return ok;
}

/* ---- interpolation math -------------------------------------------------------------------------------------------------- */

/* m = Q * S with Q a rotation (Gram-Schmidt on the columns, mirrored if the determinant is negative) and S whatever is left
 * (scale, shear). Returns 0 for a degenerate matrix. q is the quaternion (x, y, z, w) of Q. */
static int decompose3(const double m[3][3], double q[4], float s[9])
{
    double c[3][3]; /* c[j] is column j of m */
    double u[3][3]; /* orthonormal columns */
    double norm, d, tr;
    int i, j;

    for (j = 0; j < 3; j++) {
        for (i = 0; i < 3; i++) {
            c[j][i] = m[i][j];
        }
    }
    for (j = 0; j < 3; j++) {
        double r[3] = { c[j][0], c[j][1], c[j][2] };
        int k;

        for (k = 0; k < j; k++) {
            d = r[0] * u[k][0] + r[1] * u[k][1] + r[2] * u[k][2];
            r[0] -= d * u[k][0], r[1] -= d * u[k][1], r[2] -= d * u[k][2];
        }
        norm = sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
        if (norm < 1e-6) {
            return 0;
        }
        u[j][0] = r[0] / norm, u[j][1] = r[1] / norm, u[j][2] = r[2] / norm;
    }
    /* proper rotation */
    d = u[0][0] * (u[1][1] * u[2][2] - u[1][2] * u[2][1]) - u[0][1] * (u[1][0] * u[2][2] - u[1][2] * u[2][0]) +
        u[0][2] * (u[1][0] * u[2][1] - u[1][1] * u[2][0]);
    if (d < 0) {
        u[2][0] = -u[2][0], u[2][1] = -u[2][1], u[2][2] = -u[2][2];
    }
    /* S = Q^T * m */
    for (i = 0; i < 3; i++) {
        for (j = 0; j < 3; j++) {
            s[i * 3 + j] = (float)(u[i][0] * m[0][j] + u[i][1] * m[1][j] + u[i][2] * m[2][j]);
        }
    }
    /* Q[i][j] = u[j][i]; quaternion */
    {
        double r00 = u[0][0], r10 = u[0][1], r20 = u[0][2];
        double r01 = u[1][0], r11 = u[1][1], r21 = u[1][2];
        double r02 = u[2][0], r12 = u[2][1], r22 = u[2][2];

        tr = r00 + r11 + r22;
        if (tr > 0) {
            double k = sqrt(tr + 1.0) * 2.0;

            q[3] = 0.25 * k, q[0] = (r21 - r12) / k, q[1] = (r02 - r20) / k, q[2] = (r10 - r01) / k;
        } else if (r00 > r11 && r00 > r22) {
            double k = sqrt(1.0 + r00 - r11 - r22) * 2.0;

            q[3] = (r21 - r12) / k, q[0] = 0.25 * k, q[1] = (r01 + r10) / k, q[2] = (r02 + r20) / k;
        } else if (r11 > r22) {
            double k = sqrt(1.0 + r11 - r00 - r22) * 2.0;

            q[3] = (r02 - r20) / k, q[0] = (r01 + r10) / k, q[1] = 0.25 * k, q[2] = (r12 + r21) / k;
        } else {
            double k = sqrt(1.0 + r22 - r00 - r11) * 2.0;

            q[3] = (r10 - r01) / k, q[0] = (r02 + r20) / k, q[1] = (r12 + r21) / k, q[2] = 0.25 * k;
        }
        norm = sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
        q[0] /= norm, q[1] /= norm, q[2] /= norm, q[3] /= norm;
    }
    return 1;
}

static void quat_to_mat(const double q[4], double r[3][3])
{
    double x = q[0], y = q[1], z = q[2], w = q[3];

    r[0][0] = 1 - 2 * (y * y + z * z), r[0][1] = 2 * (x * y - z * w), r[0][2] = 2 * (x * z + y * w);
    r[1][0] = 2 * (x * y + z * w), r[1][1] = 1 - 2 * (x * x + z * z), r[1][2] = 2 * (y * z - x * w);
    r[2][0] = 2 * (x * z - y * w), r[2][1] = 2 * (y * z + x * w), r[2][2] = 1 - 2 * (x * x + y * y);
}

/* qa and qb of one pair, qb flipped into qa's hemisphere; returns the rotation between them in radians. */
static double quat_align(const float qa_in[4], float qb[4])
{
    double dot = (double)qa_in[0] * qb[0] + (double)qa_in[1] * qb[1] + (double)qa_in[2] * qb[2] + (double)qa_in[3] * qb[3];

    if (dot < 0) {
        qb[0] = -qb[0], qb[1] = -qb[1], qb[2] = -qb[2], qb[3] = -qb[3];
        dot = -dot;
    }
    if (dot > 1.0) {
        dot = 1.0;
    }
    return 2.0 * acos(dot);
}

static void slerp(const float a[4], const float b[4], double t, double out[4])
{
    double dot = (double)a[0] * b[0] + (double)a[1] * b[1] + (double)a[2] * b[2] + (double)a[3] * b[3];
    double wa, wb, n;
    int i;

    if (dot > 0.9995) {
        wa = 1.0 - t, wb = t;
    } else {
        double th = acos(dot), sn = sin(th);

        wa = sin((1.0 - t) * th) / sn;
        wb = sin(t * th) / sn;
    }
    for (i = 0; i < 4; i++) {
        out[i] = wa * a[i] + wb * b[i];
    }
    n = sqrt(out[0] * out[0] + out[1] * out[1] + out[2] * out[2] + out[3] * out[3]);
    for (i = 0; i < 4; i++) {
        out[i] /= n;
    }
}

/* ---- jump thresholds (tunable from the environment for experiments) ------------------------------------------------------ */

static double g_jump_trans = 0.35;   /* a translation larger than this fraction of the object's distance in one tick is a jump */
static double g_jump_rot = 100.0;    /* a rotation larger than this many degrees in one tick is a jump */
static double g_cam_rot = 30.0;    /* a camera that turns more than this many degrees in one tick has cut */
static double g_cam_trans = 0.6;   /* ... or moves more than this fraction of the distance of what stands still */
static int g_cam_enabled = 1;
static int g_inst_enabled = 1;       /* PORT_FRAMEGEN_INST=0 pairs identical models by draw order only (the behaviour before 2026-10-11) */
static int g_shadow_enabled = 1;     /* PORT_FRAMEGEN_SHADOW=0 leaves the shadow texture matrices at the tick's end value (the behaviour before 2026-10-11) */
static double g_jump_scale = 4.0;    /* a change of scale by more than this factor is a jump */
static int g_params_read;

static void read_params(void)
{
    const char* v;

    if (g_params_read) {
        return;
    }
    g_params_read = 1;
    if ((v = getenv("PORT_FRAMEGEN_JUMP_TRANS")) != NULL) {
        g_jump_trans = atof(v);
    }
    if ((v = getenv("PORT_FRAMEGEN_JUMP_ROT")) != NULL) {
        g_jump_rot = atof(v);
    }
    if ((v = getenv("PORT_FRAMEGEN_JUMP_SCALE")) != NULL) {
        g_jump_scale = atof(v);
    }
    if ((v = getenv("PORT_FRAMEGEN_CAM")) != NULL) {
        g_cam_enabled = atoi(v) != 0; /* 0: judge every object by its own motion in view space, as before the camera estimate */
    }
    if ((v = getenv("PORT_FRAMEGEN_CAM_ROT")) != NULL) {
        g_cam_rot = atof(v);
    }
    if ((v = getenv("PORT_FRAMEGEN_CAM_TRANS")) != NULL) {
        g_cam_trans = atof(v);
    }
    if ((v = getenv("PORT_FRAMEGEN_INST")) != NULL) {
        g_inst_enabled = atoi(v) != 0;
    }
    if ((v = getenv("PORT_FRAMEGEN_SHADOW")) != NULL) {
        g_shadow_enabled = atoi(v) != 0; /* 0: the shadow texture matrices keep the tick's value in every present (the behaviour before 2026-10-11) */
    }
    if ((v = getenv("PORT_FRAMEGEN_INST_AMB")) != NULL) { /* "<relative>[,<absolute per sampled write>]": when another match counts as nearly as good */
        double rel = -1.0, ab = -1.0;

        if (sscanf(v, "%lf,%lf", &rel, &ab) >= 1) {
            fg_set_params(rel, ab, 0);
        }
    }
}

/*
 * Prepares the interpolation of one pair of matrix writes. `a` is the previous tick's value, `b` this tick's. Returns 0 and
 * leaves `it` with mode 0 when the pair is equal or refused; *jump is set when it was refused because it jumped.
 */
static int make_interp(Interp* it, int kind, const float* a, const float* b, int nwords, int* jump)
{
    int i, same = 1;

    *jump = 0;
    it->mode = 0;
    it->cam = 0;
    for (i = 0; i < nwords; i++) {
        uint32_t ua, ub;

        memcpy(&ua, &a[i], 4);
        memcpy(&ub, &b[i], 4);
        if (ua != ub) {
            same = 0;
            break;
        }
    }
    if (same) {
        return 0;
    }
    for (i = 0; i < nwords; i++) {
        if (!(fabsf(a[i]) < 1e30f) || !(fabsf(b[i]) < 1e30f)) { /* NaN / inf: leave alone */
            return 0;
        }
    }
    if (kind == KIND_PROJ) {
        /* six parameters; the type word is not touched. A change of more than 25 percent of a scale is a cut. */
        static const int scale_idx[2] = { 0, 2 };
        int k;
        uint32_t ta, tb;

        memcpy(&ta, &a[6], 4);
        memcpy(&tb, &b[6], 4);
        if (ta != tb) {
            *jump = 1; /* a perspective camera against an orthographic one: not the same camera */
            return 0;
        }
        if (port_display_hud_projection(a) || port_display_hud_projection(b)) {
            /* The 2D HUD's camera is not interpolated (the HUD steps at 30 Hz by design). In widescreen the HUD layer sends one
             * projection per anchor change (left, centre and right differ in the x translation) and their number changes whenever
             * a HUD item appears, goes or crosses a third, so pairing by occurrence joined one anchor's projection to another's and
             * the in-between presents slid whole panels sideways (docs/display.md, "Anchor changes"). */
            return 0;
        }

        for (k = 0; k < 2; k++) {
            double pa = a[scale_idx[k]], pb = b[scale_idx[k]];
            double m = fabs(pa) > fabs(pb) ? fabs(pa) : fabs(pb);

            if (m > 0 && fabs(pa - pb) > 0.25 * m) {
                *jump = 1;
                return 0;
            }
        }
        it->mode = 1;
        it->nlerp = 6;
        memcpy(it->a, a, 6 * sizeof(float));
        return 1;
    }
    {
        double ma[3][3], mb[3][3], qa[4], qb[4];
        float sa[9], sb[9];
        int stride = nwords == 12 ? 4 : 3;
        int j;
        int ok_a, ok_b;

        for (i = 0; i < 3; i++) {
            for (j = 0; j < 3; j++) {
                ma[i][j] = a[i * stride + j];
                mb[i][j] = b[i * stride + j];
            }
        }
        ok_a = decompose3(ma, qa, sa);
        ok_b = decompose3(mb, qb, sb);
        if (kind == KIND_POS) {
            double ta[3] = { a[3], a[7], a[11] }, tb[3] = { b[3], b[7], b[11] };
            double dt = sqrt((ta[0] - tb[0]) * (ta[0] - tb[0]) + (ta[1] - tb[1]) * (ta[1] - tb[1]) + (ta[2] - tb[2]) * (ta[2] - tb[2]));
            double la = sqrt(ta[0] * ta[0] + ta[1] * ta[1] + ta[2] * ta[2]), lb = sqrt(tb[0] * tb[0] + tb[1] * tb[1] + tb[2] * tb[2]);
            double ref = la > lb ? la : lb;

            if (dt > g_jump_trans * ref + 1e-3) {
                *jump = 1;
                return 0;
            }
            it->dt_rel = (float)(dt / (ref > 1e-6 ? ref : 1e-6));
        }
        if (ok_a && ok_b) {
            float fa[4], fb[4];
            double ang, sc_a, sc_b;

            for (i = 0; i < 4; i++) {
                fa[i] = (float)qa[i], fb[i] = (float)qb[i];
            }
            ang = quat_align(fa, fb);
            if (ang > g_jump_rot * 3.14159265358979 / 180.0) {
                *jump = 1;
                return 0;
            }
            it->rot_deg = (float)(ang * 180.0 / 3.14159265358979);
            sc_a = cbrt(fabs(ma[0][0] * (ma[1][1] * ma[2][2] - ma[1][2] * ma[2][1]) - ma[0][1] * (ma[1][0] * ma[2][2] - ma[1][2] * ma[2][0]) +
                             ma[0][2] * (ma[1][0] * ma[2][1] - ma[1][1] * ma[2][0])));
            sc_b = cbrt(fabs(mb[0][0] * (mb[1][1] * mb[2][2] - mb[1][2] * mb[2][1]) - mb[0][1] * (mb[1][0] * mb[2][2] - mb[1][2] * mb[2][0]) +
                             mb[0][2] * (mb[1][0] * mb[2][1] - mb[1][1] * mb[2][0])));
            if (sc_a > 1e-6 && sc_b > 1e-6 && (sc_a > g_jump_scale * sc_b || sc_b > g_jump_scale * sc_a)) {
                *jump = 1;
                return 0;
            }
            memcpy(it->q0, fa, sizeof(fa));
            memcpy(it->q1, fb, sizeof(fb));
            memcpy(it->s0, sa, sizeof(sa));
            memcpy(it->s1, sb, sizeof(sb));
            if (kind == KIND_POS) {
                it->t0[0] = a[3], it->t0[1] = a[7], it->t0[2] = a[11];
                it->t1[0] = b[3], it->t1[1] = b[7], it->t1[2] = b[11];
                it->mode = 2;
            } else {
                it->mode = 3;
            }
            return 1;
        }
        /* degenerate (a hidden object scaled to nothing, a collapsed matrix): move the numbers linearly */
        it->mode = 1;
        it->nlerp = (uint8_t)nwords;
        memcpy(it->a, a, (size_t)nwords * sizeof(float));
        return 1;
    }
}

/* The camera's motion at a point of the interval, for the whole present (the same for every matrix): rotation matrix and translation. */
typedef struct CamEval {
    int ok;
    double r[3][3];
    double t[3];
} CamEval;

static void cam_eval_at(const CamDelta* c, double alpha, CamEval* out)
{
    static const float identity[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
    double q[4];
    int i;

    out->ok = c->ok;
    if (!c->ok) {
        return;
    }
    slerp(identity, c->q, alpha, q);
    quat_to_mat(q, out->r);
    for (i = 0; i < 3; i++) {
        out->t[i] = (double)c->t[i] * alpha;
    }
}

/* out = camera * out for a position (12 words, with translation) or normal (9 words) matrix. */
static void cam_apply(const CamEval* ce, int nwords, float* out)
{
    int stride = nwords == 12 ? 4 : 3;
    double m[3][3], t[3];
    int i, j, k;

    for (i = 0; i < 3; i++) {
        for (j = 0; j < 3; j++) {
            m[i][j] = 0.0;
            for (k = 0; k < 3; k++) {
                m[i][j] += ce->r[i][k] * (double)out[k * stride + j];
            }
        }
    }
    if (nwords == 12) {
        for (i = 0; i < 3; i++) {
            t[i] = ce->r[i][0] * (double)out[3] + ce->r[i][1] * (double)out[7] + ce->r[i][2] * (double)out[11] + ce->t[i];
        }
    }
    for (i = 0; i < 3; i++) {
        for (j = 0; j < 3; j++) {
            out[i * stride + j] = (float)m[i][j];
        }
        if (nwords == 12) {
            out[i * 4 + 3] = (float)t[i];
        }
    }
}

/* b taken back into the previous tick's view space: A = R^T A_b, t = R^T (t_b - c). */
static void cam_unapply(const CamDelta* c, const float* b, int nwords, float* out)
{
    double q[4], r[3][3];
    int stride = nwords == 12 ? 4 : 3;
    int i, j, k;

    q[0] = c->q[0], q[1] = c->q[1], q[2] = c->q[2], q[3] = c->q[3];
    quat_to_mat(q, r);
    for (i = 0; i < 3; i++) {
        for (j = 0; j < 3; j++) {
            double v = 0.0;

            for (k = 0; k < 3; k++) {
                v += r[k][i] * (double)b[k * stride + j]; /* R^T */
            }
            out[i * stride + j] = (float)v;
        }
    }
    if (nwords == 12) {
        double d[3] = { (double)b[3] - c->t[0], (double)b[7] - c->t[1], (double)b[11] - c->t[2] };

        for (i = 0; i < 3; i++) {
            out[i * 4 + 3] = (float)(r[0][i] * d[0] + r[1][i] * d[1] + r[2][i] * d[2]);
        }
    }
}

/* Writes the interpolation at alpha into `out` (nwords floats); b is the current tick's value (the end point). `ce`: the camera's motion at
 * alpha (NULL = none); it is applied to the pairs that were set up against it (Interp.cam). */
static void eval_interp(const Interp* it, const float* b, int nwords, double alpha, float* out, const CamEval* ce)
{
    int i, j;

    if (it->mode == 4) {
        memcpy(out, it->a, (size_t)nwords * sizeof(float));
    } else if (it->mode == 1) {
        const float* end = it->cam ? it->bp : b;

        for (i = 0; i < nwords; i++) {
            out[i] = i < it->nlerp ? (float)(it->a[i] + ((double)end[i] - it->a[i]) * alpha) : end[i];
        }
    } else {
        double q[4], r[3][3], m[3][3];
        double s[9];
        int stride = it->mode == 2 ? 4 : 3;

        slerp(it->q0, it->q1, alpha, q);
        quat_to_mat(q, r);
        for (i = 0; i < 9; i++) {
            s[i] = (double)it->s0[i] + ((double)it->s1[i] - it->s0[i]) * alpha;
        }
        for (i = 0; i < 3; i++) {
            for (j = 0; j < 3; j++) {
                m[i][j] = r[i][0] * s[0 * 3 + j] + r[i][1] * s[1 * 3 + j] + r[i][2] * s[2 * 3 + j];
                out[i * stride + j] = (float)m[i][j];
            }
        }
        if (it->mode == 2) {
            for (i = 0; i < 3; i++) {
                out[i * 4 + 3] = (float)((double)it->t0[i] + ((double)it->t1[i] - it->t0[i]) * alpha);
            }
        }
    }
    if (it->cam && ce != NULL && ce->ok) {
        cam_apply(ce, nwords, out);
    }
}

int port_framegen_test_interpolate(const float* a, const float* b, int nwords, float alpha, float* out)
{
    Interp it;
    int jump;
    int kind = nwords == 12 ? KIND_POS : KIND_NRM;
    int ok;

    read_params();
    ok = make_interp(&it, kind, a, b, nwords, &jump);
    if (jump) {
        return 0;
    }
    if (!ok) {
        memcpy(out, b, (size_t)nwords * sizeof(float));
        return 1;
    }
    eval_interp(&it, b, nwords, alpha, out, NULL);
    return 1;
}

/* ---- pairing ------------------------------------------------------------------------------------------------------------ */

/* PORT_FRAMEGEN_TRACE=2: reports pairs whose interpolation at one half strays far from the componentwise lerp (a sign of a bad
 * decomposition). */
static int g_trace_level;
static void trace_stray(const Interp* it, int kind, const float* a, const float* b, int nwords, uint32_t ctx)
{
    float mid[12], lin[12];
    int i;
    double worst = 0, ref = 0;

    if (it->mode == 0) {
        return;
    }
    eval_interp(it, b, nwords, 0.5, mid, NULL);
    for (i = 0; i < nwords; i++) {
        double l = 0.5 * ((double)a[i] + b[i]);
        double d = fabs((double)mid[i] - l);

        int linear_part = nwords != 12 || (i & 3) != 3; /* not the translation column */

        lin[i] = (float)l;
        if (linear_part) {
            worst = d > worst ? d : worst;
            ref = fabs(l) > ref ? fabs(l) : ref;
        }
    }
    if (worst > 0.08 * ref + 1e-4) {
        printf("[framegen]   stray pair kind %d mode %d ctx %08X: worst %.4f ref %.4f\n    a:", kind, it->mode, ctx, worst, ref);
        for (i = 0; i < nwords; i++) {
            printf(" %.4f", a[i]);
        }
        printf("\n    b:");
        for (i = 0; i < nwords; i++) {
            printf(" %.4f", b[i]);
        }
        printf("\n    mid:");
        for (i = 0; i < nwords; i++) {
            printf(" %.4f", mid[i]);
        }
        printf("\n");
    }
}

/* ---- the camera's motion ------------------------------------------------------------------------------------------------ */

static void qmul(const double a[4], const double b[4], double o[4])
{
    o[0] = a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1];
    o[1] = a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0];
    o[2] = a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3];
    o[3] = a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2];
}

#define CAM_SAMPLES 384
#define CAM_CANDIDATES 48

/*
 * Finds the camera's motion from the paired position matrices (see CamDelta): for every sampled pair the rotation R = Q_b Q_a^T and the
 * translation c = t_b - R t_a, then the (R, c) that most pairs agree with (everything that stands still agrees exactly, up to float
 * rounding; a moving object does not agree with anything). It needs at least a sixth of the sample to agree.
 */
static void estimate_camera(Tick* cur, const Tick* prev)
{
    static double sq[CAM_SAMPLES][4], st[CAM_SAMPLES][3], sd[CAM_SAMPLES];
    CamDelta* cam = &cur->cam;
    int npos = 0, ns = 0, stride, i, k, c, best = -1, bestn = 0;

    memset(cam, 0, sizeof(*cam));
    for (i = 0; i < cur->nmats; i++) {
        const MatRec* r = &cur->mats[i];

        npos += r->kind == KIND_POS && r->pair >= 0 && r->nwords == 12;
    }
    if (npos < 8) {
        return;
    }
    stride = (npos + CAM_SAMPLES - 1) / CAM_SAMPLES;
    for (i = 0, k = 0; i < cur->nmats && ns < CAM_SAMPLES; i++) {
        const MatRec* r = &cur->mats[i];
        const float* a;
        double ma[3][3], mb[3][3], qa[4], qb[4], qc[4], rd[3][3], ta[3], tb[3], ca[4];
        float sa[9], sb[9];
        int x, y;

        if (r->kind != KIND_POS || r->pair < 0 || r->nwords != 12 || (k++ % stride) != 0) {
            continue;
        }
        a = prev->mats[r->pair].v;
        for (x = 0; x < 3; x++) {
            for (y = 0; y < 3; y++) {
                ma[x][y] = a[x * 4 + y];
                mb[x][y] = r->v[x * 4 + y];
            }
        }
        if (!decompose3(ma, qa, sa) || !decompose3(mb, qb, sb)) {
            continue;
        }
        ca[0] = -qa[0], ca[1] = -qa[1], ca[2] = -qa[2], ca[3] = qa[3];
        qmul(qb, ca, qc); /* R = Q_b Q_a^T */
        if (qc[3] < 0.0) {
            qc[0] = -qc[0], qc[1] = -qc[1], qc[2] = -qc[2], qc[3] = -qc[3];
        }
        quat_to_mat(qc, rd);
        ta[0] = a[3], ta[1] = a[7], ta[2] = a[11];
        tb[0] = r->v[3], tb[1] = r->v[7], tb[2] = r->v[11];
        for (x = 0; x < 3; x++) {
            st[ns][x] = tb[x] - (rd[x][0] * ta[0] + rd[x][1] * ta[1] + rd[x][2] * ta[2]);
            sq[ns][x] = qc[x];
        }
        sq[ns][3] = qc[3];
        {
            double da = sqrt(ta[0] * ta[0] + ta[1] * ta[1] + ta[2] * ta[2]);
            double db = sqrt(tb[0] * tb[0] + tb[1] * tb[1] + tb[2] * tb[2]);

            sd[ns] = da > db ? da : db;
        }
        ns++;
    }
    cam->samples = ns;
    if (ns < 8) {
        return;
    }
    {
        int cstride = ns > CAM_CANDIDATES ? ns / CAM_CANDIDATES : 1;

        for (c = 0; c < ns; c += cstride) {
            int n = 0;

            for (i = 0; i < ns; i++) {
                double dot = sq[i][0] * sq[c][0] + sq[i][1] * sq[c][1] + sq[i][2] * sq[c][2] + sq[i][3] * sq[c][3];
                double tol = 2e-5 * (sd[i] > sd[c] ? sd[i] : sd[c]) + 1e-3;

                if (fabs(dot) > 0.999999999 && fabs(st[i][0] - st[c][0]) < tol && fabs(st[i][1] - st[c][1]) < tol &&
                    fabs(st[i][2] - st[c][2]) < tol) {
                    n++;
                }
            }
            if (n > bestn) {
                bestn = n;
                best = c;
            }
        }
    }
    cam->inliers = bestn;
    if (g_trace_level >= 3 && best >= 0) {
        /* the clusters of (rotation, translation) in the sample, largest first: what agrees with what */
        unsigned char used[CAM_SAMPLES];
        int round;

        memset(used, 0, sizeof(used));
        for (round = 0; round < 4; round++) {
            int cb = -1, cn = 0;

            for (c = 0; c < ns; c++) {
                int n = 0;

                if (used[c]) {
                    continue;
                }
                for (i = 0; i < ns; i++) {
                    double dot = sq[i][0] * sq[c][0] + sq[i][1] * sq[c][1] + sq[i][2] * sq[c][2] + sq[i][3] * sq[c][3];
                    double tol = 2e-5 * (sd[i] > sd[c] ? sd[i] : sd[c]) + 1e-3;

                    n += !used[i] && fabs(dot) > 0.999999999 && fabs(st[i][0] - st[c][0]) < tol && fabs(st[i][1] - st[c][1]) < tol &&
                         fabs(st[i][2] - st[c][2]) < tol;
                }
                if (n > cn) {
                    cn = n, cb = c;
                }
            }
            if (cb < 0 || cn < 3) {
                break;
            }
            printf("[framegen]   cluster %d: %d samples, turn %.2f deg, translation %.2f, mean distance of its objects %.1f\n", round, cn,
                   2.0 * acos(fabs(sq[cb][3]) > 1.0 ? 1.0 : fabs(sq[cb][3])) * 180.0 / 3.14159265358979,
                   sqrt(st[cb][0] * st[cb][0] + st[cb][1] * st[cb][1] + st[cb][2] * st[cb][2]), sd[cb]);
            for (i = 0; i < ns; i++) {
                double dot = sq[i][0] * sq[cb][0] + sq[i][1] * sq[cb][1] + sq[i][2] * sq[cb][2] + sq[i][3] * sq[cb][3];
                double tol = 2e-5 * (sd[i] > sd[cb] ? sd[i] : sd[cb]) + 1e-3;

                used[i] |= fabs(dot) > 0.999999999 && fabs(st[i][0] - st[cb][0]) < tol && fabs(st[i][1] - st[cb][1]) < tol &&
                           fabs(st[i][2] - st[cb][2]) < tol;
            }
        }
    }
    if (best < 0 || bestn < 6 || bestn * 6 < ns) {
        return;
    }
    {
        double qs[4] = { 0, 0, 0, 0 }, ts[3] = { 0, 0, 0 }, dist = 0.0, norm;
        int n = 0;

        for (i = 0; i < ns; i++) {
            double dot = sq[i][0] * sq[best][0] + sq[i][1] * sq[best][1] + sq[i][2] * sq[best][2] + sq[i][3] * sq[best][3];
            double tol = 2e-5 * (sd[i] > sd[best] ? sd[i] : sd[best]) + 1e-3;
            double sign = dot < 0 ? -1.0 : 1.0;

            if (fabs(dot) > 0.999999999 && fabs(st[i][0] - st[best][0]) < tol && fabs(st[i][1] - st[best][1]) < tol &&
                fabs(st[i][2] - st[best][2]) < tol) {
                for (k = 0; k < 4; k++) {
                    qs[k] += sign * sq[i][k];
                }
                for (k = 0; k < 3; k++) {
                    ts[k] += st[i][k];
                }
                dist += sd[i];
                n++;
            }
        }
        norm = sqrt(qs[0] * qs[0] + qs[1] * qs[1] + qs[2] * qs[2] + qs[3] * qs[3]);
        if (n == 0 || norm < 1e-9) {
            return;
        }
        for (k = 0; k < 4; k++) {
            qs[k] /= norm;
        }
        if (qs[3] < 0.0) {
            for (k = 0; k < 4; k++) {
                qs[k] = -qs[k];
            }
        }
        for (k = 0; k < 3; k++) {
            ts[k] /= (double)n;
        }
        cam->rot_deg = 2.0 * acos(qs[3] > 1.0 ? 1.0 : qs[3]) * 180.0 / 3.14159265358979;
        {
            double tm = sqrt(ts[0] * ts[0] + ts[1] * ts[1] + ts[2] * ts[2]);

            double med;
            double sorted[CAM_SAMPLES];
            int a, b;

            dist /= (double)n;
            /* the translation is judged against the distance of the scene (the median over the whole sample), not of what stands still with
             * the camera: a battle's monsters are 30 units from the lens and the arena 400, and a dolly of 20 units is a fast move for the
             * first and nothing for the second */
            for (a = 0; a < ns; a++) {
                sorted[a] = sd[a];
            }
            for (a = 1; a < ns; a++) {
                double v = sorted[a];

                for (b = a - 1; b >= 0 && sorted[b] > v; b--) {
                    sorted[b + 1] = sorted[b];
                }
                sorted[b + 1] = v;
            }
            med = sorted[ns / 2];
            cam->rel_trans = tm / (med > 1e-6 ? med : 1e-6);
            if (cam->rot_deg < 0.02 && tm < 2e-3 + 2e-4 * dist) {
                return; /* the camera stood still: nothing to correct, the static things are equal to the bit */
            }
        }
        for (k = 0; k < 4; k++) {
            cam->q[k] = (float)qs[k];
        }
        for (k = 0; k < 3; k++) {
            cam->t[k] = (float)ts[k];
        }
        cam->ok = 1;
    }
}

/* Flags in a block's first status word (pair_ticks): one of its position matrices jumped / one moved with the camera instead of the world. */
#define BST_JUMP 1
#define BST_NOCAM 2

static void ensure_blocks(Tick* t)
{
    if (!t->blocks_ok) {
        fg_blocks_build(&t->fg, t->mats, t->nmats);
        t->blocks_ok = 1;
    }
}

/* Is b' (b taken back into the previous view space) the same as a up to what the camera estimate can resolve: a thing that stands still. */
static int camera_only(const float* a, const float* bp, int nwords)
{
    int stride = nwords == 12 ? 4 : 3, i, j;
    double lin = 0.0, d = 0.0, tol;

    for (i = 0; i < 3; i++) {
        for (j = 0; j < 3; j++) {
            double x = fabs((double)a[i * stride + j]);

            lin = x > lin ? x : lin;
            d = fmax(d, fabs((double)a[i * stride + j] - (double)bp[i * stride + j]));
        }
    }
    if (d > 1e-4 * (lin > 1e-6 ? lin : 1.0)) {
        return 0;
    }
    if (nwords == 12) {
        double da = sqrt((double)a[3] * a[3] + (double)a[7] * a[7] + (double)a[11] * a[11]);
        double db = sqrt((double)bp[3] * bp[3] + (double)bp[7] * bp[7] + (double)bp[11] * bp[11]);

        tol = 2e-5 * (da > db ? da : db) + 1e-3;
        if (fabs((double)a[3] - bp[3]) > tol || fabs((double)a[7] - bp[7]) > tol || fabs((double)a[11] - bp[11]) > tol) {
            return 0;
        }
    }
    return 1;
}

/* Pairs the matrix writes of `cur` with those of `prev`. Fills cur->paired with the records that move. */
static void pair_ticks(Tick* cur, Tick* prev, uint32_t** tabp, size_t* tabsizep)
{
    int i, np = 0, pos_pairs = 0, pos_jumps = 0;
    uint32_t* tab;
    size_t tabsize;
    uint32_t mask;
    int32_t* bst; /* per block: flags and counts of the position matrices that were paired and that jumped (see BST_*) */
    int use_inst, bi;

    cur->pairs = cur->moving = cur->jumps = cur->cut = 0;
    cur->npaired = 0;
    memset(&cur->cam, 0, sizeof(cur->cam));
    memset(&cur->minfo, 0, sizeof(cur->minfo));
    if (prev == NULL || !prev->valid || prev->nmats == 0) {
        return;
    }
    /* index of the previous tick's writes */
    while (*tabsizep < (size_t)prev->nmats * 2 + 16) {
        *tabsizep *= 2;
        free(*tabp);
        *tabp = (uint32_t*)calloc(*tabsizep, sizeof(uint32_t));
    }
    tab = *tabp;
    tabsize = *tabsizep;
    mask = (uint32_t)tabsize - 1;
    memset(tab, 0, tabsize * sizeof(uint32_t));
    for (i = 0; i < prev->nmats; i++) {
        const MatRec* r = &prev->mats[i];
        uint32_t h = key_hash(r->kind, r->slot, r->ctx) ^ (uint32_t)r->occ * 2654435761u;
        uint32_t k = h & mask;

        while (tab[k] != 0) {
            k = (k + 1) & mask;
        }
        tab[k] = (uint32_t)i + 1;
    }
    /* which of the previous tick's writes is this tick's write */
    for (i = 0; i < cur->nmats; i++) {
        MatRec* r = &cur->mats[i];
        uint32_t h = key_hash(r->kind, r->slot, r->ctx) ^ (uint32_t)r->occ * 2654435761u;
        uint32_t k = h & mask;

        r->pair = -1;
        while (tab[k] != 0) {
            const MatRec* p = &prev->mats[tab[k] - 1];

            if (p->kind == r->kind && p->slot == r->slot && p->ctx == r->ctx && p->occ == r->occ && p->nwords == r->nwords) {
                r->pair = (int32_t)(tab[k] - 1);
                break;
            }
            k = (k + 1) & mask;
        }
        r->cand = r->pair;
        r->why = 0;
        cur->pairs += r->pair >= 0;
    }
    /* models drawn from the same data (identical streams) are told apart by how they moved, not by the order they were drawn in: first by the
     * values as written (the camera estimate wants plausible pairs; a block that is not clear keeps the draw order's partner for now) */
    ensure_blocks(cur);
    use_inst = g_inst_enabled;
    if (use_inst) {
        ensure_blocks(prev);
        fg_match(&cur->fg, cur->mats, NULL, &prev->fg, prev->mats, &cur->minfo);
        fg_apply(&cur->fg, cur->mats, &prev->fg, prev->mats, 0);
    }
    /* the camera's own motion, then every object judged by its motion on top of it */
    if (g_cam_enabled) {
        estimate_camera(cur, prev);
        if (cur->cam.ok && (cur->cam.rot_deg > g_cam_rot || cur->cam.rel_trans > g_cam_trans)) {
            /* the camera cut: it jumped, and everything that stands still with it */
            cur->cut = 1;
            for (i = 0; i < cur->nmats; i++) {
                cur->mats[i].pair = -1;
                cur->mats[i].why = 2;
                cur->it[i].mode = 0;
            }
            cur->moving = 0;
            return;
        }
    }
    if (use_inst && cur->fg.handled > 0) {
        /* with the camera moving, match again on the models' own motion (taken back into the previous view space); then a block that is not clear
         * is left unpaired */
        if (cur->cam.ok) {
            float* cv = (float*)malloc((size_t)cur->nmats * 12 * sizeof(float));

            if (cv != NULL) {
                for (i = 0; i < cur->nmats; i++) {
                    const MatRec* r = &cur->mats[i];

                    if (r->bi >= 0 && r->kind != KIND_PROJ) {
                        cam_unapply(&cur->cam, r->v, r->nwords, cv + 12 * (size_t)i);
                    }
                }
                fg_match(&cur->fg, cur->mats, cv, &prev->fg, prev->mats, &cur->minfo);
                free(cv);
            }
        }
        fg_apply(&cur->fg, cur->mats, &prev->fg, prev->mats, 1);
        cur->pairs = 0;
        for (i = 0; i < cur->nmats; i++) {
            cur->pairs += cur->mats[i].pair >= 0;
        }
    }
    bst = (int32_t*)calloc((size_t)(cur->fg.nblk + 1) * 3, sizeof(int32_t));
    for (i = 0; i < cur->nmats; i++) {
        MatRec* r = &cur->mats[i];

        if (r->pair < 0 || r->kind == KIND_NRM) {
            continue; /* a normal matrix is decided below, with the position matrix of the same draw */
        }
        {
            const float* a = prev->mats[r->pair].v;
            int jump = 0, ok;

            if (r->kind == KIND_POS) {
                pos_pairs++;
                if (r->bi >= 0) {
                    bst[3 * r->bi + 1]++;
                }
            }
            if (r->kind == KIND_POS && cur->cam.ok) {
                float bp[12];

                /* 1. it moves with the world: its motion is what is left after the camera's */
                cam_unapply(&cur->cam, r->v, 12, bp);
                if (camera_only(a, bp, 12)) {
                    Interp* it = &cur->it[i];

                    memset(it, 0, sizeof(*it));
                    it->mode = 4;
                    it->cam = 1;
                    memcpy(it->a, a, 12 * sizeof(float));
                    cur->moving++;
                    continue;
                }
                ok = make_interp(&cur->it[i], KIND_POS, a, bp, 12, &jump);
                if (!jump) {
                    cur->it[i].cam = 1;
                    memcpy(cur->it[i].bp, bp, sizeof(bp));
                    if (ok) {
                        cur->moving++;
                    }
                    continue;
                }
                /* 2. it moves with the camera (a sky dome, something attached to the view): the old judgement, in view space */
                ok = make_interp(&cur->it[i], KIND_POS, a, r->v, 12, &jump);
                if (!jump && r->bi >= 0) {
                    bst[3 * r->bi] |= BST_NOCAM;
                }
            } else {
                ok = make_interp(&cur->it[i], r->kind, a, r->v, r->nwords, &jump);
            }
            if (jump) {
                cur->jumps++;
                if (r->kind == KIND_POS) {
                    pos_jumps++;
                    if (r->bi >= 0) {
                        bst[3 * r->bi] |= BST_JUMP;
                        bst[3 * r->bi + 2]++;
                    }
                }
                r->pair = -1;
                r->why = 1;
            } else if (ok) {
                cur->moving++;
                if (g_trace_level >= 2) {
                    trace_stray(&cur->it[i], r->kind, a, r->v, r->nwords, r->ctx);
                }
            }
        }
    }
    /* a scene cut: most of the objects jumped */
    if (pos_pairs >= 6 && pos_jumps * 100 > pos_pairs * 35) {
        cur->cut = 1;
        for (i = 0; i < cur->nmats; i++) {
            cur->mats[i].pair = -1;
            cur->mats[i].why = 2;
            cur->it[i].mode = 0;
        }
        cur->moving = 0;
        free(bst);
        return;
    }
    /* normal matrices follow their draw's position matrix */
    for (i = 0; i < cur->nmats; i++) {
        MatRec* r = &cur->mats[i];
        const float* a;
        int refused = 0, nocam = 0, jump = 0, ok;

        if (r->kind != KIND_NRM || r->pair < 0) {
            continue;
        }
        refused = r->bi >= 0 && (bst[3 * r->bi] & BST_JUMP) != 0;
        nocam = r->bi >= 0 && (bst[3 * r->bi] & BST_NOCAM) != 0;
        if (refused) {
            cur->jumps++;
            r->pair = -1;
            r->why = 1;
            continue;
        }
        a = prev->mats[r->pair].v;
        if (cur->cam.ok && !nocam) {
            float bp[9];

            cam_unapply(&cur->cam, r->v, 9, bp);
            if (camera_only(a, bp, 9)) {
                Interp* it = &cur->it[i];

                memset(it, 0, sizeof(*it));
                it->mode = 4;
                it->cam = 1;
                memcpy(it->a, a, 9 * sizeof(float));
                cur->moving++;
                continue;
            }
            ok = make_interp(&cur->it[i], KIND_NRM, a, bp, 9, &jump);
            if (!jump) {
                cur->it[i].cam = 1;
                memcpy(cur->it[i].bp, bp, sizeof(bp));
            }
        } else {
            ok = make_interp(&cur->it[i], r->kind, a, r->v, r->nwords, &jump);
        }
        if (jump) {
            cur->jumps++;
            r->pair = -1;
            r->why = 1;
        } else if (ok) {
            cur->moving++;
        }
    }
    /* identical models: a block that was matched with a partner it moved a teleport's distance from (a quarter of its position matrices or more
     * jumped) was probably matched with the wrong model: all of it steps, it is not blended with anything */
    if (use_inst) {
        for (bi = 0; bi < cur->fg.nblk; bi++) {
            const FgBlk* blk = &cur->fg.blk[bi];
            int t;

            if (!blk->handled || (bst[3 * bi] & BST_JUMP) == 0 || bst[3 * bi + 2] * 4 < bst[3 * bi + 1]) {
                continue;
            }
            for (t = 0; t < blk->count; t++) {
                int idx = cur->fg.rec[blk->rfirst + t];
                MatRec* r = &cur->mats[idx];

                if (r->pair >= 0) {
                    cur->moving -= cur->it[idx].mode != 0;
                    cur->it[idx].mode = 0;
                    r->pair = -1;
                    r->why = 1;
                    cur->jumps++;
                }
            }
        }
    }
    for (i = 0; i < cur->nmats; i++) {
        if (cur->mats[i].pair >= 0 && cur->it[i].mode != 0) {
            cur->paired[np++] = i;
        }
    }
    cur->npaired = np;
    {
        double sum = 0;
        int n = 0;

        cur->mot_dt_max = cur->mot_dt_avg = cur->mot_rot_max = 0;
        for (i = 0; i < np; i++) {
            const Interp* it = &cur->it[cur->paired[i]];

            if (it->mode == 2) {
                sum += it->dt_rel;
                n++;
                cur->mot_dt_max = it->dt_rel > cur->mot_dt_max ? it->dt_rel : cur->mot_dt_max;
                cur->mot_rot_max = it->rot_deg > cur->mot_rot_max ? it->rot_deg : cur->mot_rot_max;
            }
        }
        cur->mot_dt_avg = n > 0 ? (float)(sum / n) : 0.0f;
    }
    free(bst);
}

/* Appends to the stream the last write of every matrix slot whose last write is interpolated, unchanged, so that the matrix
 * memory Aurora is left with after the replay is the one the live frame would leave. */
/* ---- shadow texture matrices ----------------------------------------------------------------------------------------------- */

/* Length of the linear part of the s or t row of a 3x4 texture matrix (the scale of the shadow map as the receiver sees it). */
static double shadow_row_norm(const float* m, int row)
{
    double x = m[row * 4], y = m[row * 4 + 1], z = m[row * 4 + 2];

    return sqrt(x * x + y * y + z * z);
}

/* The matrix at `alpha` (0 = the previous tick's, 1 = this tick's). */
static void shadow_eval(const ShadowRec* r, double alpha, float* out)
{
    int k;

    for (k = 0; k < 12; k++) {
        out[k] = alpha >= 1.0 ? r->v[k] : alpha <= 0.0 ? r->a[k] : (float)((double)r->a[k] + ((double)r->v[k] - (double)r->a[k]) * alpha);
    }
}

/* Writes the matrices that move into the tick's stream at `alpha` (1 writes the game's own values back). */
static void shadow_patch(Tick* t, double alpha)
{
    int i, k;

    for (i = 0; i < t->nsh; i++) {
        const ShadowRec* r = &t->sh[i];
        float out[12];

        if (r->moving) {
            shadow_eval(r, alpha, out);
            for (k = 0; k < 12; k++) {
                wrf(t->data + r->off + 4 * k, out[k]);
            }
        }
    }
}

/*
 * Pairs the tick's shadow texture matrices with the previous tick's and decides which of them move. A write is paired by what it is (its
 * slot and the draw that follows it, as the matrices are); every write that carries the same value takes the partner of the first one that
 * found one, so that the receivers of one shadow all move the same way (the draw that follows a write is not stable for every mesh: a mesh that
 * is drawn in one tick only would otherwise keep the old matrix). A pair is not interpolated when it is identical, not finite, or when the
 * shadow map's scale changed by more than a quarter in one tick (the shadow camera's projection is refused as a jump by the same rule, and a
 * map drawn with the tick's projection must be read with the tick's matrix).
 */
static void pair_shadow(Tick* cur, const Tick* prev)
{
    int i, j, np = 0, nd = 0;
    uint32_t mask = 0;
    int32_t* tab = NULL;
    int32_t dpair[32]; /* per distinct value of this tick (the first 32): the previous tick's write it takes its partner from, -1 none */
    int dfirst[32];

    cur->nsh_moving = 0;
    for (i = 0; i < cur->nsh; i++) {
        cur->sh[i].pair = -1;
        cur->sh[i].moving = 0;
    }
    if (!g_shadow_enabled || cur->nsh == 0 || prev == NULL || !prev->valid || prev->nsh == 0) {
        return;
    }
    mask = 64;
    while (mask < (uint32_t)prev->nsh * 2) {
        mask *= 2;
    }
    tab = (int32_t*)malloc(mask * sizeof(int32_t));
    if (tab == NULL) {
        return;
    }
    for (i = 0; i < (int)mask; i++) {
        tab[i] = -1;
    }
    mask--;
    for (i = 0; i < prev->nsh; i++) {
        const ShadowRec* p = &prev->sh[i];
        uint32_t k = (key_hash(KIND_SHADOW, p->slot, p->ctx) ^ (uint32_t)p->occ * 2654435761u) & mask;

        while (tab[k] >= 0) {
            k = (k + 1) & mask;
        }
        tab[k] = i;
    }
    for (i = 0; i < cur->nsh; i++) {
        ShadowRec* r = &cur->sh[i];
        uint32_t k = (key_hash(KIND_SHADOW, r->slot, r->ctx) ^ (uint32_t)r->occ * 2654435761u) & mask;

        while (tab[k] >= 0) {
            const ShadowRec* p = &prev->sh[tab[k]];

            if (p->slot == r->slot && p->ctx == r->ctx && p->occ == r->occ) {
                r->pair = tab[k];
                break;
            }
            k = (k + 1) & mask;
        }
        np += r->pair >= 0;
    }
    free(tab);
    if (np == 0) {
        return;
    }
    /* one partner per distinct value */
    for (i = 0; i < cur->nsh; i++) {
        const ShadowRec* r = &cur->sh[i];
        int d;

        for (d = 0; d < nd; d++) {
            if (memcmp(cur->sh[dfirst[d]].v, r->v, sizeof(r->v)) == 0) {
                break;
            }
        }
        if (d == nd) {
            if (nd == 32) {
                continue; /* more than 32 distinct matrices in a tick: the rest keeps its own pairing */
            }
            dfirst[nd] = i;
            dpair[nd++] = -1;
        }
        if (dpair[d] < 0 && r->pair >= 0) {
            dpair[d] = r->pair;
        }
    }
    for (i = 0; i < cur->nsh; i++) {
        ShadowRec* r = &cur->sh[i];
        const ShadowRec* p;
        int d, ok = 1;
        double n0a, n1a, n0b, n1b;

        for (d = 0; d < nd; d++) {
            if (memcmp(cur->sh[dfirst[d]].v, r->v, sizeof(r->v)) == 0) {
                r->pair = dpair[d];
                break;
            }
        }
        if (r->pair < 0) {
            continue;
        }
        p = &prev->sh[r->pair];
        memcpy(r->a, p->v, sizeof(r->a));
        if (memcmp(r->a, r->v, sizeof(r->v)) == 0) {
            continue; /* did not change */
        }
        for (j = 0; j < 12; j++) {
            if (!(fabsf(r->a[j]) < 1e30f) || !(fabsf(r->v[j]) < 1e30f)) {
                ok = 0;
            }
        }
        n0a = shadow_row_norm(r->a, 0), n1a = shadow_row_norm(r->a, 1);
        n0b = shadow_row_norm(r->v, 0), n1b = shadow_row_norm(r->v, 1);
        if (ok && n0a > 0 && n1a > 0 && n0b > 0 && n1b > 0 && fabs(n0a - n0b) <= 0.25 * (n0a > n0b ? n0a : n0b) &&
            fabs(n1a - n1b) <= 0.25 * (n1a > n1b ? n1a : n1b)) {
            r->moving = 1;
            cur->nsh_moving++;
        }
    }
}

static void build_suffix(Tick* t)
{
    int last[KIND_COUNT][32];
    int i, k, j;

    for (k = 0; k < KIND_COUNT; k++) {
        for (j = 0; j < 32; j++) {
            last[k][j] = -1;
        }
    }
    for (i = 0; i < t->nmats; i++) {
        const MatRec* r = &t->mats[i];

        if (r->slot < 32) {
            last[r->kind][r->slot] = i;
        }
    }
    t->size = t->stream_size;
    for (k = 0; k < KIND_COUNT; k++) {
        for (j = 0; j < 32; j++) {
            int idx = last[k][j];
            size_t from, len;

            if (idx < 0 || t->it[idx].mode == 0 || t->mats[idx].pair < 0) {
                continue;
            }
            from = t->mats[idx].off - 5;
            len = 5 + (size_t)t->mats[idx].nwords * 4;
            tick_reserve(t, t->size + len);
            memcpy(t->data + t->size, t->data + from, len);
            t->size += len;
        }
    }
    {
        /* the last shadow texture matrix of every slot, when the replay patched it */
        int lastsh[256];

        for (j = 0; j < 256; j++) {
            lastsh[j] = -1;
        }
        for (i = 0; i < t->nsh; i++) {
            if (t->sh[i].slot < 256) {
                lastsh[t->sh[i].slot] = i;
            }
        }
        for (j = 0; j < 256; j++) {
            int idx = lastsh[j];
            size_t from, len;

            if (idx < 0 || !t->sh[idx].moving) {
                continue;
            }
            from = t->sh[idx].off - 5;
            len = 5 + 12 * 4;
            tick_reserve(t, t->size + len);
            memcpy(t->data + t->size, t->data + from, len);
            t->size += len;
        }
    }
}

/* ---- state --------------------------------------------------------------------------------------------------------------- */

typedef struct Framegen {
    /* settings */
    unsigned settings_gen;
    int hz;               /* 30 = off; 0 = display / unlimited */
    int interp;
    int force;            /* PORT_FRAMEGEN_FORCE=1: the held-back path even at 30 Hz (a test) */
    int test_k;           /* deterministic presents per tick (unpaced runs, PORT_FRAMEGEN_K), 0 = real time */
    double fixed_alpha;   /* PORT_FRAMEGEN_ALPHA, < 0 = off */
    int turbo;
    int env_read;
    /* tick */
    int active;           /* the current tick is held back */
    int holding;          /* between tick_begin and tick_end */
    int game_frame, scene, last_scene;
    int min_retraces;
    uint64_t base_ns;     /* start of the tick */
    uint64_t period_ns;   /* its nominal length */
    uint64_t next_ns;     /* when the next extra frame is due (0 = now) */
    int use_grid;         /* VSync is on: the frames follow a grid at the display's period that runs on across ticks (else the per-tick plan below) */
    int blocking;         /* VSync is on and the rate is the display's (or unlimited): no grid, each present waits for the display and that paces them */
    uint64_t cost_total_ns; /* running estimate of a whole present, the wait for the display included (the gate of the block-paced regime) */
    int plan_n, plan_j;   /* paced runs with a frame period: frames planned for this tick, and how many slots were used */
    uint64_t plan_t0, plan_s; /* the time of the tick's first frame and the spacing of the planned ones */
    double plan_acc;      /* fraction of a frame carried from tick to tick (the rate is not a multiple of 30) */
    uint64_t cost_ns;     /* running estimate of the work of one present (its time without the wait for a free frame in aurora_begin_frame) */
    uint64_t slot_ns;     /* frame period in force (0 = as fast as possible): nominal_ns, stretched while the display or GPU holds frames back */
    uint64_t nominal_ns;  /* frame period of the target rate capped by the display's refresh (0 = no cap: "unlimited") */
    int fps_mode;         /* 0 fixed rate, FPS_DISPLAY, FPS_UNLIMITED */
    float refresh_hz;     /* the refresh of the display the window is on (0 = unknown), read every tick */
    uint64_t wait_ns;     /* running average of the time aurora_begin_frame blocks: Aurora has no free frame because the display (VSync) or the GPU is behind */
    int calm;             /* presents in a row that did not block */
    int throttle_skip;    /* the last present blocked for long: the next opportunity is left out so that the queue drains */
    uint64_t throttled, first_dropped; /* statistics: presents that blocked, first presents left out (never delay a tick) */
    uint64_t last_present_ns;          /* start of the previous present: the spacing statistics below */
    double gap_sum, gap_sq, gap_max;   /* milliseconds between the starts of consecutive presents */
    uint64_t gap_n, gap_long;          /* how many, and how many were longer than 1.5 frame periods */
    double prep_sum, prep_max;         /* milliseconds tick_end spends walking, pairing and preparing the interpolation of a tick */
    double prep_walk_sum, prep_pair_sum; /* of which the stream walk, and the pairing with the interpolation set-up */
    int presents_tick;
    int blank_ticks;      /* held ticks in a row that showed nothing: the next one's first present is not left out (FLASH144) */
    int can_present;      /* the tick's stream is ready */
    int first_done;
    int fail_tick;        /* Aurora refused a frame this tick: no more tries */
    int wait_armed;
    int patched;          /* the stream buffer holds interpolated values */
    int carry;            /* the previous tick's stream was never shown */
    int interp_ok;
    int turbo_done;
    /* streams */
    Tick ticks[2];
    Tick* cur;
    Tick* prev;
    uint32_t* tab;
    size_t tabsize;
    PortFramegenStats stats;
    /* debug */
    char shot_dir[260];
    int shot_from, shot_to;
    int shot_list[64]; /* PORT_FRAMEGEN_SHOT_FRAMES=a,b,c: single ticks */
    int shot_n;
    int trace;
    /* timing statistics */
    double present_ms_sum, present_ms_max, tick_ms_sum, tick_ms_max;
    double sub_ms[5];
    uint64_t late_slots, skipped, tm_presents, tm_ticks; /* timing counters (reset at PORT_FRAMEGEN_STATS_FROM) */
    int stats_from;
    int flight_save_at; /* PORT_FLIGHT_SAVE_AT=<frame> or s<scene>+<ticks>: the flight recorder saves its ring at the start of that game
                         * frame, or that many ticks after the first tick in that scene (a test hook) */
    int flight_save_scene, flight_scene_from;
    int drop_tick;        /* PORT_FRAMEGEN_DROP=<tick>: Aurora "refuses" the first present of that tick (tests the carry path) */
    int stall_tick, stall_ms; /* PORT_FRAMEGEN_STALL=<tick>:<ms>: the first present of that tick takes that much longer (a pipeline wait) */
} Framegen;

static Framegen g;

static int g_ff_mode; /* PortFfMode of the tick about to begin (port_framegen_set_ff) */

void port_framegen_set_ff(int mode)
{
    g_ff_mode = mode;
}

/* Called by the hook where tobj.c loads a shadow texture matrix (port_shadow_gx.c) right after the load: `m` are its 12 floats. Only a held tick
 * keeps them (the walker takes the writes of the stream that carry one of these values). */
void port_framegen_note_shadow_mtx(const float* m)
{
    int i;

    if (!g.holding || !g_shadow_enabled) {
        return;
    }
    for (i = 0; i < g_shadow_nnotes; i++) {
        if (memcmp(g_shadow_notes[i], m, 12 * sizeof(float)) == 0) {
            return;
        }
    }
    if (g_shadow_nnotes < SHADOW_NOTES) {
        memcpy(g_shadow_notes[g_shadow_nnotes++], m, 12 * sizeof(float));
    }
}

static void read_env(void)
{
    const char* v;

    if (g.env_read) {
        return;
    }
    g.env_read = 1;
    read_params();
    v = getenv("PORT_TURBO");
    g.turbo = v != NULL && v[0] != '\0' && v[0] != '0';
    v = getenv("PORT_FRAMEGEN_FORCE");
    g.force = v != NULL && v[0] != '\0' && v[0] != '0';
    v = getenv("PORT_FRAMEGEN_K");
    g.test_k = v != NULL ? atoi(v) : 0;
    v = getenv("PORT_FRAMEGEN_STATS_FROM");
    g.stats_from = v != NULL ? atoi(v) : 0;
    v = getenv("PORT_FLIGHT_SAVE_AT");
    g.flight_save_scene = -100;
    g.flight_scene_from = -1;
    if (v != NULL && v[0] == 's') {
        char* end;

        g.flight_save_scene = (int)strtol(v + 1, &end, 10);
        g.flight_save_at = *end == '+' ? atoi(end + 1) : 0;
    } else {
        g.flight_save_at = v != NULL ? atoi(v) : 0;
    }
    v = getenv("PORT_FRAMEGEN_DROP");
    g.drop_tick = v != NULL ? atoi(v) : 0;
    v = getenv("PORT_FRAMEGEN_STALL");
    if (v != NULL && strchr(v, ':') != NULL) {
        g.stall_tick = atoi(v);
        g.stall_ms = atoi(strchr(v, ':') + 1);
    }
    v = getenv("PORT_FRAMEGEN_ALPHA");
    g.fixed_alpha = v != NULL && v[0] != '\0' ? atof(v) : -1.0;
    v = getenv("PORT_FRAMEGEN_TRACE");
    g.trace = v != NULL && v[0] != '\0' ? atoi(v) : 0; /* 1: a line per tick; 2: also the pairs whose interpolation strays from a plain lerp */
    v = getenv("PORT_FRAMEGEN_SHOT_DIR");
    if (v != NULL && v[0] != '\0') {
        snprintf(g.shot_dir, sizeof(g.shot_dir), "%s", v);
        g.shot_from = (v = getenv("PORT_FRAMEGEN_SHOT_FROM")) != NULL ? atoi(v) : 0;
        g.shot_to = (v = getenv("PORT_FRAMEGEN_SHOT_TO")) != NULL ? atoi(v) : g.shot_from;
        if ((v = getenv("PORT_FRAMEGEN_SHOT_FRAMES")) != NULL) {
            while (*v != '\0' && g.shot_n < 64) {
                char* end;
                long n = strtol(v, &end, 10);

                if (end == v) {
                    break;
                }
                g.shot_list[g.shot_n++] = (int)n;
                v = *end == ',' ? end + 1 : end;
            }
            g.shot_from = 1, g.shot_to = 0; /* the list replaces the range */
        }
    }
    g_trace_level = g.trace;
    g.cur = &g.ticks[0];
    g.prev = &g.ticks[1];
    g.tabsize = 1u << 14;
    g.tab = (uint32_t*)calloc(g.tabsize, sizeof(uint32_t));
}

static void read_settings(void)
{
    int idx = port_settings_get_int("graphics.fps");

    g.settings_gen = port_settings_generation();
    g.hz = k_fps_hz[idx];
    if (idx != FPS_DISPLAY && idx != FPS_UNLIMITED && g.hz == 0) {
        g.hz = 30;
    }
    g.interp = port_settings_get_int("graphics.interpolation");
    g.fps_mode = idx == FPS_DISPLAY ? FPS_DISPLAY : (idx == FPS_UNLIMITED ? FPS_UNLIMITED : 0);
    g.nominal_ns = ~0ull; /* recomputed by update_rate at the next tick (the display may have changed too) */
}

/*
 * The frame period the presents follow. A fixed rate above the display's refresh cannot be shown (the compositor drops the frames,
 * or under VSync every present waits for a vblank and holds the game thread up), so the rate is capped by the refresh of the
 * display the window is on: 120 on a 59 Hz monitor is 59 Hz. "display" is the refresh itself and follows the window from one
 * monitor to another. A rate within half a hertz of the refresh is the refresh (60 on a 59.94 Hz display). "unlimited" has no
 * cap. Called at the start of every held-back tick (reading the display's mode is cheap).
 */
static void update_rate(void)
{
    float r = port_display_refresh_hz();
    double hz;
    uint64_t nominal;

    g.refresh_hz = r;
    g.use_grid = port_display_vsync_active();
    g.blocking = 0;
    if (g.fps_mode == FPS_UNLIMITED) {
        nominal = 0;
        g.blocking = g.use_grid;
    } else {
        hz = g.fps_mode == FPS_DISPLAY ? (r > 0.0f ? (double)r : 60.0) : (double)g.hz;
        if (g.fps_mode == 0 && r > 0.0f && hz > (double)r - 0.5) {
            hz = (double)r;
        }
        hz = hz < 30.0 ? 30.0 : hz;
        nominal = (uint64_t)(1e9 / hz);
        /*
         * With VSync and a rate that is the display's own, the display is the clock. A grid at the same period is an open loop whose phase
         * drifts against the vblanks (the monitor never runs at exactly the refresh it reports, and the tick's own clock is 60.00 Hz
         * against 59.94): it crosses the part of the period in which every present waits for a free frame and the frame period backs
         * off, drains and hunts (measured at 59.94 Hz fullscreen: 1.67 frames per tick, deviation 6.7 ms). Instead each present is issued
         * as soon as the previous one was taken (aurora_begin_frame blocks until the display has), which holds the supply at the
         * consumption exactly, and the frame's time is taken after the wait, when the display has just flipped.
         */
        if (g.use_grid && r > 0.0f && hz >= (double)r - 0.5) {
            g.blocking = 1;
        }
    }
    {
        uint64_t slot = g.blocking ? 0 : nominal;

        if (nominal != g.nominal_ns || (g.blocking != 0) != (g.slot_ns == 0 && nominal != 0)) {
            g.nominal_ns = nominal;
            g.slot_ns = slot;
            g.calm = 0;
            g.next_ns = 0;
        }
    }
}

/* ---- copy textures ------------------------------------------------------------------------------------------------------ */

/*
 * The game copies the EFB into textures (GXCopyTex: shadow maps, the pause snapshot, the battle intro's blur). Some of those
 * copies feed the NEXT frame: the stream draws the image first (what the previous frame copied into it) and copies the new
 * picture into it later. Replayed more than once, a tick would feed the copy of one replay into the next replay, and the
 * effect would integrate at the presented rate instead of the game's: the intro's blur became four times as strong at 120 Hz.
 *
 * So every replay of a tick works on its own version of each such image. The stream names the images by host pointer
 * (GX_AURORA_LOAD_COPY_DEST for the copy, GX_AURORA_LOAD_TEXOBJ for the use, GX_AURORA_DESTROY_COPY_TEX); a replay rewrites
 * those pointers (and the texture's data version, so that Aurora rebinds) to version `j` of the image, j being the number of the
 * replay in its tick. Replay j reads what replay j of the previous tick copied: the same picture the original frame would see,
 * one tick older, at the same phase of the interpolation. Version 0 is the game's own buffer, so a tick with one replay (and the
 * live 30 Hz path) is exactly the original. An image the tick copies into and then draws (shadow maps) reads the version its own
 * replay just wrote. A tick that is not interpolated (the pause screen) reads the last version written, so a still frame stays still.
 */
#define MAXV 8
#define MAX_IMAGES 32

typedef struct CopyImage {
    uint64_t orig;
    void* ver[MAXV];   /* [0] is not allocated: it is the game's buffer */
    uint32_t bytes;
    int written_n;     /* versions 0 .. written_n - 1 hold the latest copy */
    int copied_now;    /* the tick being held copies into it */
} CopyImage;

static CopyImage g_imgs[MAX_IMAGES];
static int g_nimgs;

static CopyImage* find_image(uint64_t p)
{
    int i;

    for (i = 0; i < g_nimgs; i++) {
        if (g_imgs[i].orig == p) {
            return &g_imgs[i];
        }
    }
    return NULL;
}

static uint64_t image_ptr(CopyImage* im, int v)
{
    if (v <= 0) {
        return im->orig;
    }
    if (v >= MAXV) {
        v = MAXV - 1;
    }
    if (im->ver[v] == NULL) {
        /* Aurora reads this memory as an ordinary texture if a replay draws the image before any copy filled it: big enough for
         * a texture of the screen's size in any format, whatever the copy's own size was. */
        im->ver[v] = calloc(1, im->bytes > 0x180000u ? im->bytes : 0x180000u);
    }
    return (uint64_t)(uintptr_t)im->ver[v];
}

/* After a walk: which texture reads come after a copy into the same image, and which images this tick copies into. */
static void classify_refs(Tick* t)
{
    uint64_t copied[16];
    int ncopied = 0, i, k;

    for (i = 0; i < t->nrefs; i++) {
        PtrRef* r = &t->refs[i];

        if (r->kind == REF_COPY_DEST) {
            CopyImage* im = find_image(r->ptr);

            if (im == NULL && g_nimgs < MAX_IMAGES) {
                im = &g_imgs[g_nimgs++];
                memset(im, 0, sizeof(*im));
                im->orig = r->ptr;
                im->written_n = 1;
            }
            if (im != NULL) {
                im->bytes = im->bytes > r->bytes ? im->bytes : r->bytes;
                im->copied_now = 1;
            }
            for (k = 0; k < ncopied; k++) {
                if (copied[k] == r->ptr) {
                    break;
                }
            }
            if (k == ncopied && ncopied < 16) {
                copied[ncopied++] = r->ptr;
            }
        } else if (r->kind == REF_TEX_READ) {
            for (k = 0; k < ncopied; k++) {
                if (copied[k] == r->ptr) {
                    r->after_copy = 1;
                    break;
                }
            }
        }
    }
}

/* The tick that copied into images has been presented `replays` times: versions 0 .. replays - 1 are written. */
static void images_tick_finished(int replays)
{
    int i;

    for (i = 0; i < g_nimgs; i++) {
        if (g_imgs[i].copied_now) {
            g_imgs[i].written_n = replays < 1 ? 1 : (replays > MAXV ? MAXV : replays);
            g_imgs[i].copied_now = 0;
        }
    }
}

/* The live path (30 Hz) copies into the game's own buffers: version 0 is the latest everywhere. */
static void images_live_tick(void)
{
    int i;

    for (i = 0; i < g_nimgs; i++) {
        g_imgs[i].written_n = 1;
        g_imgs[i].copied_now = 0;
    }
}

/* Points the stream's copy textures at version `j` (replay number in the tick). `interp`: the tick is interpolated. */
static void rewrite_refs(Tick* t, int j, int interp)
{
    int i;
    int wr = j >= MAXV ? MAXV - 1 : j;

    for (i = 0; i < t->nrefs; i++) {
        const PtrRef* r = &t->refs[i];
        CopyImage* im = find_image(r->ptr);
        int v;

        if (im == NULL) {
            continue;
        }
        if (r->kind == REF_TEX_READ && !r->after_copy) {
            int last = im->written_n > 0 ? im->written_n - 1 : 0;

            v = interp ? (j < last ? j : last) : last;
        } else {
            v = wr;
        }
        wr64(t->data + r->off, image_ptr(im, v));
        if (r->kind == REF_TEX_READ) {
            wr32(t->data + r->off_ver, r->ver ^ ((uint32_t)v * 0x9E3779B1u));
        }
    }
}

/* Test hook: walks `stream`, treats the images it copies into as written by `written_n` replays of an earlier tick, rewrites the
 * stream for replay `j` and returns the pointers and version words of its copy references in stream order (at most `max`). The
 * image table is reset first and left empty. Returns the number of references, or -1 if the stream cannot be walked. */
int port_framegen_test_copy_refs(const uint8_t* stream, uint32_t size, int written_n, int j, int interp, uint64_t* ptrs, uint32_t* vers,
                                 int* kinds, int* after, int max)
{
    Tick t;
    int i, n, k;

    memset(&t, 0, sizeof(t));
    tick_reserve(&t, size + 16);
    memcpy(t.data, stream, size);
    t.size = t.stream_size = size;
    g_nimgs = 0;
    memset(g_imgs, 0, sizeof(g_imgs));
    if (!walk_stream(&t, t.data, t.stream_size)) {
        tick_free(&t);
        return -1;
    }
    classify_refs(&t);
    for (i = 0; i < g_nimgs; i++) {
        g_imgs[i].written_n = written_n;
        g_imgs[i].copied_now = 0;
    }
    rewrite_refs(&t, j, interp);
    n = t.nrefs < max ? t.nrefs : max;
    for (k = 0; k < n; k++) {
        ptrs[k] = rd64(t.data + t.refs[k].off);
        vers[k] = t.refs[k].kind == REF_TEX_READ ? rd32(t.data + t.refs[k].off_ver) : 0;
        kinds[k] = t.refs[k].kind;
        after[k] = t.refs[k].after_copy;
    }
    n = t.nrefs;
    tick_free(&t);
    for (i = 0; i < g_nimgs; i++) {
        for (k = 1; k < MAXV; k++) {
            free(g_imgs[i].ver[k]);
        }
    }
    g_nimgs = 0;
    memset(g_imgs, 0, sizeof(g_imgs));
    return n;
}

/* Presents per tick in the deterministic (unpaced) mode. */
static int test_presents(void)
{
    int k;

    if (g.test_k > 0) {
        return g.test_k;
    }
    k = g.hz == 0 ? 4 : (g.hz + 15) / 30;
    return k < 1 ? 1 : k;
}

int port_framegen_holding(void)
{
    return g.holding;
}

void port_framegen_stats(PortFramegenStats* out)
{
    *out = g.stats;
    out->fps = g.hz;
    out->present_avg_ms = g.tm_presents != 0 ? g.present_ms_sum / (double)g.tm_presents : 0.0;
    out->present_max_ms = g.present_ms_max;
    out->tick_avg_ms = g.tm_ticks != 0 ? g.tick_ms_sum / (double)g.tm_ticks : 0.0;
    out->tick_max_ms = g.tick_ms_max;
    {
        int k;

        for (k = 0; k < 5; k++) {
            out->sub_avg_ms[k] = g.tm_presents != 0 ? g.sub_ms[k] / (double)g.tm_presents : 0.0;
        }
    }
    out->late_slots = g.late_slots;
    out->skipped = g.skipped;
    out->refresh_hz = g.refresh_hz;
    out->nominal_ms = (double)g.nominal_ns * 1e-6;
    out->slot_ms = (double)g.slot_ns * 1e-6;
    out->wait_avg_ms = (double)g.wait_ns * 1e-6;
    out->throttled = g.throttled;
    out->first_dropped = g.first_dropped;
    out->gap_avg_ms = g.gap_n != 0 ? g.gap_sum / (double)g.gap_n : 0.0;
    out->gap_sd_ms = g.gap_n > 1 ? sqrt(fmax(0.0, g.gap_sq / (double)g.gap_n - (g.gap_sum / (double)g.gap_n) * (g.gap_sum / (double)g.gap_n))) : 0.0;
    out->gap_max_ms = g.gap_max;
    out->gap_long = g.gap_long;
    out->prep_avg_ms = g.tm_ticks != 0 ? g.prep_sum / (double)g.tm_ticks : 0.0;
    out->prep_max_ms = g.prep_max;
    out->prep_walk_ms = g.tm_ticks != 0 ? g.prep_walk_sum / (double)g.tm_ticks : 0.0;
    out->prep_pair_ms = g.tm_ticks != 0 ? g.prep_pair_sum / (double)g.tm_ticks : 0.0;
}

/* ---- capture ------------------------------------------------------------------------------------------------------------- */

/* Moves what the game has written to Aurora's FIFO since the last call into the tick's capture. */
static void capture_append(void)
{
    uint32_t n = port_fifo_size();

    if (n == 0) {
        return;
    }
    tick_reserve(g.cur, g.cur->stream_size + n + 64);
    memcpy(g.cur->data + g.cur->stream_size, port_fifo_data(), n);
    g.cur->stream_size += n;
    g.cur->size = g.cur->stream_size;
    port_fifo_discard();
}

void port_GXDrawDone(void)
{
    port_display_offscreen_end_stray(); /* Aurora aborts when a frame ends with an offscreen pass open (port_gx_copy.c) */
    if (!g.holding) {
        GXDrawDone();
        return;
    }
    port_hud_barrier();
    GXSetDrawDone(); /* GXFlush and the DRAWDONE command; nothing is published while Aurora's frame is not active */
    capture_append();
    /* HSD waits for the draw-done callback before it ends the next frame (HSD_VIGXSetDrawDone loops until it ran). Aurora fires it from
     * its worker when the DRAWDONE command is processed, which here would be a present (and not at all if a present is refused), so
     * it is delivered now, on the game thread, where the original's synchronous GXDrawDone delivered it; the DRAWDONE commands are
     * taken out of the stream (tick_end). */
    {
        GXDrawDoneCallback cb = GXSetDrawDoneCallback(NULL);

        GXSetDrawDoneCallback(cb);
        if (cb != NULL) {
            cb();
        }
    }
}

int port_framegen_tick_begin(int game_frame, int scene, int min_retraces)
{
    read_env();
    if (port_settings_generation() != g.settings_gen) {
        read_settings();
    }
    if (g.flight_save_scene != -100 && g.flight_scene_from < 0 && scene == g.flight_save_scene) {
        g.flight_scene_from = game_frame;
    }
    if (g.flight_save_scene != -100 ? g.flight_scene_from >= 0 && game_frame == g.flight_scene_from + g.flight_save_at
                                    : g.flight_save_at > 0 && game_frame == g.flight_save_at) {
        printf("[framegen] game frame %d: flight recorder save %s\n", game_frame, port_flight_save_now() ? "started" : "not started");
    }
    /* Hold-to-fast-forward (port_fastfwd.h): a silent tick is always held back, so that its commands can be taken out and thrown away;
     * the shown tick of a group is a live tick (no interpolation while the key is held), whatever the frame rate setting says. */
    g.active = g_ff_mode == PORT_FF_SILENT || ((g.hz != 30 || g.force) && g_ff_mode != PORT_FF_PRESENT);
    if (!g.active) {
        g.holding = 0;
        g.cur->valid = 0; /* the next held-back tick has no neighbour to interpolate from */
        g.prev->valid = 0;
        g.carry = 0;
        images_live_tick();
        return 0;
    }
    images_tick_finished(g.presents_tick); /* the previous held tick's copies are complete */
    update_rate();
    if (g.stats_from > 0 && game_frame == g.stats_from) {
        g.present_ms_sum = g.present_ms_max = g.tick_ms_sum = g.tick_ms_max = 0.0;
        g.tm_presents = g.tm_ticks = g.late_slots = g.skipped = 0;
        g.gap_n = g.gap_long = 0;
        g.prep_sum = g.prep_max = g.prep_walk_sum = g.prep_pair_sum = 0.0;
        g.gap_sum = g.gap_sq = g.gap_max = 0.0;
        g.throttled = g.first_dropped = 0;
        memset(g.sub_ms, 0, sizeof(g.sub_ms));
        g.stats.presents = g.stats.ticks = 0; /* the summary covers the run from this tick on */
    }
    if (g.trace) { /* the pipelines of the previous tick's presents (Aurora patch 0003's counters; pipeline-seed.md) */
        static uint32_t last_skipped, last_created;
        const AuroraStats* as = aurora_get_stats();

        if (as != NULL && (as->skippedDraws != last_skipped || as->createdPipelines != last_created)) {
            printf("[framegen] before tick %d: %u draws skipped, %u pipelines created, %u queued\n", game_frame,
                   as->skippedDraws - last_skipped, as->createdPipelines - last_created, as->queuedPipelines);
            last_skipped = as->skippedDraws;
            last_created = as->createdPipelines;
        }
    }
    g.game_frame = game_frame;
    g.last_scene = g.scene;
    g.scene = scene;
    g.min_retraces = min_retraces > 0 ? min_retraces : 2;
    g.period_ns = (uint64_t)g.min_retraces * (1000000000ull / 60ull);
    g.base_ns = port_clock_ns();
    g.blank_ticks = g.presents_tick > 0 ? 0 : g.blank_ticks + 1;
    g.presents_tick = 0;
    g.first_done = 0;
    g.fail_tick = 0;
    g.turbo_done = 0;
    g.can_present = 0;
    g.wait_armed = 0;
    g.holding = 1;
    if (!g.carry) {
        Tick* t = g.prev;

        g.prev = g.cur;
        g.cur = t;
        g.cur->stream_size = 0;
        g.cur->size = 0;
        g.cur->nmats = 0;
        g.cur->nsh = 0;
        g.cur->valid = 0;
        g_shadow_nnotes = 0;
    } else {
        g.cur->size = g.cur->stream_size; /* the old suffix goes; the stream keeps growing */
    }
    return 1;
}

/*
 * The flight recorder (port_flight.h): the tick's matrix writes with how they were paired with the previous tick's. Only built when the
 * recorder is on. Reads the pairing's results; changes nothing in it.
 */
static PortFlightMat* g_flight_mats;
static int g_flight_cap;

/* The records of the flight recorder for a tick (also used by the offline tool, port_framegen_offline.c). */
static void tick_to_flight(const Tick* t, const Tick* prev, int interp_ok, PortFlightMat* out)
{
    int i;

    for (i = 0; i < t->nmats; i++) {
        const MatRec* r = &t->mats[i];
        const Interp* it = &t->it[i];
        PortFlightMat* m = &out[i];
        const FgBlk* blk = r->bi >= 0 && t->blocks_ok && r->bi < t->fg.nblk ? &t->fg.blk[r->bi] : NULL;
        int status;

        memset(m, 0, sizeof(*m));
        m->order = (uint32_t)i;
        m->ctx = r->ctx;
        m->slot = r->slot;
        m->occ = r->occ;
        m->kind = r->kind;
        m->nwords = r->nwords;
        m->pair = r->cand;
        memcpy(m->v, r->v, sizeof(m->v));
        if (r->cand >= 0 && prev != NULL && r->cand < prev->nmats) {
            memcpy(m->a, prev->mats[r->cand].v, sizeof(m->a));
        }
        if (!interp_ok || r->why == 3) {
            status = PORT_FLIGHT_ST_NOINTERP;
        } else if (t->cut || r->why == 2) {
            status = PORT_FLIGHT_ST_CUT;
        } else if (r->why == 1) {
            status = PORT_FLIGHT_ST_REFUSED;
        } else if (r->why == 4) {
            status = PORT_FLIGHT_ST_AMBIGUOUS;
        } else if (r->cand < 0) {
            status = PORT_FLIGHT_ST_UNPAIRED;
        } else if (it->mode == 0) {
            status = PORT_FLIGHT_ST_STILL;
        } else if (it->mode == 1) {
            status = PORT_FLIGHT_ST_LERP;
        } else if (it->mode == 4) {
            status = PORT_FLIGHT_ST_CAMERA;
        } else {
            status = PORT_FLIGHT_ST_SLERP;
        }
        m->status = (uint8_t)status;
        m->mode = it->mode;
        m->motion = it->mode == 2 ? it->dt_rel : 0.0f;
        m->turn = it->mode == 2 ? it->rot_deg : 0.0f;
        m->blk = r->blk;
        m->inst = m->pinst = m->ninst = m->pninst = 0xFFFF;
        if (blk != NULL) {
            const MatRec* pr = r->cand >= 0 && prev != NULL && r->cand < prev->nmats ? &prev->mats[r->cand] : NULL;

            m->inst = (uint16_t)blk->occ;
            m->ninst = (uint16_t)t->fg.grp[blk->grp].n;
            m->pninst = blk->pn;
            if (pr != NULL && pr->bi >= 0 && prev->blocks_ok && pr->bi < prev->fg.nblk) {
                m->pinst = (uint16_t)prev->fg.blk[pr->bi].occ;
            }
            m->how = blk->handled ? blk->how : (uint8_t)FG_HOW_NONE;
            m->cost = blk->cost;
            m->cost_alt = blk->alt;
        }
    }
}

static void flight_publish_tick(Tick* t)
{
    PortFlightTick ft;

    if (!port_flight_wants_meta()) {
        return;
    }
    if (t->nmats > g_flight_cap) {
        g_flight_cap = t->nmats + 1024;
        g_flight_mats = (PortFlightMat*)realloc(g_flight_mats, (size_t)g_flight_cap * sizeof(PortFlightMat));
        if (g_flight_mats == NULL) {
            g_flight_cap = 0;
            return;
        }
    }
    tick_to_flight(t, g.prev, g.interp_ok, g_flight_mats);
    memset(&ft, 0, sizeof(ft));
    ft.tick = (uint32_t)g.game_frame;
    ft.scene = g.scene;
    ft.nmats = (uint32_t)t->nmats;
    ft.flags = (g.interp_ok ? PORT_FLIGHT_TF_INTERP : 0) | (t->cut ? PORT_FLIGHT_TF_CUT : 0) | (t->cam.ok ? PORT_FLIGHT_TF_CAMERA : 0) |
               (t->walk_ok ? PORT_FLIGHT_TF_WALKED : 0) | (g.carry ? PORT_FLIGHT_TF_CARRIED : 0);
    ft.stream_bytes = (uint32_t)t->stream_size;
    ft.pairs = t->pairs;
    ft.moving = t->moving;
    ft.jumps = t->jumps;
    ft.cam_rot_deg = (float)t->cam.rot_deg;
    ft.cam_rel_trans = (float)t->cam.rel_trans;
    ft.cam_inliers = t->cam.inliers;
    ft.cam_samples = t->cam.samples;
    ft.t_ns = g.base_ns;
    port_flight_tick(&ft, g_flight_mats);
}

void port_framegen_tick_end(int allow_interp)
{
    Tick* t = g.cur;
    uint64_t prep0;

    if (!g.holding) {
        return;
    }
    port_hud_barrier();
    capture_append();
    g.holding = 0;
    g.stats.ticks++;
    {
        double ms = (double)(port_clock_ns() - g.base_ns) * 1e-6;

        g.tm_ticks++;
        g.tick_ms_sum += ms;
        g.tick_ms_max = ms > g.tick_ms_max ? ms : g.tick_ms_max;
    }
    {
        /* PORT_FRAMEGEN_DUMP_DIR=<dir> with PORT_FRAMEGEN_SHOT_FRAMES / _FROM / _TO: the raw GX command stream of the tick (a diagnostic; the
         * streams are game content, keep them out of the repository) */
        const char* dir = getenv("PORT_FRAMEGEN_DUMP_DIR");

        if (dir != NULL && dir[0] != '\0') {
            int wanted = g.game_frame >= g.shot_from && g.game_frame <= g.shot_to;
            int i;

            for (i = 0; i < g.shot_n; i++) {
                wanted |= g.shot_list[i] == g.game_frame;
            }
            if (wanted) {
                char path[400];
                FILE* f;

                snprintf(path, sizeof(path), "%s/t%05d.bin", dir, g.game_frame);
                f = fopen(path, "wb");
                if (f != NULL) {
                    fwrite(t->data, 1, t->stream_size, f);
                    fclose(f);
                }
            }
        }
    }
    prep0 = port_clock_ns();
    t->walk_ok = walk_stream(t, t->data, t->stream_size);
    if (t->walk_ok) {
        classify_refs(t);
    }
    g.prep_walk_sum += (double)(port_clock_ns() - prep0) * 1e-6;
    if (!t->walk_ok) {
        g.stats.walk_fail++;
        t->nmats = 0;
        t->ndd = 0;
    }
    g.interp_ok = allow_interp && g.interp && t->walk_ok && !g.carry && g.scene == g.last_scene && g.prev->valid &&
                  g.prev->walk_ok && !(g.fixed_alpha >= 1.0);
    t->pairs = t->moving = t->jumps = t->cut = t->npaired = 0;
    memset(&t->cam, 0, sizeof(t->cam));
    if (g.interp_ok) {
        uint64_t pp0 = port_clock_ns();

        pair_ticks(t, g.prev, &g.tab, &g.tabsize);
        if (!t->cut) {
            pair_shadow(t, g.prev);
        }
        g.prep_pair_sum += (double)(port_clock_ns() - pp0) * 1e-6;
    } else {
        int i;

        for (i = 0; i < t->nmats; i++) {
            t->mats[i].pair = -1;
            t->mats[i].why = 3;
        }
    }
    strip_drawdone();
    build_suffix(t);
    t->valid = 1;
    flight_publish_tick(t);
    g.patched = 0;
    g.can_present = 1;
    {
        double ms = (double)(port_clock_ns() - prep0) * 1e-6;

        g.prep_sum += ms;
        g.prep_max = ms > g.prep_max ? ms : g.prep_max;
    }
    g.stats.last_stream = (uint32_t)t->stream_size;
    g.stats.last_mats = (uint32_t)t->nmats;
    g.stats.last_pairs = (uint32_t)t->pairs;
    g.stats.last_moving = (uint32_t)t->moving;
    g.stats.last_jumps = (uint32_t)t->jumps;
    g.stats.last_cut = t->cut;
    if (g.trace) {
        printf("[framegen] tick %d scene %d: %u bytes, %d matrices (%d indexed loads), %d paired, %d moving, %d jumped, "
               "motion avg %.5f max %.4f of the distance, turn up to %.1f deg, camera %s (%d of %d samples agree: turn %.2f deg, move %.3f of the distance)%s%s%s\n",
               g.game_frame, g.scene, (unsigned)t->stream_size, t->nmats, (int)t->n_indx, t->pairs, t->moving, t->jumps,
               t->mot_dt_avg, t->mot_dt_max, t->mot_rot_max, t->cam.ok ? "moved" : "still or not found", t->cam.inliers, t->cam.samples,
               t->cam.rot_deg, t->cam.rel_trans,
               t->cut ? ", CUT" : "", g.interp_ok ? "" : ", not interpolated", t->walk_ok ? "" : ", WALK FAILED");
        if (t->nsh > 0 || g_shadow_nnotes > 0) {
            int paired = 0, i;

            for (i = 0; i < t->nsh; i++) {
                paired += t->sh[i].pair >= 0;
            }
            printf("[framegen] tick %d shadow texture matrices: %d noted by the game, %d writes, %d paired, %d moving\n", g.game_frame,
                   g_shadow_nnotes, t->nsh, paired, t->nsh_moving);
        }
    }
}

/*
 * End of a silent tick of hold-to-fast-forward (port_fastfwd.h): the tick's commands are taken out of Aurora's FIFO as at any held
 * tick's end and thrown away, unwalked. Nothing in them is needed later: every tick of this game sets up the GX state it draws with
 * (HSD invalidates its state caches at the end of each pass and tick, gfx_invalidate_hsd_state and frame_end_xfb), textures and models are named by
 * pointer and version in the stream that uses them, and the copy images a later tick reads are rewritten by that tick (the copy
 * images drawn one tick late, such as the battle intro's blur, step once per shown tick instead of once per tick while the key is held).
 * The next tick, silent or shown, starts from a clean buffer.
 */
void port_framegen_tick_discard(void)
{
    Tick* t = g.cur;

    if (!g.holding) {
        return;
    }
    port_hud_barrier();
    capture_append();
    g.holding = 0;
    t->stream_size = 0;
    t->size = 0;
    t->nmats = 0;
    t->nsh = 0;
    t->ndd = 0;
    t->nrefs = 0;
    t->valid = 0;
    g.carry = 0;
    g.can_present = 0;
    g.wait_armed = 0;
    g.patched = 0;
}

/* ---- presenting ---------------------------------------------------------------------------------------------------------- */

static void patch_stream(double alpha)
{
    Tick* t = g.cur;
    CamEval ce;
    int i;

    if (t->npaired == 0 && t->nsh_moving == 0 && !g.patched) {
        return;
    }
    if (alpha >= 1.0 - 1e-5 || !g.interp_ok) {
        if (g.patched) {
            for (i = 0; i < t->npaired; i++) {
                const MatRec* r = &t->mats[t->paired[i]];
                int k;

                for (k = 0; k < r->nwords; k++) {
                    wrf(t->data + r->off + 4 * k, r->v[k]);
                }
            }
            shadow_patch(t, 1.0);
            g.patched = 0;
        }
        return;
    }
    shadow_patch(t, alpha);
    g.stats.patched += (uint64_t)t->nsh_moving;
    cam_eval_at(&t->cam, alpha, &ce);
    for (i = 0; i < t->npaired; i++) {
        int idx = t->paired[i];
        const MatRec* r = &t->mats[idx];
        float out[12];
        int k;

        eval_interp(&t->it[idx], r->v, r->nwords, alpha, out, &ce);
        for (k = 0; k < r->nwords; k++) {
            if (t->it[idx].mode == 1 && k >= t->it[idx].nlerp) {
                break; /* the projection's type word stays */
            }
            wrf(t->data + r->off + 4 * k, out[k]);
        }
    }
    g.stats.patched += (uint64_t)t->npaired;
    g.patched = 1;
}

static void strip_drawdone(void)
{
    Tick* t = g.cur;
    int i;

    for (i = 0; i < t->ndd; i++) {
        memset(t->data + t->dd_off[i], 0, 5); /* five NOPs */
    }
    t->ndd = 0;
}

static void shot_if_wanted(int index)
{
    int wanted = g.game_frame >= g.shot_from && g.game_frame <= g.shot_to;
    int i;

    for (i = 0; i < g.shot_n; i++) {
        wanted |= g.shot_list[i] == g.game_frame;
    }
    if (g.shot_dir[0] != '\0' && wanted) {
        char path[400];

        snprintf(path, sizeof(path), "%s/t%05d_p%d.png", g.shot_dir, g.game_frame, index);
        if (!port_screenshot_png(path)) {
            printf("[framegen] screenshot %s failed\n", path);
        }
    }
}

/*
 * aurora_begin_frame blocks while Aurora has no free frame: its worker is still presenting the earlier ones, and under VSync (or
 * in a fullscreen swapchain) every present waits for a vblank, so the game thread can only run as far ahead as the display lets it.
 * A wait is the display or the GPU saying "slower": the frame period backs off by 1/16 per blocked present (at most to 1.5 times the
 * nominal period: the nominal period already is capped by the refresh, so a display that holds frames back needs little, and a
 * start-up stall, a shader compile or a load that makes one present wait for 200 ms must not slow the frames for minutes) and creeps
 * back to the nominal period by 1/32 per 4 presents that did not wait. A present that waited longer than a frame period also leaves
 * out the next opportunity, so that the queue drains instead of a tick being delayed again. This seldom triggers with the refresh
 * known; it is the safety net for a display that does not run at the rate it reports and for a slow GPU.
 */
static void note_wait(uint64_t w)
{
    if (g.trace >= 3) {
        printf("[framegen] present %llu tick %d plan %d/%d: begin_frame took %.3f ms, returned at %.3f ms, slot %.3f ms\n", (unsigned long long)g.stats.presents,
               g.game_frame, g.plan_j, g.plan_n, (double)w * 1e-6, (double)port_clock_ns() * 1e-6, (double)g.slot_ns * 1e-6);
    }
    g.wait_ns = (g.wait_ns * 7 + w) / 8;
    if (w > 1500000ull) {
        g.throttled++;
    }
    if (g.slot_ns == 0 || g.turbo || g.test_k > 0) {
        return;
    }
    /* A single wait (a missed vblank, a driver or compositor hiccup) is not a reason to change anything: reacting to one stretched the
     * frame period, which moved every later present against the vblanks and caused more waits, for ever (measured). Only waits that
     * persist back the period off. */
    if (g.wait_ns > g.nominal_ns / 2) {
        g.slot_ns += g.slot_ns / 32;
        if (g.slot_ns > g.nominal_ns + g.nominal_ns / 2) {
            g.slot_ns = g.nominal_ns + g.nominal_ns / 2;
        }
        g.calm = 0;
    } else if (g.wait_ns < g.nominal_ns / 8 && ++g.calm >= 8 && g.slot_ns > g.nominal_ns) {
        g.slot_ns -= g.slot_ns / 64;
        if (g.slot_ns < g.nominal_ns) {
            g.slot_ns = g.nominal_ns;
        }
        g.calm = 0;
    }
    if (w > 2 * g.nominal_ns) {
        g.throttle_skip = 1; /* a stall of more than two frame periods: leave the next opportunity out so that the queue drains */
    }
}

static double alpha_now(uint64_t now);

/*
 * What a present is expected to take, to decide whether it still fits before the tick's end (the retrace the game waits for): its work,
 * and with the display as the clock (g.blocking) the whole of it, the wait for the display to take the previous frame included (the
 * average of what the presents really took, up to a frame period). A frame that would end more than a millisecond after the tick's
 * end is left out: the previous picture stays up one frame longer, and no tick starts late.
 */
static uint64_t expected_cost(void)
{
    return g.blocking ? g.cost_total_ns : g.cost_ns;
}

#define OVERRUN_SLACK_NS 1000000ull

/* One frame of the tick's stream at `alpha` through Aurora (alpha < 0: the time after the wait for a free frame decides). Returns 0 when
 * Aurora did not start a frame. */
static int do_present(double alpha)
{
    Tick* t = g.cur;
    uint64_t t0 = port_clock_ns(), t1, ta, tb, tc, td, te;
    int counted = 0;

    if (g.drop_tick > 0 && g.game_frame == g.drop_tick && g.presents_tick == 0 && !g.first_done) {
        g.drop_tick = -g.drop_tick; /* once */
        printf("[framegen] test: the first present of tick %d is refused\n", g.game_frame);
        return 0;
    }
    if (!aurora_begin_frame()) {
        return 0;
    }
    ta = port_clock_ns();
    note_wait(ta - t0);
    if (g.stall_tick > 0 && g.game_frame >= g.stall_tick && g.stall_ms > 0) {
        printf("[framegen] test: the present at tick %d takes %d ms longer\n", g.game_frame, g.stall_ms);
        g.stall_tick = -g.stall_tick; /* once */
        port_sleep_until_ns(port_clock_ns() + (uint64_t)g.stall_ms * 1000000ull);
    }
    if (g.last_present_ns != 0 && !counted) {
        double gap = (double)(t0 - g.last_present_ns) * 1e-6;

        g.gap_n++;
        g.gap_sum += gap;
        g.gap_sq += gap * gap;
        g.gap_max = gap > g.gap_max ? gap : g.gap_max;
        if (g.nominal_ns != 0 && gap * 1e6 > 1.5 * (double)g.nominal_ns) {
            g.gap_long++;
        }
    }
    g.last_present_ns = t0;
    if (alpha < 0.0) {
        alpha = alpha_now(ta); /* paced by the display: the frame's time is the moment the wait ended */
    }
    port_menu_frame_begin(g.game_frame);
    patch_stream(g.fixed_alpha >= 0.0 ? g.fixed_alpha : alpha);
    rewrite_refs(t, g.presents_tick, g.interp_ok);
    tb = port_clock_ns();
    GXCallDisplayList(t->data, (u32)t->size);
    tc = port_clock_ns();
    {
        /* The game's picture is complete in Aurora's frame; the menu is not drawn yet: the flight recorder takes its copy here (it also
         * queues nothing when it is off). The interpolation factor is the one the matrices were patched with. */
        PortFlightPresent fp;

        fp.tick = (uint32_t)g.game_frame;
        fp.index_in_tick = g.presents_tick;
        fp.alpha = (float)(g.fixed_alpha >= 0.0 ? g.fixed_alpha : alpha);
        fp.interpolated = g.interp_ok;
        fp.path = 1;
        fp.t_start_ns = t0;
        fp.begin_wait_ns = ta - t0;
        port_flight_present_stream_end(&fp);
    }
    port_menu_frame_draw(g.game_frame);
    td = port_clock_ns();
    aurora_end_frame();
    te = port_clock_ns();
    port_flight_present_end(te - t0);
    port_menu_frame_end();
    g.sub_ms[0] += (double)(ta - t0) * 1e-6; /* aurora_begin_frame */
    g.sub_ms[1] += (double)(tb - ta) * 1e-6; /* the patch of the matrices and copy pointers */
    g.sub_ms[2] += (double)(tc - tb) * 1e-6; /* GXCallDisplayList: the stream into Aurora's FIFO */
    g.sub_ms[3] += (double)(td - tc) * 1e-6; /* the menu */
    g.sub_ms[4] += (double)(te - td) * 1e-6; /* aurora_end_frame: the FIFO drained, the frame submitted and presented */
    g.first_done = 1;
    t1 = port_clock_ns();
    {
        uint64_t work = (t1 - t0) - (ta - t0 < t1 - t0 ? ta - t0 : t1 - t0); /* without the wait for a free frame in aurora_begin_frame */
        uint64_t total = t1 - t0;

        /* A present longer than a whole tick is an outlier (Aurora waiting for a frame's pipelines to compile, patch 0005: up to
         * 500 ms; a stall of the machine): it says nothing about the next one, so it counts as one tick at most (FLASH144). */
        work = work > g.period_ns ? g.period_ns : work;
        total = total > g.period_ns ? g.period_ns : total;
        g.cost_ns = g.cost_ns == 0 ? work : (g.cost_ns * 7 + work) / 8;
        g.cost_total_ns = g.cost_total_ns == 0 ? total : (g.cost_total_ns * 7 + total) / 8;
    }
    {
        double ms = (double)(t1 - t0) * 1e-6;

        g.tm_presents++;
        g.present_ms_sum += ms;
        g.present_ms_max = ms > g.present_ms_max ? ms : g.present_ms_max;
    }
    g.carry = 0; /* the tick's stream was shown (the first present may have been left out and a later one shown it) */
    g.stats.presents++;
    g.presents_tick++;
    g.stats.presents_last_tick = g.presents_tick;
    shot_if_wanted(g.presents_tick);
    return 1;
}

/* Grid frames: the time a frame is shown for is its slot when it starts within the slot (the steps of the interpolation are then even
 * however the calls jitter), else the time it really starts. */
static uint64_t slot_time(uint64_t now)
{
    return g.slot_ns != 0 && g.next_ns != 0 && now >= g.next_ns && now - g.next_ns < g.slot_ns ? g.next_ns : now;
}

static double alpha_now(uint64_t now)
{
    double a;

    if (!g.interp) {
        return 1.0;
    }
    a = (double)(now - g.base_ns) / (double)g.period_ns;
    return a < 0 ? 0 : (a > 1 ? 1 : a);
}

int port_framegen_present_first(void)
{
    uint64_t now = port_clock_ns();
    double alpha;
    int ok;

    if (!g.can_present) {
        return 0;
    }
    if (g.turbo || g.test_k > 0) {
        alpha = g.interp ? 1.0 / (double)test_presents() : 1.0;
    } else if (g.slot_ns != 0 && g.use_grid) {
        /*
         * VSync: the frames sit on a grid at the display's period that runs on across ticks, so that the supply is as steady as the
         * display's consumption (a tick's first frame waits for its slot, a fraction of a frame at most). A supply that comes in bursts at
         * the tick's rhythm (2.0 frames per tick of 33.333 ms against a 59.94 Hz display) drifts against the vblanks and every present
         * ends up waiting for a free frame (measured, the per-tick plan below at 59.94 Hz fullscreen: 1.67 frames per tick, spacing
         * deviation 6.7 ms). Alpha is the time of the slot.
         */
        if (g.next_ns == 0 || now > g.next_ns + 2 * g.slot_ns || g.next_ns > now + 2 * g.slot_ns) {
            g.next_ns = now;
        }
        if (g.next_ns > now) {
            port_sleep_until_ns(g.next_ns);
            now = port_clock_ns();
        }
        if (g.blank_ticks == 0 && (g.throttle_skip || now + expected_cost() > g.base_ns + g.period_ns + OVERRUN_SLACK_NS)) {
            g.throttle_skip = 0;
            g.first_dropped++;
            g.next_ns += g.slot_ns;
            return 0;
        }
        alpha = alpha_now(slot_time(now));
    } else {
        /*
         * The tick's frames are planned together. The number is the rate's: the frame period is not a divisor of the tick (144 Hz is
         * 4.8 frames per tick), so a fraction is carried from tick to tick (4, 5, 5, 5, 5, ...). The first frame goes out as soon as the
         * tick is prepared; the others follow at an even spacing so that the last one and the next tick's first one are as far apart as
         * the rest (the preparation of a tick takes a few milliseconds, which a grid that runs on across ticks lands in the middle of a
         * slot). Frame j shows alpha = j / n of the way from the previous tick to this one: the steps of the motion are equal in
         * time however the calls jitter. Without a frame period ("unlimited") frames follow each other as fast as they fit and alpha
         * is the time elapsed.
         */
        if (g.slot_ns != 0) {
            int n;

            g.plan_acc += (double)g.period_ns / (double)g.slot_ns;
            n = (int)g.plan_acc;
            if (n > 64) {
                n = 64;
            }
            g.plan_acc -= (double)n;
            if (g.plan_acc > 2.0) {
                g.plan_acc = 2.0;
            }
            g.plan_n = n;
            g.plan_j = 0;
            g.plan_t0 = now;
            g.plan_s = n > 0 ? g.period_ns / (uint64_t)n : g.period_ns;
            g.next_ns = n > 1 ? now + g.plan_s : 0;
            if (n == 0) {
                return 0; /* the display cannot take a frame every tick: this one is not shown */
            }
            alpha = g.interp ? 0.0 : 1.0;
        } else {
            alpha = -1.0;
        }
        /* The first present obeys the same rule as the others: it never delays the next tick. Its time (and, if the display held the
         * last one back for long, the wait for it) must fit in the tick, else the frame is left out (the previous picture stays up).
         * Not after a tick that showed nothing, though (blank_ticks; the grid's first present above too): the estimate only learns from
         * presents, so one present that took longer than a tick would leave every later one out, for good (FLASH144). */
        if (g.blank_ticks == 0 && (g.throttle_skip || now + expected_cost() > g.base_ns + g.period_ns + OVERRUN_SLACK_NS)) {
            g.throttle_skip = 0;
            g.first_dropped++;
            g.plan_j = g.slot_ns != 0 ? 1 : 0;
            return 0;
        }
    }
    ok = do_present(alpha);
    if (!ok) {
        g.fail_tick = 1;
        g.carry = 1; /* the stream was not shown: it stays and the next tick's commands follow it */
        return 0;
    }
    g.carry = 0;
    if (g.slot_ns != 0 && !(g.turbo || g.test_k > 0)) {
        if (g.use_grid) {
            uint64_t after = port_clock_ns();

            g.next_ns += g.slot_ns;
            if (g.next_ns + g.slot_ns < after) {
                g.next_ns = after; /* fell behind: do not burst */
            }
        } else {
            g.plan_j = 1;
        }
    }
    return 1;
}

/*
 * Presents the tick that was held back once, now, as it is (alpha 1), without the planning and waiting of port_framegen_present_first:
 * a silent tick of hold-to-fast-forward that had to be shown after all (it asked for a snapshot of its picture, which the pause screen
 * draws). Call after port_framegen_tick_end(0). Returns 0 when Aurora could not start a frame.
 */
int port_framegen_present_now(void)
{
    int ok;

    if (!g.can_present) {
        return 0;
    }
    ok = do_present(1.0);
    g.carry = !ok;
    if (!ok) {
        g.fail_tick = 1;
    }
    return ok;
}

void port_framegen_wait_arm(int on)
{
    g.wait_armed = on && g.active && g.can_present && !g.fail_tick;
}

/* Events between two ticks: the window, the menu and the pad keep up with the presented frames. */
static int pump(void)
{
    return port_loop_pump_events() && !port_loop_suspended();
}

void port_framegen_wait(uint64_t deadline_ns)
{
    if (!g.wait_armed || g.fail_tick) {
        port_sleep_until_ns(deadline_ns);
        return;
    }
    for (;;) {
        uint64_t now = port_clock_ns();
        double alpha;

        if (now >= deadline_ns) {
            return;
        }
        if (g.slot_ns != 0 && g.use_grid) {
            if (g.next_ns > now) {
                port_sleep_until_ns(g.next_ns < deadline_ns ? g.next_ns : deadline_ns);
                continue;
            }
            if (now + expected_cost() > deadline_ns + OVERRUN_SLACK_NS) {
                g.skipped++;
                port_sleep_until_ns(deadline_ns); /* would run over the retrace */
                return;
            }
            if (g.throttle_skip) {
                g.throttle_skip = 0;
                g.skipped++;
                g.next_ns += g.slot_ns;
                continue;
            }
            if (now > g.next_ns + g.slot_ns) {
                g.late_slots++;
            }
            if (!pump()) {
                g.fail_tick = 1;
                port_sleep_until_ns(deadline_ns);
                return;
            }
            now = port_clock_ns();
            if (!do_present(alpha_now(slot_time(now)))) {
                g.fail_tick = 1;
                port_sleep_until_ns(deadline_ns);
                return;
            }
            {
                uint64_t after = port_clock_ns();

                g.next_ns += g.slot_ns;
                if (g.next_ns + g.slot_ns < after) {
                    g.next_ns = after; /* fell behind: do not burst */
                }
            }
            continue;
        }
        if (g.slot_ns != 0) {
            /* the tick's planned frames (port_framegen_present_first): frame j is due at plan_t0 + j * plan_s */
            if (g.plan_j >= g.plan_n) {
                port_sleep_until_ns(deadline_ns);
                return;
            }
            g.next_ns = g.plan_t0 + (uint64_t)g.plan_j * g.plan_s;
            if (now > g.next_ns + g.plan_s) {
                g.skipped++; /* a whole spacing late (the display or the machine stalled): drop the frame, never burst to catch up */
                g.late_slots++;
                g.plan_j++;
                continue;
            }
            if (g.next_ns > now) {
                port_sleep_until_ns(g.next_ns < deadline_ns ? g.next_ns : deadline_ns);
                continue;
            }
        }
        if (now + expected_cost() > deadline_ns + OVERRUN_SLACK_NS) {
            g.skipped++;
            port_sleep_until_ns(deadline_ns); /* would run over the retrace */
            return;
        }
        if (g.throttle_skip) {
            g.throttle_skip = 0; /* the display held the last present back for long: leave this slot out, let the queue drain */
            g.skipped++;
            if (g.slot_ns != 0) {
                g.plan_j++;
            } else {
                port_sleep_until_ns(now + 1000000ull);
            }
            continue;
        }
        if (!pump()) {
            g.fail_tick = 1;
            port_sleep_until_ns(deadline_ns);
            return;
        }
        now = port_clock_ns();
        alpha = g.slot_ns != 0 ? (g.interp ? (double)g.plan_j / (double)g.plan_n : 1.0) : -1.0;
        if (!do_present(alpha)) {
            g.fail_tick = 1;
            port_sleep_until_ns(deadline_ns);
            return;
        }
        if (g.slot_ns != 0) {
            g.plan_j++;
        }
    }
}

void port_framegen_wait_turbo(void)
{
    int k, j;

    if (!g.wait_armed || g.fail_tick || g.turbo_done) {
        return;
    }
    g.turbo_done = 1;
    k = test_presents();
    for (j = 2; j <= k; j++) {
        if (!pump() || !do_present(g.interp ? (double)j / (double)k : 1.0)) {
            g.fail_tick = 1;
            return;
        }
    }
}

/* ---- test hook: the camera's motion (port_selftest_framegen.c) ----------------------------------------------------------- */

int port_framegen_test_camera(const uint8_t* prev, uint32_t pn, const uint8_t* cur, uint32_t cn, int camera, double alpha, int rec,
                              PortFramegenCamTest* out)
{
    Tick a, b;
    uint32_t* tab;
    size_t tabsize = 1024;
    int ok, i, k = 0, saved = g_cam_enabled;

    read_params();
    memset(&a, 0, sizeof(a));
    memset(&b, 0, sizeof(b));
    memset(out, 0, sizeof(*out));
    ok = walk_stream(&a, prev, pn);
    a.valid = ok;
    ok = ok && walk_stream(&b, cur, cn);
    if (!ok) {
        tick_free(&a);
        tick_free(&b);
        return 0;
    }
    g_cam_enabled = camera;
    tab = (uint32_t*)calloc(tabsize, sizeof(uint32_t));
    pair_ticks(&b, &a, &tab, &tabsize);
    free(tab);
    g_cam_enabled = saved;
    out->cam_ok = b.cam.ok, out->inliers = b.cam.inliers, out->samples = b.cam.samples;
    out->rot_deg = b.cam.rot_deg, out->rel_trans = b.cam.rel_trans;
    out->pairs = b.pairs, out->moving = b.moving, out->jumps = b.jumps, out->cut = b.cut;
    out->rec_refused = 1;
    for (i = 0; i < b.nmats; i++) {
        const MatRec* r = &b.mats[i];

        if (r->kind != KIND_POS) {
            continue;
        }
        if (k++ == rec) {
            memcpy(out->out, r->v, sizeof(out->out));
            if (r->pair >= 0 && b.it[i].mode != 0) {
                CamEval ce;

                cam_eval_at(&b.cam, alpha, &ce);
                eval_interp(&b.it[i], r->v, 12, alpha, out->out, &ce);
                out->rec_refused = 0;
            }
            break;
        }
    }
    tick_free(&a);
    tick_free(&b);
    return 1;
}

/* ---- test hook: shadow texture matrices (port_selftest_framegen.c) --------------------------------------------------------- */

int port_framegen_test_shadow(const uint8_t* prev, uint32_t pn, const float* notes_prev, int nprev, const uint8_t* cur, uint32_t cn,
                              const float* notes_cur, int ncur, double alpha, int which, PortFramegenShadowTest* out)
{
    Tick a, b;
    int ok, i, k, enabled = g_shadow_enabled;

    read_params();
    memset(&a, 0, sizeof(a));
    memset(&b, 0, sizeof(b));
    memset(out, 0, sizeof(*out));
    g_shadow_nnotes = nprev < SHADOW_NOTES ? nprev : SHADOW_NOTES;
    memcpy(g_shadow_notes, notes_prev, (size_t)g_shadow_nnotes * 12 * sizeof(float));
    ok = walk_stream(&a, prev, pn);
    a.valid = ok;
    g_shadow_nnotes = ncur < SHADOW_NOTES ? ncur : SHADOW_NOTES;
    memcpy(g_shadow_notes, notes_cur, (size_t)g_shadow_nnotes * 12 * sizeof(float));
    ok = ok && walk_stream(&b, cur, cn);
    g_shadow_nnotes = 0;
    if (!ok) {
        tick_free(&a);
        tick_free(&b);
        return 0;
    }
    b.data = (uint8_t*)malloc(cn);
    memcpy(b.data, cur, cn);
    b.cap = b.size = b.stream_size = cn;
    pair_shadow(&b, &a);
    out->writes = b.nsh;
    out->prev_writes = a.nsh;
    for (i = 0; i < b.nsh; i++) {
        out->paired += b.sh[i].pair >= 0;
        out->moving += b.sh[i].moving;
    }
    shadow_patch(&b, alpha);
    if (which >= 0 && which < b.nsh) {
        for (k = 0; k < 12; k++) {
            out->at_alpha[k] = rdf(b.data + b.sh[which].off + 4 * k);
        }
    }
    shadow_patch(&b, 1.0);
    out->restored = memcmp(b.data, cur, cn) == 0;
    g_shadow_enabled = enabled;
    tick_free(&a);
    tick_free(&b);
    return 1;
}

/* ---- test hook: identical models (port_selftest_framegen.c) --------------------------------------------------------------- */

int port_framegen_test_instances(const uint8_t* prev, uint32_t pn, const uint8_t* cur, uint32_t cn, int inst, int* pair, int* status, int* how, int max)
{
    Tick a, b;
    uint32_t* tab;
    size_t tabsize = 1024;
    int ok, i, k = 0, saved = g_inst_enabled;
    int* pos_index; /* record index -> index among the position writes of the first stream */
    PortFlightMat* fm;

    read_params();
    memset(&a, 0, sizeof(a));
    memset(&b, 0, sizeof(b));
    ok = walk_stream(&a, prev, pn);
    a.valid = ok;
    ok = ok && walk_stream(&b, cur, cn);
    if (!ok) {
        tick_free(&a);
        tick_free(&b);
        return -1;
    }
    g_inst_enabled = inst;
    tab = (uint32_t*)calloc(tabsize, sizeof(uint32_t));
    pair_ticks(&b, &a, &tab, &tabsize);
    free(tab);
    g_inst_enabled = saved;
    pos_index = (int*)malloc((size_t)(a.nmats + 1) * sizeof(int));
    for (i = 0; i < a.nmats; i++) {
        pos_index[i] = -1;
        if (a.mats[i].kind == KIND_POS) {
            pos_index[i] = k++;
        }
    }
    fm = (PortFlightMat*)malloc((size_t)(b.nmats + 1) * sizeof(PortFlightMat));
    tick_to_flight(&b, &a, 1, fm);
    k = 0;
    for (i = 0; i < b.nmats; i++) {
        const MatRec* r = &b.mats[i];

        if (r->kind != KIND_POS) {
            continue;
        }
        if (k < max) {
            pair[k] = r->pair >= 0 ? pos_index[r->pair] : -1;
            status[k] = fm[i].status;
            how[k] = fm[i].how;
        }
        k++;
    }
    free(fm);
    free(pos_index);
    tick_free(&a);
    tick_free(&b);
    return k;
}

/* ---- offline: recorded ticks pair again (port_framegen_offline.c) --------------------------------------------------------- */

static Tick g_off[2];
static int g_off_cur, g_off_have_prev;
static uint32_t* g_off_tab;
static size_t g_off_tabsize;

void port_framegen_offline_reset(void)
{
    g_off_have_prev = 0;
    g_off[0].valid = g_off[1].valid = 0;
}

int port_framegen_offline_tick(const PortFlightMat* in, int n, int interp, PortFlightMat* out, PortFlightTick* st)
{
    Tick* cur = &g_off[g_off_cur];
    Tick* prev = &g_off[g_off_cur ^ 1];
    int i, paired_run = 0;

    read_params();
    if (g_off_tab == NULL) {
        g_off_tabsize = 1024;
        g_off_tab = (uint32_t*)calloc(g_off_tabsize, sizeof(uint32_t));
    }
    cur->nmats = 0;
    cur->blocks_ok = 0;
    cur->stream_size = 0;
    for (i = 0; i < n; i++) {
        MatRec* r = tick_add_rec(cur);

        r->kind = in[i].kind, r->slot = in[i].slot, r->ctx = in[i].ctx, r->occ = in[i].occ, r->nwords = in[i].nwords;
        r->blk = in[i].kind == KIND_PROJ ? FG_NO_BLK : in[i].blk;
        memcpy(r->v, in[i].v, sizeof(r->v));
    }
    cur->walk_ok = cur->valid = 1;
    cur->pairs = cur->moving = cur->jumps = cur->cut = cur->npaired = 0;
    memset(&cur->cam, 0, sizeof(cur->cam));
    if (interp && g_off_have_prev && prev->valid) {
        pair_ticks(cur, prev, &g_off_tab, &g_off_tabsize);
        paired_run = 1;
    } else {
        for (i = 0; i < cur->nmats; i++) {
            cur->mats[i].pair = -1;
            cur->mats[i].why = 3;
        }
    }
    ensure_blocks(cur);
    tick_to_flight(cur, paired_run ? prev : NULL, interp, out);
    memset(st, 0, sizeof(*st));
    st->nmats = (uint32_t)cur->nmats;
    st->flags = (interp ? PORT_FLIGHT_TF_INTERP : 0) | (cur->cut ? PORT_FLIGHT_TF_CUT : 0) | (cur->cam.ok ? PORT_FLIGHT_TF_CAMERA : 0) | PORT_FLIGHT_TF_WALKED;
    st->pairs = cur->pairs, st->moving = cur->moving, st->jumps = cur->jumps;
    st->cam_rot_deg = (float)cur->cam.rot_deg, st->cam_rel_trans = (float)cur->cam.rel_trans;
    st->cam_inliers = cur->cam.inliers, st->cam_samples = cur->cam.samples;
    g_off_cur ^= 1;
    g_off_have_prev = 1;
    return cur->minfo.ambiguous;
}
