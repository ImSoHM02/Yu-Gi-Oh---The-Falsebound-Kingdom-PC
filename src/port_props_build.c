/*
 * Props: the combined model of a prop group as one big-endian HSD archive (port_props_build.h, port/docs/props.md).
 *
 * An HSD archive is a 0x20-byte header (file size, data size, relocation count, public count, extern count, version), the data block,
 * the relocation table (the data offsets of every pointer word; a pointer word holds a data offset until the parse relocates it), the
 * public table (data offset, name offset) and the names (handbook 2.2). The merge copies each asset's data block once (32-byte aligned)
 * and adds the block's base to its pointer words and relocations, then appends the new descriptions in console layout:
 *
 *   SceneData { models, camera (the first asset's), lights (the first asset's), fog = NULL }
 *   models[]  one ModelSetDesc per prop and model set of its asset, NULL-terminated
 *   ModelSetDesc { joint = wrapper, anim / matanim / shapeanim = one-entry lists of wrapper animation joints, or NULL }
 *   wrapper HSD_Joint (0x40) { flags = the three ROOT draw bits, child = the asset's root (or a part's path copy), the prop's
 *                               rotation, scale and position }
 *   wrapper HSD_AnimJoint (0x14) / HSD_MatAnimJoint (0xC) / HSD_ShapeAnimJoint (0xC) { child = the asset's first animation set }
 *
 * Every prop is its own model set, so model_build_joints loads and resolves each copy separately (HSD_JObjLoadJoint, then
 * HSD_JObjResolveRefsAll): envelopes, constraints and instance joints, which HSD resolves through its ID table keyed by description
 * address, find the joints of their own copy (the table keeps the joint loaded last for an address). The shared descriptions'
 * `next` links are never changed: a wrapper is a model set root (next = NULL, as HSD_JObjAddChild requires) whose child is the
 * asset's root, and the asset's own links stay as the file has them.
 */
#include "port_props_build.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NONE 0xFFFFFFFFu
#define MAX_SETS 16
#define MAX_DEPTH 96
#define MAX_NODES 200000

/* HSD joint flags (src/sysdolphin/baselib/jobj.h) */
#define J_PTCL (1u << 5)
#define J_INSTANCE (1u << 12)
#define J_SPLINE (1u << 14)
#define J_IK (3u << 21)
#define J_ROOT_MASK ((1u << 28) | (1u << 29) | (1u << 30))
#define POBJ_TYPE_MASK 0x3000u
#define POBJ_ENVELOPE 0x2000u

typedef struct Arc {
    const uint8_t* b;
    uint32_t size;
    const uint8_t* data;
    uint32_t data_size;
    const uint8_t* rel; /* big-endian table */
    uint32_t nrel;
    uint32_t* srel;     /* sorted copy */
    uint32_t scene;
    int nsets;
    uint32_t set[MAX_SETS];
    uint32_t version;
} Arc;

static uint32_t be32(const uint8_t* p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static void put32(uint8_t* p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static uint32_t f2u(float f)
{
    uint32_t u;

    memcpy(&u, &f, 4);
    return u;
}

static float u2f(uint32_t u)
{
    float f;

    memcpy(&f, &u, 4);
    return f;
}

static int cmp_u32(const void* a, const void* b)
{
    uint32_t x = *(const uint32_t*)a, y = *(const uint32_t*)b;

    return x < y ? -1 : x > y;
}

static uint32_t rd(const Arc* a, uint32_t off)
{
    return off <= a->data_size - 4 && a->data_size >= 4 ? be32(a->data + off) : 0;
}

static int is_ptr(const Arc* a, uint32_t off)
{
    return a->srel != NULL && bsearch(&off, a->srel, a->nrel, 4, cmp_u32) != NULL;
}

/* The pointer at data offset `off`, or NONE (NULL, not a relocated word, or out of the data). */
static uint32_t ptr(const Arc* a, uint32_t off)
{
    uint32_t v;

    if (off == NONE || !is_ptr(a, off)) {
        return NONE;
    }
    v = rd(a, off);
    return v < a->data_size ? v : NONE;
}

static void arc_close(Arc* a)
{
    free(a->srel);
    a->srel = NULL;
}

static int arc_open(Arc* a, const uint8_t* b, uint32_t size, char* why, size_t why_size)
{
    uint32_t file_size, data_size, nrel, npub, next, i, tables, strings;

    memset(a, 0, sizeof(*a));
    if (b == NULL || size < 0x20) {
        snprintf(why, why_size, "not an HSD archive (%u bytes)", (unsigned)size);
        return 0;
    }
    file_size = be32(b);
    data_size = be32(b + 4);
    nrel = be32(b + 8);
    npub = be32(b + 12);
    next = be32(b + 16);
    tables = 0x20u + data_size + nrel * 4u + npub * 8u + next * 8u;
    if (file_size > size || file_size < 0x20 || data_size > file_size || nrel > file_size / 4 || npub > 4096 || next > 4096 || tables > file_size) {
        snprintf(why, why_size, "not a big-endian HSD archive (header: file size 0x%X, data 0x%X, %u relocations)", (unsigned)file_size,
                 (unsigned)data_size, (unsigned)nrel);
        return 0;
    }
    if (next != 0) {
        snprintf(why, why_size, "the archive names %u external symbol(s); a prop must stand alone", (unsigned)next);
        return 0;
    }
    a->b = b;
    a->size = file_size;
    a->data = b + 0x20;
    a->data_size = data_size;
    a->rel = b + 0x20 + data_size;
    a->nrel = nrel;
    a->version = be32(b + 0x14);
    a->srel = (uint32_t*)malloc((size_t)(nrel ? nrel : 1) * 4);
    if (a->srel == NULL) {
        snprintf(why, why_size, "out of memory");
        return 0;
    }
    for (i = 0; i < nrel; i++) {
        a->srel[i] = be32(a->rel + 4 * i);
        if (a->srel[i] > data_size - 4 || (a->srel[i] & 3) != 0) {
            snprintf(why, why_size, "relocation %u points outside the data", (unsigned)i);
            arc_close(a);
            return 0;
        }
    }
    qsort(a->srel, nrel, 4, cmp_u32);
    strings = tables;
    a->scene = NONE;
    for (i = 0; i < npub; i++) {
        const uint8_t* e = a->rel + nrel * 4u + i * 8u;
        uint32_t off = be32(e), name = be32(e + 4);

        if (strings + name < file_size && off < data_size) {
            const char* s = (const char*)b + strings + name;
            size_t room = file_size - (strings + name);

            if (room >= 11 && memcmp(s, "scene_data", 11) == 0) {
                a->scene = off;
            }
        }
    }
    if (a->scene == NONE || a->scene > data_size - 16) {
        snprintf(why, why_size, "the archive has no scene_data (a model archive of the disc's kind)");
        arc_close(a);
        return 0;
    }
    {
        uint32_t list = ptr(a, a->scene);

        for (i = 0; list != NONE && i < MAX_SETS; i++) {
            uint32_t ms = ptr(a, list + 4 * i);

            if (ms == NONE) {
                break;
            }
            if (ms > data_size - 16) {
                break;
            }
            a->set[a->nsets++] = ms;
        }
    }
    if (a->nsets == 0) {
        snprintf(why, why_size, "the archive's scene_data has no model set");
        arc_close(a);
        return 0;
    }
    return 1;
}

/* Entry `i` of a NULL-terminated pointer list, NONE past its end. */
static uint32_t list_at(const Arc* a, uint32_t list, int i)
{
    int k;

    if (list == NONE) {
        return NONE;
    }
    for (k = 0; k <= i; k++) {
        uint32_t e = ptr(a, list + 4u * (uint32_t)k);

        if (e == NONE) {
            return NONE;
        }
        if (k == i) {
            return e;
        }
    }
    return NONE;
}

/* ---- animation lengths, as model.c's model_anim_length / model_matanim_length / model_shapeanim_length ----------------------- */

static void aobj_len(const Arc* a, uint32_t aobj, float* max)
{
    if (aobj != NONE) {
        float e = u2f(rd(a, aobj + 4));

        if (*max < e) {
            *max = e;
        }
    }
}

static void anim_len(const Arc* a, uint32_t j, float* max, int depth, int* nodes)
{
    for (; j != NONE && depth < MAX_DEPTH && ++*nodes < MAX_NODES; j = ptr(a, j + 4)) {
        aobj_len(a, ptr(a, j + 8), max);
        anim_len(a, ptr(a, j), max, depth + 1, nodes);
    }
}

static void chain_len(const Arc* a, uint32_t c, float* max, int* nodes)
{
    for (; c != NONE && ++*nodes < MAX_NODES; c = ptr(a, c)) {
        aobj_len(a, ptr(a, c + 4), max);
    }
}

static void matanim_len(const Arc* a, uint32_t j, float* max, int depth, int* nodes)
{
    for (; j != NONE && depth < MAX_DEPTH && ++*nodes < MAX_NODES; j = ptr(a, j + 4)) {
        uint32_t m;

        for (m = ptr(a, j + 8); m != NONE && ++*nodes < MAX_NODES; m = ptr(a, m)) {
            uint32_t aobj = ptr(a, m + 4), tex = ptr(a, m + 8), ren = ptr(a, m + 12);

            if (aobj != NONE) {
                aobj_len(a, aobj, max);
            } else if (tex != NONE) {
                for (; tex != NONE && ++*nodes < MAX_NODES; tex = ptr(a, tex)) {
                    aobj_len(a, ptr(a, tex + 8), max);
                }
            } else if (ren != NONE) {
                if (ptr(a, ren) != NONE) {
                    chain_len(a, ptr(a, ren), max, nodes);
                } else {
                    chain_len(a, ptr(a, ren + 4), max, nodes);
                }
            }
        }
        matanim_len(a, ptr(a, j), max, depth + 1, nodes);
    }
}

static void shapeanim_len(const Arc* a, uint32_t j, float* max, int depth, int* nodes)
{
    for (; j != NONE && depth < MAX_DEPTH && ++*nodes < MAX_NODES; j = ptr(a, j + 4)) {
        uint32_t d;

        for (d = ptr(a, j + 8); d != NONE && ++*nodes < MAX_NODES; d = ptr(a, d)) {
            chain_len(a, ptr(a, d + 4), max, nodes);
        }
        shapeanim_len(a, ptr(a, j), max, depth + 1, nodes);
    }
}

/* Animation objects that name a joint by its description (HSD_AObjDesc.obj_id: HSD_AObjLoadDesc looks it up in HSD's ID table when the
 * animation is attached, and the joint's position then follows that joint, jobj.c HSD_JObjMakeMatrix). */
static int aobj_ref(const Arc* a, uint32_t aobj)
{
    return aobj != NONE && ptr(a, aobj + 0xC) != NONE;
}

static int anim_refs(const Arc* a, uint32_t j, int depth, int* nodes)
{
    int n = 0;

    for (; j != NONE && depth < MAX_DEPTH && ++*nodes < MAX_NODES; j = ptr(a, j + 4)) {
        n += aobj_ref(a, ptr(a, j + 8));
        n += anim_refs(a, ptr(a, j), depth + 1, nodes);
    }
    return n;
}

static int count_anim_refs(const Arc* a)
{
    int j, s, k, n = 0, nodes = 0;

    for (s = 0; s < a->nsets; s++) {
        for (j = 0; j < 9; j++) {
            uint32_t e = list_at(a, ptr(a, a->set[s] + 4), j);

            if (e == NONE) {
                break;
            }
            n += anim_refs(a, e, 0, &nodes);
        }
        (void)k;
    }
    return n;
}

/* The first animation set with frames over all model sets (model_parse_archive: anim_length[j], then the first j != 0). */
static int first_anim_set(const Arc* a)
{
    int j, s, nodes = 0;

    for (j = 0; j < 9; j++) {
        uint32_t frames = 0;

        for (s = 0; s < a->nsets; s++) {
            uint32_t ms = a->set[s];
            float len;
            uint32_t e;

            if ((e = list_at(a, ptr(a, ms + 4), j)) != NONE) {
                len = 0.0f;
                anim_len(a, e, &len, 0, &nodes);
                frames = (uint32_t)len > frames ? (uint32_t)len : frames;
            }
            if ((e = list_at(a, ptr(a, ms + 8), j)) != NONE) {
                len = 0.0f;
                matanim_len(a, e, &len, 0, &nodes);
                frames = (uint32_t)len > frames ? (uint32_t)len : frames;
            }
            if ((e = list_at(a, ptr(a, ms + 12), j)) != NONE) {
                len = 0.0f;
                shapeanim_len(a, e, &len, 0, &nodes);
                frames = (uint32_t)len > frames ? (uint32_t)len : frames;
            }
        }
        if (frames != 0) {
            return j;
        }
    }
    return -1;
}

/* ---- the joint trees: meshes in draw-tree order --------------------------------------------------------------------------------- */

typedef struct Walk {
    const Arc* a;
    int set;           /* the model set being walked */
    int joints, dobjs, refs, nodes;
    uint32_t dl_bytes; /* display-list bytes of every mesh (a PObj's display list is n_display blocks of 32 bytes) */
    uint32_t f_dl_bytes; /* those of the part found */
    /* the part searched for (-1 = count only) and where it was found */
    int want;
    int found;
    int depth;
    uint32_t path[MAX_DEPTH];  /* joints from the model set's root */
    int child_ix[MAX_DEPTH];   /* the position of path[i] among its parent's children (0 for the root) */
    int f_set, f_depth, f_dobj_ix;
    uint32_t f_path[MAX_DEPTH];
    int f_child_ix[MAX_DEPTH];
    uint32_t f_dobj;
} Walk;

static void walk_joint(Walk* w, uint32_t j, int child_ix)
{
    const Arc* a = w->a;
    uint32_t flags, c;
    int ci;

    if (j == NONE || w->depth >= MAX_DEPTH || ++w->nodes > MAX_NODES || j > a->data_size - 0x40) {
        return;
    }
    w->path[w->depth] = j;
    w->child_ix[w->depth] = child_ix;
    w->depth++;
    w->joints++;
    flags = rd(a, j + 4);
    if (ptr(a, j + 0x3C) != NONE || (flags & J_INSTANCE)) {
        w->refs = 1;
    }
    if (!(flags & (J_PTCL | J_SPLINE))) {
        uint32_t d;
        int di = 0;

        for (d = ptr(a, j + 0x10); d != NONE && ++w->nodes < MAX_NODES; d = ptr(a, d + 4), di++) {
            uint32_t p, dl = 0;

            for (p = ptr(a, d + 12); p != NONE && ++w->nodes < MAX_NODES; p = ptr(a, p + 4)) {
                if ((rd(a, p + 12) >> 16 & POBJ_TYPE_MASK) == POBJ_ENVELOPE) {
                    w->refs = 1;
                }
                dl += (rd(a, p + 12) & 0xFFFFu) * 32u;
            }
            w->dl_bytes += dl;
            if (w->want >= 0 && w->dobjs == w->want && !w->found) {
                w->found = 1;
                w->f_set = w->set;
                w->f_depth = w->depth;
                memcpy(w->f_path, w->path, sizeof(w->path));
                memcpy(w->f_child_ix, w->child_ix, sizeof(w->child_ix));
                w->f_dobj = d;
                w->f_dobj_ix = di;
                w->f_dl_bytes = dl;
            }
            w->dobjs++;
        }
    }
    if (!(flags & J_INSTANCE)) {
        for (c = ptr(a, j + 8), ci = 0; c != NONE && w->nodes < MAX_NODES; c = ptr(a, c + 0xC), ci++) {
            walk_joint(w, c, ci);
        }
    }
    w->depth--;
}

static void walk_all(Walk* w, const Arc* a, int want)
{
    int s;

    memset(w, 0, sizeof(*w));
    w->a = a;
    w->want = want;
    for (s = 0; s < a->nsets; s++) {
        w->set = s;
        walk_joint(w, ptr(a, a->set[s]), 0);
    }
}

int port_props_asset_info(const uint8_t* bytes, uint32_t size, PortPropAssetInfo* info, char* why, size_t why_size)
{
    Arc a;
    Walk* w;

    memset(info, 0, sizeof(*info));
    if (!arc_open(&a, bytes, size, why, why_size)) {
        return 0;
    }
    w = (Walk*)malloc(sizeof(Walk));
    if (w == NULL) {
        arc_close(&a);
        snprintf(why, why_size, "out of memory");
        return 0;
    }
    walk_all(w, &a, -1);
    info->model_sets = a.nsets;
    info->joints = w->joints;
    info->dobjs = w->dobjs;
    info->dl_bytes = w->dl_bytes;
    info->has_refs = w->refs;
    info->anim_set = first_anim_set(&a);
    info->anim_refs = count_anim_refs(&a);
    free(w);
    arc_close(&a);
    if (info->joints == 0) {
        snprintf(why, why_size, "the archive's model sets have no joints");
        return 0;
    }
    return 1;
}

/* Finds mesh `part` and checks that it can stand alone. w must be filled by walk_all(w, a, part). */
static int part_check(const Walk* w, int part, char* why, size_t why_size)
{
    const Arc* a = w->a;
    uint32_t p, leaf_flags;
    int i;

    if (!w->found) {
        snprintf(why, why_size, "the asset has %d mesh%s (parts 0 to %d), not part %d", w->dobjs, w->dobjs == 1 ? "" : "es", w->dobjs - 1, part);
        return 0;
    }
    for (i = 0; i < w->f_depth; i++) {
        uint32_t fl = rd(a, w->f_path[i] + 4);

        if (fl & J_IK) {
            snprintf(why, why_size, "part %d hangs under an IK joint, whose matrix only the solver gives", part);
            return 0;
        }
    }
    leaf_flags = rd(a, w->f_path[w->f_depth - 1] + 4);
    if (leaf_flags & (J_INSTANCE | J_PTCL | J_SPLINE)) {
        snprintf(why, why_size, "part %d sits on an instance, particle or spline joint", part);
        return 0;
    }
    for (p = ptr(a, w->f_dobj + 12); p != NONE; p = ptr(a, p + 4)) {
        uint32_t type = rd(a, p + 12) >> 16 & POBJ_TYPE_MASK;

        if (type == POBJ_ENVELOPE || (type == 0 && ptr(a, p + 0x14) != NONE)) {
            snprintf(why, why_size, "part %d is skinned to other joints (an envelope mesh); only a rigid mesh can stand alone", part);
            return 0;
        }
    }
    return 1;
}

int port_props_part_ok(const uint8_t* bytes, uint32_t size, int part, uint32_t* dl_bytes, char* why, size_t why_size)
{
    Arc a;
    Walk* w;
    int ok;

    if (!arc_open(&a, bytes, size, why, why_size)) {
        return 0;
    }
    w = (Walk*)malloc(sizeof(Walk));
    if (w == NULL) {
        arc_close(&a);
        snprintf(why, why_size, "out of memory");
        return 0;
    }
    walk_all(w, &a, part);
    ok = part_check(w, part, why, why_size);
    if (ok && dl_bytes != NULL) {
        *dl_bytes = w->f_dl_bytes;
    }
    free(w);
    arc_close(&a);
    return ok;
}

/* ---- the output ---------------------------------------------------------------------------------------------------------------- */

typedef struct Out {
    uint8_t* d;
    uint32_t n, cap;
    uint32_t* rel;
    uint32_t nrel, crel;
    int oom;
} Out;

static void o_reserve(Out* o, uint32_t more)
{
    if (o->oom) {
        return;
    }
    if (o->n + more > o->cap) {
        uint32_t cap = o->cap ? o->cap : 0x10000;
        uint8_t* d;

        while (cap < o->n + more) {
            cap *= 2;
        }
        d = (uint8_t*)realloc(o->d, cap);
        if (d == NULL) {
            o->oom = 1;
            return;
        }
        memset(d + o->cap, 0, cap - o->cap);
        o->d = d;
        o->cap = cap;
    }
}

/* Room for `size` zero bytes at a 4-byte (or `align`) boundary; returns its data offset. */
static uint32_t o_alloc(Out* o, uint32_t size, uint32_t align)
{
    uint32_t at = (o->n + align - 1) & ~(align - 1);

    o_reserve(o, at - o->n + size);
    if (o->oom) {
        return 0;
    }
    o->n = at + size;
    return at;
}

static void o_rel(Out* o, uint32_t at)
{
    if (o->oom) {
        return;
    }
    if (o->nrel >= o->crel) {
        uint32_t c = o->crel ? o->crel * 2 : 4096;
        uint32_t* r = (uint32_t*)realloc(o->rel, (size_t)c * 4);

        if (r == NULL) {
            o->oom = 1;
            return;
        }
        o->rel = r;
        o->crel = c;
    }
    o->rel[o->nrel++] = at;
}

static void o_w32(Out* o, uint32_t at, uint32_t v)
{
    if (!o->oom) {
        put32(o->d + at, v);
    }
}

/* A pointer field: `target` is a data offset of the output, NONE = NULL (no relocation). */
static void o_ptr(Out* o, uint32_t at, uint32_t target)
{
    if (o->oom) {
        return;
    }
    if (target == NONE) {
        put32(o->d + at, 0);
        return;
    }
    put32(o->d + at, target);
    o_rel(o, at);
}

/* A pointer field copied from the asset: the original's target moved to the asset's base, NULL stays NULL. */
static void o_keep(Out* o, uint32_t at, const Arc* a, uint32_t base, uint32_t src_field)
{
    uint32_t t = ptr(a, src_field);

    o_ptr(o, at, t == NONE ? NONE : base + t);
}

/* The `ix`-th node of a child list (child at +0, next at +4: the three animation joint kinds), NONE when it is missing. */
static uint32_t nth_child(const Arc* a, uint32_t node, int ix)
{
    uint32_t c;
    int i;

    if (node == NONE) {
        return NONE;
    }
    c = ptr(a, node);
    for (i = 0; c != NONE && i < ix; i++) {
        c = ptr(a, c + 4);
    }
    return c;
}

static uint32_t nth_link(const Arc* a, uint32_t first, int ix, uint32_t next_at)
{
    int i;

    for (i = 0; first != NONE && i < ix; i++) {
        first = ptr(a, first + next_at);
    }
    return first;
}

/* The path copies of a part (joints, and the animation joints that run parallel to them); returns the copy of the root joint. */
static uint32_t emit_part_joints(Out* o, const Walk* w, uint32_t base)
{
    const Arc* a = w->a;
    uint32_t copy[MAX_DEPTH];
    uint32_t dobj;
    int i, n = w->f_depth;

    for (i = 0; i < n; i++) {
        copy[i] = o_alloc(o, 0x40, 4);
    }
    dobj = o_alloc(o, 0x10, 4);
    if (o->oom) {
        return NONE;
    }
    for (i = 0; i < n; i++) {
        uint32_t src = w->f_path[i], at = copy[i], k;
        uint32_t flags = rd(a, src + 4);

        o_keep(o, at, a, base, src);            /* class name */
        o_w32(o, at + 4, i + 1 < n ? (flags & ~(7u << 18)) : flags); /* the ancestors draw nothing themselves */
        o_ptr(o, at + 8, i + 1 < n ? copy[i + 1] : NONE);
        o_ptr(o, at + 0xC, NONE);
        o_ptr(o, at + 0x10, i + 1 < n ? NONE : dobj);
        for (k = 0x14; k < 0x38; k += 4) {
            o_w32(o, at + k, rd(a, src + k)); /* rotation, scale, position */
        }
        o_keep(o, at + 0x38, a, base, src + 0x38); /* the inverse bind matrix, if any */
        o_ptr(o, at + 0x3C, NONE);                 /* constraints are left out: they name joints of the whole tree */
    }
    o_keep(o, dobj, a, base, w->f_dobj);
    o_ptr(o, dobj + 4, NONE);
    o_keep(o, dobj + 8, a, base, w->f_dobj + 8);
    o_keep(o, dobj + 12, a, base, w->f_dobj + 12);
    return copy[0];
}

/* kind 0 = HSD_AnimJoint (0x14), 1 = HSD_MatAnimJoint (0xC), 2 = HSD_ShapeAnimJoint (0xC): the path copies of a part's animation. */
static uint32_t emit_part_anim(Out* o, const Walk* w, uint32_t base, uint32_t root, int kind)
{
    const Arc* a = w->a;
    uint32_t src[MAX_DEPTH], copy[MAX_DEPTH];
    int i, n = w->f_depth, have = 0;
    uint32_t size = kind == 0 ? 0x14 : 0xC;

    if (root == NONE) {
        return NONE;
    }
    src[0] = root;
    for (i = 1; i < n; i++) {
        src[i] = nth_child(a, src[i - 1], w->f_child_ix[i]);
    }
    for (i = 0; i < n && src[i] != NONE; i++) {
        copy[i] = o_alloc(o, size, 4);
        have = i + 1;
    }
    if (o->oom) {
        return NONE;
    }
    for (i = 0; i < have; i++) {
        uint32_t at = copy[i];

        o_ptr(o, at, i + 1 < have ? copy[i + 1] : NONE);
        o_ptr(o, at + 4, NONE);
        if (kind == 0) {
            o_keep(o, at + 8, a, base, src[i] + 8); /* the joint's keyframes */
            o_ptr(o, at + 12, NONE);                /* constraint animations: left out with the constraints */
            o_w32(o, at + 16, rd(a, src[i] + 16));
        } else if (i + 1 == n) {
            /* the leaf: a one-element copy of the mesh's entry in the joint's per-mesh list */
            uint32_t first = ptr(a, src[i] + 8);
            uint32_t one = nth_link(a, first, w->f_dobj_ix, kind == 1 ? 0 : 0);

            if (one != NONE) {
                uint32_t c = o_alloc(o, kind == 1 ? 0x10 : 0x8, 4);

                if (o->oom) {
                    return NONE;
                }
                o_ptr(o, c, NONE);
                o_keep(o, c + 4, a, base, one + 4);
                if (kind == 1) {
                    o_keep(o, c + 8, a, base, one + 8);
                    o_keep(o, c + 12, a, base, one + 12);
                }
                o_ptr(o, at + 8, c);
            } else {
                o_ptr(o, at + 8, NONE);
            }
        } else {
            o_ptr(o, at + 8, NONE);
        }
    }
    return copy[0];
}

/* A one-entry animation list [wrapper, NULL] around `child` (kind as above); NONE when child is NONE. */
static uint32_t emit_anim_list(Out* o, uint32_t child, int kind)
{
    uint32_t wrap, list;

    if (child == NONE) {
        return NONE;
    }
    wrap = o_alloc(o, kind == 0 ? 0x14 : 0xC, 4);
    list = o_alloc(o, 8, 4);
    if (o->oom) {
        return NONE;
    }
    o_ptr(o, wrap, child);
    o_ptr(o, wrap + 4, NONE);
    if (kind == 0) {
        o_ptr(o, wrap + 8, NONE);
        o_ptr(o, wrap + 12, NONE);
        o_w32(o, wrap + 16, 0);
    } else {
        o_ptr(o, wrap + 8, NONE);
    }
    o_ptr(o, list, wrap);
    o_ptr(o, list + 4, NONE);
    return list;
}

int port_props_build(const PortPropBuildAsset* assets, int n_assets, const PortPropBuildItem* items, int n_items, uint8_t** out,
                     uint32_t* out_size, char* why, size_t why_size)
{
    Arc* arc = NULL;
    uint32_t* base = NULL;
    int* anim_set = NULL;
    Walk* w = NULL;
    uint32_t* sets = NULL; /* the ModelSetDesc of every model set made */
    int n_sets = 0, cap_sets = 0;
    Out o;
    int i, k, ok = 0;
    uint32_t scene, list, strings_len, tables, file_size;
    uint8_t* file = NULL;
    static const char k_strings[] = "scene_data\0" PORT_PROPS_MARKER;

    memset(&o, 0, sizeof(o));
    *out = NULL;
    *out_size = 0;
    if (n_assets <= 0 || n_items <= 0) {
        snprintf(why, why_size, "the group has no props");
        return 0;
    }
    arc = (Arc*)calloc((size_t)n_assets, sizeof(Arc));
    base = (uint32_t*)calloc((size_t)n_assets, sizeof(uint32_t));
    anim_set = (int*)calloc((size_t)n_assets, sizeof(int));
    w = (Walk*)malloc(sizeof(Walk));
    if (arc == NULL || base == NULL || anim_set == NULL || w == NULL) {
        snprintf(why, why_size, "out of memory");
        goto done;
    }
    for (k = 0; k < n_assets; k++) {
        char sub[200];

        if (!arc_open(&arc[k], assets[k].bytes, assets[k].size, sub, sizeof(sub))) {
            snprintf(why, why_size, "asset %d: %s", k, sub);
            goto done;
        }
        anim_set[k] = first_anim_set(&arc[k]);
    }

    /* every asset's data block once, its pointer words and relocations moved by its base */
    for (k = 0; k < n_assets; k++) {
        const Arc* a = &arc[k];
        uint32_t r;

        base[k] = o_alloc(&o, a->data_size, 32);
        if (o.oom) {
            break;
        }
        memcpy(o.d + base[k], a->data, a->data_size);
        for (r = 0; r < a->nrel; r++) {
            uint32_t at = base[k] + a->srel[r];

            put32(o.d + at, be32(o.d + at) + base[k]);
            o_rel(&o, at);
        }
    }

    /* the props: one model set per prop and model set of its asset */
    for (i = 0; i < n_items && !o.oom; i++) {
        const PortPropBuildItem* it = &items[i];
        const Arc* a;
        int s;

        if (it->asset < 0 || it->asset >= n_assets) {
            snprintf(why, why_size, "prop %d names asset %d of %d", i, it->asset, n_assets);
            goto done;
        }
        a = &arc[it->asset];
        if (it->part >= 0) {
            char sub[200];

            walk_all(w, a, it->part);
            if (!part_check(w, it->part, sub, sizeof(sub))) {
                snprintf(why, why_size, "prop %d: %s", i, sub);
                goto done;
            }
        }
        for (s = 0; s < a->nsets && !o.oom; s++) {
            uint32_t ms = a->set[s], root, wrap, desc, an = NONE, mat = NONE, shp = NONE;
            int as = anim_set[it->asset];

            if (it->part >= 0 && s != w->f_set) {
                continue;
            }
            if (it->part >= 0) {
                root = emit_part_joints(&o, w, base[it->asset]);
                if (as >= 0) {
                    an = emit_part_anim(&o, w, base[it->asset], list_at(a, ptr(a, ms + 4), as), 0);
                    mat = emit_part_anim(&o, w, base[it->asset], list_at(a, ptr(a, ms + 8), as), 1);
                    shp = emit_part_anim(&o, w, base[it->asset], list_at(a, ptr(a, ms + 12), as), 2);
                }
            } else {
                root = ptr(a, ms);
                if (root == NONE) {
                    continue; /* an empty model set */
                }
                root += base[it->asset];
                if (as >= 0) {
                    uint32_t e;

                    an = (e = list_at(a, ptr(a, ms + 4), as)) != NONE ? base[it->asset] + e : NONE;
                    mat = (e = list_at(a, ptr(a, ms + 8), as)) != NONE ? base[it->asset] + e : NONE;
                    shp = (e = list_at(a, ptr(a, ms + 12), as)) != NONE ? base[it->asset] + e : NONE;
                }
            }
            wrap = o_alloc(&o, 0x40, 4);
            desc = o_alloc(&o, 0x10, 4);
            if (o.oom) {
                break;
            }
            o_ptr(&o, wrap, NONE);
            o_w32(&o, wrap + 4, J_ROOT_MASK);
            o_ptr(&o, wrap + 8, root);
            o_ptr(&o, wrap + 0xC, NONE);
            o_ptr(&o, wrap + 0x10, NONE);
            o_w32(&o, wrap + 0x14, f2u(it->rot[0]));
            o_w32(&o, wrap + 0x18, f2u(it->rot[1]));
            o_w32(&o, wrap + 0x1C, f2u(it->rot[2]));
            o_w32(&o, wrap + 0x20, f2u(it->scale[0]));
            o_w32(&o, wrap + 0x24, f2u(it->scale[1]));
            o_w32(&o, wrap + 0x28, f2u(it->scale[2]));
            o_w32(&o, wrap + 0x2C, f2u(it->pos[0]));
            o_w32(&o, wrap + 0x30, f2u(it->pos[1]));
            o_w32(&o, wrap + 0x34, f2u(it->pos[2]));
            o_ptr(&o, wrap + 0x38, NONE);
            o_ptr(&o, wrap + 0x3C, NONE);
            o_ptr(&o, desc, wrap);
            o_ptr(&o, desc + 4, emit_anim_list(&o, an, 0));
            o_ptr(&o, desc + 8, emit_anim_list(&o, mat, 1));
            o_ptr(&o, desc + 12, emit_anim_list(&o, shp, 2));
            if (n_sets >= cap_sets) {
                int c = cap_sets ? cap_sets * 2 : 64;
                uint32_t* p = (uint32_t*)realloc(sets, (size_t)c * 4);

                if (p == NULL) {
                    o.oom = 1;
                    break;
                }
                sets = p;
                cap_sets = c;
            }
            sets[n_sets++] = desc;
        }
    }
    if (o.oom) {
        snprintf(why, why_size, "out of memory");
        goto done;
    }
    if (n_sets == 0) {
        snprintf(why, why_size, "no prop of the group has a joint tree");
        goto done;
    }
    list = o_alloc(&o, 4u * (uint32_t)(n_sets + 1), 4);
    scene = o_alloc(&o, 16, 4);
    if (o.oom) {
        snprintf(why, why_size, "out of memory");
        goto done;
    }
    for (i = 0; i < n_sets; i++) {
        o_ptr(&o, list + 4u * (uint32_t)i, sets[i]);
    }
    o_ptr(&o, list + 4u * (uint32_t)n_sets, NONE);
    o_ptr(&o, scene, list);
    o_keep(&o, scene + 4, &arc[0], base[0], arc[0].scene + 4); /* the first asset's camera and light sets (nothing reads them) */
    o_keep(&o, scene + 8, &arc[0], base[0], arc[0].scene + 8);
    o_ptr(&o, scene + 12, NONE);
    o_alloc(&o, 0, 32);
    if (o.oom) {
        snprintf(why, why_size, "out of memory");
        goto done;
    }

    /* header, data, relocations (sorted), two public symbols, their names */
    qsort(o.rel, o.nrel, 4, cmp_u32);
    strings_len = (uint32_t)sizeof(k_strings);
    tables = 0x20u + o.n + o.nrel * 4u + 2u * 8u;
    file_size = tables + strings_len;
    if ((uint64_t)tables + strings_len > 0x3FFFFFFFu) {
        snprintf(why, why_size, "the group's archive would be too large");
        goto done;
    }
    file = (uint8_t*)calloc(1, file_size);
    if (file == NULL) {
        snprintf(why, why_size, "out of memory");
        goto done;
    }
    put32(file, file_size);
    put32(file + 4, o.n);
    put32(file + 8, o.nrel);
    put32(file + 12, 2);
    put32(file + 16, 0);
    put32(file + 0x14, arc[0].version);
    memcpy(file + 0x20, o.d, o.n);
    for (i = 0; i < (int)o.nrel; i++) {
        put32(file + 0x20 + o.n + 4u * (uint32_t)i, o.rel[i]);
    }
    {
        uint8_t* pub = file + 0x20 + o.n + o.nrel * 4u;

        put32(pub, scene);
        put32(pub + 4, 0);
        put32(pub + 8, scene);
        put32(pub + 12, 11); /* "props_group" after "scene_data\0" */
    }
    memcpy(file + tables, k_strings, strings_len);
    *out = file;
    *out_size = file_size;
    file = NULL;
    ok = 1;

done:
    if (arc != NULL) {
        for (k = 0; k < n_assets; k++) {
            arc_close(&arc[k]);
        }
    }
    free(arc);
    free(base);
    free(anim_set);
    free(w);
    free(sets);
    free(o.d);
    free(o.rel);
    free(file);
    return ok;
}
