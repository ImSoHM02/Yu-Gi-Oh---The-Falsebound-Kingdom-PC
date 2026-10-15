/*
 * Model viewer and extractor: builds the neutral scene (nodes, primitives, materials, textures) from the converted HSD
 * descriptors of an archive. Pure data: it reads the host-layout structs the port's converter made (joints, DObjs, MObjs,
 * TObjs, PObjs) and the big-endian display lists and vertex arrays that stay in the archive's buffer.
 *
 * Display list: GX commands in 32-byte blocks (0 = padding). Each draw command (quads 0x80, triangles 0x90, strip 0x98, fan 0xA0)
 * carries a vertex count and the vertices in the GX stream order: matrix indices, position, normal, colours, texture
 * coordinates, each direct (inline) or an 8- or 16-bit index into the attribute's array (HSD_VtxDescList).
 */
#include "mv_scene.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <dolphin/gx/GXEnum.h>
#include <sysdolphin/baselib/displayfunc.h>
#include <sysdolphin/baselib/dobj.h>
#include <sysdolphin/baselib/mobj.h>
#include <sysdolphin/baselib/pobj.h>
#include <sysdolphin/baselib/tobj.h>

/* ---- growable arrays ---------------------------------------------------------------------------------------------- */

#define GROW(arr, n, cap, T)                                                     \
    do {                                                                         \
        if ((n) >= (cap)) {                                                      \
            (cap) = (cap) != 0 ? (cap) * 2 : 64;                                 \
            (arr) = (T*)realloc((arr), (size_t)(cap) * sizeof(T));               \
        }                                                                        \
    } while (0)

typedef struct Build {
    MvScene* sc;
    int node_cap, prim_cap, mat_cap, tex_cap;
    const HSD_MObjDesc** mat_key;
    int mat_texedge[4096];
    const HSD_ImageDesc** tex_key;
} Build;

/* ---- math ----------------------------------------------------------------------------------------------------------- */

static void mul44(const float* a, const float* b, float* r) /* column-major r = a * b */
{
    int i, j, k;
    float t[16];

    for (j = 0; j < 4; j++) {
        for (i = 0; i < 4; i++) {
            float s = 0;

            for (k = 0; k < 4; k++) {
                s += a[k * 4 + i] * b[j * 4 + k];
            }
            t[j * 4 + i] = s;
        }
    }
    memcpy(r, t, sizeof(t));
}

/* HSD_MtxSRT with no classic scaling: M = T * Rz * Ry * Rx * S, written column-major. */
static void local_matrix(const float s[3], const float e[3], const float t[3], float* m)
{
    float sx = sinf(e[0]), cx = cosf(e[0]), sy = sinf(e[1]), cy = cosf(e[1]), sz = sinf(e[2]), cz = cosf(e[2]);
    float r[3][3];
    int i, j;

    r[0][0] = cz * cy;
    r[1][0] = sz * cy;
    r[2][0] = -sy;
    r[0][1] = cz * sx * sy - cx * sz;
    r[1][1] = sz * sx * sy + cx * cz;
    r[2][1] = cy * sx;
    r[0][2] = cz * cx * sy + sx * sz;
    r[1][2] = sz * cx * sy - sx * cz;
    r[2][2] = cy * cx;
    memset(m, 0, 16 * sizeof(float));
    for (i = 0; i < 3; i++) {
        for (j = 0; j < 3; j++) {
            m[j * 4 + i] = r[i][j] * s[j];
        }
        m[12 + i] = t[i];
    }
    m[15] = 1.0f;
}

static void invert_affine(const float* m, float* r) /* column-major 4x4, affine */
{
    float a = m[0], b = m[4], c = m[8], d = m[1], e = m[5], f = m[9], g = m[2], h = m[6], i = m[10];
    float det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
    float id = fabsf(det) > 1e-20f ? 1.0f / det : 0.0f;
    float t[3] = { m[12], m[13], m[14] };

    r[0] = (e * i - f * h) * id;
    r[4] = (c * h - b * i) * id;
    r[8] = (b * f - c * e) * id;
    r[1] = (f * g - d * i) * id;
    r[5] = (a * i - c * g) * id;
    r[9] = (c * d - a * f) * id;
    r[2] = (d * h - e * g) * id;
    r[6] = (b * g - a * h) * id;
    r[10] = (a * e - b * d) * id;
    r[3] = r[7] = r[11] = 0.0f;
    r[12] = -(r[0] * t[0] + r[4] * t[1] + r[8] * t[2]);
    r[13] = -(r[1] * t[0] + r[5] * t[1] + r[9] * t[2]);
    r[14] = -(r[2] * t[0] + r[6] * t[1] + r[10] * t[2]);
    r[15] = 1.0f;
}

static void euler_to_quat(const float e[3], float q[4])
{
    float cx = cosf(e[0] * 0.5f), sx = sinf(e[0] * 0.5f);
    float cy = cosf(e[1] * 0.5f), sy = sinf(e[1] * 0.5f);
    float cz = cosf(e[2] * 0.5f), sz = sinf(e[2] * 0.5f);

    /* q = qz * qy * qx */
    q[3] = cz * cy * cx + sz * sy * sx;
    q[0] = cz * cy * sx - sz * sy * cx;
    q[1] = cz * sy * cx + sz * cy * sx;
    q[2] = sz * cy * cx - cz * sy * sx;
}

/* ---- big-endian reads --------------------------------------------------------------------------------------------- */

static uint32_t rd16(const uint8_t* p)
{
    return (uint32_t)p[0] << 8 | p[1];
}

static uint32_t rd32(const uint8_t* p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

/* ---- nodes -------------------------------------------------------------------------------------------------------- */

static void visit_joint(Build* b, const HSD_Joint* j, int parent, int set, int depth, int dup_root)
{
    MvScene* sc = b->sc;
    MvNode* n;
    int idx, inst;
    float e[3], local[16];
    const HSD_Joint* c;

    GROW(sc->nodes, sc->n_nodes, b->node_cap, MvNode);
    idx = sc->n_nodes++;
    n = &sc->nodes[idx];
    memset(n, 0, sizeof(*n));
    n->joint = j;
    n->parent = parent;
    n->model_set = set;
    n->flags = j->flags;
    n->hidden = (j->flags & JOBJ_HIDDEN) != 0;
    n->instance = (j->flags & JOBJ_INSTANCE) != 0;
    n->dup = depth > 0;
    n->dup_root = dup_root;
    e[0] = j->rotation.x;
    e[1] = j->rotation.y;
    e[2] = j->rotation.z;
    n->s[0] = j->scale.x;
    n->s[1] = j->scale.y;
    n->s[2] = j->scale.z;
    n->t[0] = j->position.x;
    n->t[1] = j->position.y;
    n->t[2] = j->position.z;
    if (dup_root) {
        /* the root of the tree an instance joint shows takes the instance's place: HSD draws it with
         * instance.mtx * inverse(root.mtx) * (the tree's own matrices) (jobj.c JObjMakeInstanceMtx), so its own local transform drops out */
        e[0] = e[1] = e[2] = 0.0f;
        n->s[0] = n->s[1] = n->s[2] = 1.0f;
        n->t[0] = n->t[1] = n->t[2] = 0.0f;
    }
    euler_to_quat(e, n->q);
    local_matrix(n->s, e, n->t, local);
    if (parent >= 0) {
        mul44(sc->nodes[parent].world, local, n->world);
    } else {
        memcpy(n->world, local, sizeof(local));
    }
    if (j->mtx != NULL) {
        int r, k;

        n->has_ibm = 1;
        for (r = 0; r < 3; r++) {
            for (k = 0; k < 4; k++) {
                n->ibm[r * 4 + k] = ((f32(*)[4])j->mtx)[r][k];
            }
        }
    }
    inst = (j->flags & JOBJ_INSTANCE) != 0;
    if (!inst) {
        for (c = j->child; c != NULL; c = c->next) {
            visit_joint(b, c, idx, set, depth, 0);
        }
    } else if (j->child != NULL && !(j->flags & JOBJ_HIDDEN) && depth < 8 && sc->n_nodes < 20000) {
        /* an instance joint shows another joint tree of the same archive: it gets a copy of it as its only child */
        visit_joint(b, j->child, idx, set, depth + 1, 1);
    }
}

static int node_of_joint(const MvScene* sc, const HSD_Joint* j)
{
    int i;

    for (i = 0; i < sc->n_nodes; i++) {
        if (sc->nodes[i].joint == j && !sc->nodes[i].dup) {
            return i;
        }
    }
    return -1;
}

/* ---- materials and textures --------------------------------------------------------------------------------------- */

static int texture_index(Build* b, const HSD_ImageDesc* img, const HSD_TlutDesc* tlut)
{
    MvScene* sc = b->sc;
    int i;

    if (img == NULL || img->image_ptr == NULL) {
        return -1;
    }
    for (i = 0; i < sc->n_texs; i++) {
        if (sc->texs[i].img == img) {
            return i;
        }
    }
    GROW(sc->texs, sc->n_texs, b->tex_cap, MvTexture);
    i = sc->n_texs++;
    memset(&sc->texs[i], 0, sizeof(MvTexture));
    sc->texs[i].img = img;
    sc->texs[i].tlut = tlut;
    sc->texs[i].w = img->width;
    sc->texs[i].h = img->height;
    sc->texs[i].fmt = (int)img->format;
    sc->texs[i].has_alpha = img->format == 2 || img->format == 3 || img->format == 5 || img->format == 6 || img->format == 14 ||
                            img->format == 8 || img->format == 9 || img->format == 10;
    return i;
}

static int material_index(Build* b, const HSD_MObjDesc* m, int texedge, int cull_back)
{
    MvScene* sc = b->sc;
    MvMaterial* mat;
    const HSD_TObjDesc* t;
    int i;

    for (i = 0; i < sc->n_mats; i++) {
        if (b->mat_key[i] == m && b->mat_texedge[i] == (texedge | (cull_back << 1))) {
            return i;
        }
    }
    GROW(sc->mats, sc->n_mats, b->mat_cap, MvMaterial);
    b->mat_key = (const HSD_MObjDesc**)realloc((void*)b->mat_key, (size_t)b->mat_cap * sizeof(*b->mat_key));
    i = sc->n_mats++;
    mat = &sc->mats[i];
    memset(mat, 0, sizeof(*mat));
    b->mat_key[i] = m;
    if (i < 4096) {
        b->mat_texedge[i] = texedge | (cull_back << 1);
    }
    mat->mobj = m;
    mat->tex = -1;
    mat->base[0] = mat->base[1] = mat->base[2] = mat->base[3] = 1.0f;
    mat->texedge = texedge;
    mat->double_sided = !cull_back;
    if (m == NULL) {
        return i;
    }
    mat->rendermode = m->rendermode;
    mat->blend = (m->rendermode & RENDER_XLU) != 0;
    {
        uint32_t diff = m->rendermode & RENDER_DIFFUSE_BITS;

        mat->vertex_color = diff == RENDER_DIFFUSE_VTX || diff == RENDER_DIFFUSE_BOTH;
        if (m->mat != NULL && diff != RENDER_DIFFUSE_VTX) {
            mat->base[0] = m->mat->diffuse.r / 255.0f;
            mat->base[1] = m->mat->diffuse.g / 255.0f;
            mat->base[2] = m->mat->diffuse.b / 255.0f;
        }
        if (m->mat != NULL) {
            mat->base[3] = m->mat->alpha;
        }
    }
    for (t = m->texdesc; t != NULL; t = t->next) {
        int coord = (int)(t->blend_flags & TEX_COORD_MASK);
        int colormap = (int)(t->blend_flags & TEX_COLORMAP_MASK);
        int tx = texture_index(b, t->imagedesc, t->tlutdesc);

        sc->n_tobjs++;
        if (mat->n_layers < MV_MAX_LAYERS) {
            int l = mat->n_layers++;

            mat->layer[l].tex = tx;
            mat->layer[l].coord = coord;
            mat->layer[l].colormap = colormap >> 16;
            mat->layer[l].lightmap = (int)(t->blend_flags & TEX_LIGHTMAP_MASK) >> 4;
            mat->layer[l].scale[0] = t->scale.x;
            mat->layer[l].scale[1] = t->scale.y;
            mat->layer[l].scale[2] = t->scale.z;
            mat->layer[l].trans[0] = t->translate.x;
            mat->layer[l].trans[1] = t->translate.y;
            mat->layer[l].trans[2] = t->translate.z;
        }
        if (mat->tex < 0 && tx >= 0 && coord == TEX_COORD_UV && colormap != TEX_COLORMAP_NONE) {
            mat->tex = tx;
            mat->wrap_s = (int)t->wrap_s;
            mat->wrap_t = (int)t->wrap_t;
        }
    }
    return i;
}

/* ---- display lists ------------------------------------------------------------------------------------------------- */

typedef struct EnvEnt {
    int node;
    float w;
} EnvEnt;

typedef struct Attr {
    int type;      /* GXAttrType: 0 none, 1 direct, 2 index8, 3 index16 */
    int cnt, comp, frac, stride;
    const uint8_t* arr;
    size_t extent;
} Attr;

#define ATTR_NBT GX_VA_NBT

static int comp_size(int comp)
{
    switch (comp) {
    case GX_U8:
    case GX_S8:
        return 1;
    case GX_U16:
    case GX_S16:
        return 2;
    default:
        return 4;
    }
}

static int clr_size(int comp)
{
    switch (comp) {
    case GX_RGB565:
    case GX_RGBA4:
        return 2;
    case GX_RGB8:
    case GX_RGBA6:
        return 3;
    default:
        return 4;
    }
}

/* Bytes one vertex takes in the display list for this attribute. */
static int stream_size(int attr, const Attr* a)
{
    int per_idx = a->type == GX_INDEX8 ? 1 : 2;

    if (a->type == 0) {
        return 0;
    }
    if (attr == GX_VA_NRM || attr == ATTR_NBT) {
        int nbt3 = attr == ATTR_NBT || a->cnt == GX_NRM_NBT3;

        if (a->type != GX_DIRECT) {
            return (a->cnt == GX_NRM_NBT3 ? 3 : 1) * per_idx;
        }
        return comp_size(a->comp) * ((a->cnt == GX_NRM_XYZ && !nbt3) ? 3 : 9);
    }
    if (a->type != GX_DIRECT) {
        return per_idx;
    }
    if (attr <= GX_VA_TEX7MTXIDX) {
        return 1;
    }
    if (attr == GX_VA_POS) {
        return comp_size(a->comp) * (a->cnt == GX_POS_XY ? 2 : 3);
    }
    if (attr == GX_VA_CLR0 || attr == GX_VA_CLR1) {
        return clr_size(a->comp);
    }
    return comp_size(a->comp) * (a->cnt == GX_TEX_S ? 1 : 2); /* TEXn */
}

static float read_comp(const uint8_t* p, int comp, int frac)
{
    float v;

    switch (comp) {
    case GX_U8:
        v = (float)p[0];
        break;
    case GX_S8:
        v = (float)(int8_t)p[0];
        break;
    case GX_U16:
        v = (float)rd16(p);
        break;
    case GX_S16:
        v = (float)(int16_t)rd16(p);
        break;
    default: {
        uint32_t u = rd32(p);
        float f;

        memcpy(&f, &u, 4);
        return f;
    }
    }
    return frac > 0 ? v / (float)(1 << frac) : v;
}

static void read_color(const uint8_t* p, int comp, uint8_t out[4])
{
    uint32_t v;

    out[3] = 255;
    switch (comp) {
    case GX_RGB565:
        v = rd16(p);
        out[0] = (uint8_t)(((v >> 11) & 31) * 255 / 31);
        out[1] = (uint8_t)(((v >> 5) & 63) * 255 / 63);
        out[2] = (uint8_t)((v & 31) * 255 / 31);
        break;
    case GX_RGB8:
    case GX_RGBX8:
        out[0] = p[0];
        out[1] = p[1];
        out[2] = p[2];
        break;
    case GX_RGBA4:
        v = rd16(p);
        out[0] = (uint8_t)(((v >> 12) & 15) * 17);
        out[1] = (uint8_t)(((v >> 8) & 15) * 17);
        out[2] = (uint8_t)(((v >> 4) & 15) * 17);
        out[3] = (uint8_t)((v & 15) * 17);
        break;
    case GX_RGBA6:
        v = (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
        out[0] = (uint8_t)(((v >> 18) & 63) * 255 / 63);
        out[1] = (uint8_t)(((v >> 12) & 63) * 255 / 63);
        out[2] = (uint8_t)(((v >> 6) & 63) * 255 / 63);
        out[3] = (uint8_t)((v & 63) * 255 / 63);
        break;
    default:
        out[0] = p[0];
        out[1] = p[1];
        out[2] = p[2];
        out[3] = p[3];
        break;
    }
}

/* Where the attribute's value for one vertex is: inline, or in its array at the vertex's index. NULL = past the array. */
static const uint8_t* attr_ptr(const Attr* a, const uint8_t* rec, int* bad)
{
    uint32_t idx;
    size_t off;

    if (a->type == GX_DIRECT) {
        return rec;
    }
    idx = a->type == GX_INDEX8 ? rec[0] : rd16(rec);
    off = (size_t)idx * (size_t)a->stride;
    if (a->arr == NULL || (a->extent != 0 && off + (size_t)a->stride > a->extent)) {
        (*bad)++;
        return NULL;
    }
    return a->arr + off;
}

typedef struct VertexSet {
    uint32_t n, cap;
    float* pos;
    float* nrm;
    float* uv;
    uint8_t* col;
    uint16_t* joints;
    float* weights;
    int* slot;          /* matrix slot of the vertex (PNMTXIDX / 3) */
    uint8_t* fix;       /* 1 = HSD skins this vertex with the joint's own matrix only (weight 1, no inverse bind): see rigid_fix */
    uint32_t* hash;     /* open addressing: vertex index + 1 */
    uint32_t hash_cap;
    uint8_t* keys;      /* the raw vertex records, rec_size bytes each */
} VertexSet;

static uint32_t fnv(const uint8_t* p, int n)
{
    uint32_t h = 2166136261u;
    int i;

    for (i = 0; i < n; i++) {
        h = (h ^ p[i]) * 16777619u;
    }
    return h;
}

static void vs_grow(VertexSet* v, int rec_size)
{
    v->cap = v->cap != 0 ? v->cap * 2 : 256;
    v->pos = (float*)realloc(v->pos, (size_t)v->cap * 3 * sizeof(float));
    v->nrm = (float*)realloc(v->nrm, (size_t)v->cap * 3 * sizeof(float));
    v->uv = (float*)realloc(v->uv, (size_t)v->cap * 2 * sizeof(float));
    v->col = (uint8_t*)realloc(v->col, (size_t)v->cap * 4);
    v->slot = (int*)realloc(v->slot, (size_t)v->cap * sizeof(int));
    v->fix = (uint8_t*)realloc(v->fix, (size_t)v->cap);
    v->keys = (uint8_t*)realloc(v->keys, (size_t)v->cap * (size_t)rec_size);
}

static void vs_rehash(VertexSet* v, int rec_size)
{
    uint32_t i;

    v->hash_cap = v->hash_cap != 0 ? v->hash_cap * 2 : 512;
    free(v->hash);
    v->hash = (uint32_t*)calloc(v->hash_cap, sizeof(uint32_t));
    for (i = 0; i < v->n; i++) {
        uint32_t h = fnv(v->keys + (size_t)i * (size_t)rec_size, rec_size) & (v->hash_cap - 1);

        while (v->hash[h] != 0) {
            h = (h + 1) & (v->hash_cap - 1);
        }
        v->hash[h] = i + 1;
    }
}

static void add_prim_to_scene(Build* b, MvPrim* p)
{
    MvScene* sc = b->sc;

    GROW(sc->prims, sc->n_prims, b->prim_cap, MvPrim);
    sc->prims[sc->n_prims++] = *p;
}

/* Triangle list of one display list, vertices deduplicated by their raw record. Fills a MvPrim, returns 1 when it has triangles. */
static int decode_pobj(Build* b, const HSD_PObjDesc* po, int node, int material, MvPrim* out)
{
    MvScene* sc = b->sc;
    Attr at[32];
    static const int order[] = { GX_VA_PNMTXIDX, GX_VA_TEX0MTXIDX, GX_VA_TEX1MTXIDX, GX_VA_TEX2MTXIDX, GX_VA_TEX3MTXIDX, GX_VA_TEX4MTXIDX,
                                 GX_VA_TEX5MTXIDX, GX_VA_TEX6MTXIDX, GX_VA_TEX7MTXIDX, GX_VA_POS, GX_VA_NRM, GX_VA_CLR0, GX_VA_CLR1,
                                 GX_VA_TEX0, GX_VA_TEX1, GX_VA_TEX2, GX_VA_TEX3, GX_VA_TEX4, GX_VA_TEX5, GX_VA_TEX6, GX_VA_TEX7 };
    int offs[32], rec_size = 0, i, k, env = ((po->flags & 0x3000) == POBJ_ENVELOPE);
    const HSD_VtxDescList* d;
    const uint8_t* dl = po->display;
    const uint8_t* end;
    VertexSet vs;
    uint32_t* tri = NULL;
    uint32_t n_tri = 0, tri_cap = 0;
    uint32_t* seq = NULL;
    uint32_t seq_cap = 0;
    int bad = 0;
    int nbt_attr = 0;
    HSD_EnvelopeDesc** env_lists = env ? (HSD_EnvelopeDesc**)po->u.envelope_p : NULL;
    int n_env = 0;

    float right[16];
    int have_right = 0;

    /* An envelope DObj on a joint that is not the skeleton root: HSD multiplies the skin matrix by right = inverse(skeleton) * joint
     * (displayfunc.c _HSD_mkEnvelopeModelNodeMtx). It is constant only while the joint keeps its place relative to the skeleton, so it is
     * baked at the rest pose (an animation that moves that joint relative to its skeleton is not reproduced). */
    if (env && !(sc->nodes[node].flags & JOBJ_SKELETON_ROOT)) {
        int x = node;

        while (x >= 0 && !(sc->nodes[x].flags & (JOBJ_SKELETON | JOBJ_SKELETON_ROOT))) {
            x = sc->nodes[x].parent;
        }
        if (x >= 0) {
            float xi[16], nm[16];

            if (x == node) {
                invert_affine(sc->nodes[node].ibm4, right);
            } else if (sc->nodes[x].flags & JOBJ_SKELETON_ROOT) {
                invert_affine(sc->nodes[x].world, xi);
                mul44(xi, sc->nodes[node].world, right);
            } else {
                mul44(sc->nodes[x].world, sc->nodes[x].ibm4, nm);
                invert_affine(nm, xi);
                mul44(xi, sc->nodes[node].world, right);
            }
            have_right = 1;
        }
    }
    memset(at, 0, sizeof(at));
    memset(&vs, 0, sizeof(vs));
    for (d = po->verts; d != NULL && d->attr != GX_VA_NULL; d++) {
        if ((int)d->attr >= 32) {
            continue;
        }
        at[d->attr].type = (int)d->attr_type;
        at[d->attr].cnt = (int)d->comp_cnt;
        at[d->attr].comp = (int)d->comp_type;
        at[d->attr].frac = d->frac;
        at[d->attr].stride = d->stride;
        at[d->attr].arr = (const uint8_t*)d->vertex;
        at[d->attr].extent = d->vertex != NULL ? dat_blob_extent(d->vertex) : 0;
    }
    if (at[ATTR_NBT].type != 0 && at[GX_VA_NRM].type == 0) {
        at[GX_VA_NRM] = at[ATTR_NBT];
        nbt_attr = 1;
    }
    for (k = 0; k < (int)(sizeof(order) / sizeof(order[0])); k++) {
        int a = order[k];

        offs[a] = rec_size;
        rec_size += stream_size(nbt_attr && a == GX_VA_NRM ? ATTR_NBT : a, &at[a]);
    }
    if (at[GX_VA_POS].type == 0 || rec_size == 0 || po->display == NULL) {
        return 0;
    }
    if (env_lists != NULL) {
        while (env_lists[n_env] != NULL) {
            n_env++;
        }
    }
    end = dl + ((size_t)po->n_display << 5);
    vs_grow(&vs, rec_size);
    vs.cap = 256;
    vs.joints = (uint16_t*)malloc((size_t)vs.cap * 4 * sizeof(uint16_t));
    vs.weights = (float*)malloc((size_t)vs.cap * 4 * sizeof(float));
    vs_rehash(&vs, rec_size);

    while (dl < end) {
        int op = *dl++;
        int cmd = op & 0xF8;
        uint32_t cnt;
        uint32_t v, nseq = 0;

        if (op == 0) {
            continue;
        }
        if (cmd < 0x80 || cmd > 0xB8) {
            break; /* not a draw command: HSD display lists hold nothing else */
        }
        if (dl + 2 > end) {
            break;
        }
        cnt = rd16(dl);
        dl += 2;
        if (dl + (size_t)cnt * (size_t)rec_size > end) {
            bad++;
            break;
        }
        if (seq_cap < cnt) {
            seq_cap = cnt + 64;
            seq = (uint32_t*)realloc(seq, (size_t)seq_cap * sizeof(uint32_t));
        }
        for (v = 0; v < cnt; v++, dl += rec_size) {
            uint32_t h = fnv(dl, rec_size) & (vs.hash_cap - 1);
            uint32_t found = 0;

            while (vs.hash[h] != 0) {
                uint32_t cand = vs.hash[h] - 1;

                if (memcmp(vs.keys + (size_t)cand * (size_t)rec_size, dl, (size_t)rec_size) == 0) {
                    found = cand + 1;
                    break;
                }
                h = (h + 1) & (vs.hash_cap - 1);
            }
            if (found == 0) {
                uint32_t id;
                const uint8_t* p;
                int jb = 0;

                if (vs.n == vs.cap) {
                    vs_grow(&vs, rec_size);
                    vs.joints = (uint16_t*)realloc(vs.joints, (size_t)vs.cap * 4 * sizeof(uint16_t));
                    vs.weights = (float*)realloc(vs.weights, (size_t)vs.cap * 4 * sizeof(float));
                }
                if (vs.n * 2 >= vs.hash_cap) {
                    vs_rehash(&vs, rec_size);
                    h = fnv(dl, rec_size) & (vs.hash_cap - 1);
                    while (vs.hash[h] != 0) {
                        h = (h + 1) & (vs.hash_cap - 1);
                    }
                }
                id = vs.n++;
                memcpy(vs.keys + (size_t)id * (size_t)rec_size, dl, (size_t)rec_size);
                vs.hash[h] = id + 1;
                /* decode */
                vs.pos[id * 3] = vs.pos[id * 3 + 1] = vs.pos[id * 3 + 2] = 0;
                p = attr_ptr(&at[GX_VA_POS], dl + offs[GX_VA_POS], &jb);
                if (p != NULL) {
                    int cs = comp_size(at[GX_VA_POS].comp), c;

                    for (c = 0; c < (at[GX_VA_POS].cnt == GX_POS_XY ? 2 : 3); c++) {
                        vs.pos[id * 3 + c] = read_comp(p + c * cs, at[GX_VA_POS].comp, at[GX_VA_POS].frac);
                    }
                }
                vs.nrm[id * 3] = 0;
                vs.nrm[id * 3 + 1] = 1;
                vs.nrm[id * 3 + 2] = 0;
                if (at[GX_VA_NRM].type != 0) {
                    p = attr_ptr(&at[GX_VA_NRM], dl + offs[GX_VA_NRM], &jb);
                    if (p != NULL) {
                        int cs = comp_size(at[GX_VA_NRM].comp), c;

                        for (c = 0; c < 3; c++) {
                            vs.nrm[id * 3 + c] = read_comp(p + c * cs, at[GX_VA_NRM].comp, at[GX_VA_NRM].frac);
                        }
                    }
                }
                vs.uv[id * 2] = vs.uv[id * 2 + 1] = 0;
                if (at[GX_VA_TEX0].type != 0) {
                    p = attr_ptr(&at[GX_VA_TEX0], dl + offs[GX_VA_TEX0], &jb);
                    if (p != NULL) {
                        int cs = comp_size(at[GX_VA_TEX0].comp), c;

                        for (c = 0; c < (at[GX_VA_TEX0].cnt == GX_TEX_S ? 1 : 2); c++) {
                            vs.uv[id * 2 + c] = read_comp(p + c * cs, at[GX_VA_TEX0].comp, at[GX_VA_TEX0].frac);
                        }
                    }
                }
                vs.col[id * 4] = vs.col[id * 4 + 1] = vs.col[id * 4 + 2] = vs.col[id * 4 + 3] = 255;
                if (at[GX_VA_CLR0].type != 0) {
                    p = attr_ptr(&at[GX_VA_CLR0], dl + offs[GX_VA_CLR0], &jb);
                    if (p != NULL) {
                        read_color(p, at[GX_VA_CLR0].comp, vs.col + id * 4);
                    }
                }
                vs.slot[id] = 0;
                vs.fix[id] = 0;
                if (at[GX_VA_PNMTXIDX].type == GX_DIRECT) {
                    vs.slot[id] = dl[offs[GX_VA_PNMTXIDX]] / 3;
                }
                bad += jb;
                /* envelope weights */
                {
                    uint16_t* jt = vs.joints + (size_t)id * 4;
                    float* wt = vs.weights + (size_t)id * 4;
                    int s = vs.slot[id], c;
                    HSD_EnvelopeDesc* e;

                    memset(jt, 0, 4 * sizeof(uint16_t));
                    wt[0] = wt[1] = wt[2] = wt[3] = 0;
                    if (env_lists != NULL && s < n_env) {
                        float tot = 0;
                        int cnt_e = 0, kk;
                        EnvEnt list[16];

                        e = env_lists[s];
                        vs.fix[id] = e[0].joint != NULL && e[0].weight >= 1.0f - 1.1920929e-7f && (sc->nodes[node].flags & JOBJ_SKELETON_ROOT);
                        for (c = 0; e[c].joint != NULL && cnt_e < 16; c++) {
                            list[cnt_e].node = node_of_joint(sc, e[c].joint);
                            list[cnt_e].w = e[c].weight;
                            cnt_e++;
                        }
                        /* the four heaviest */
                        for (c = 0; c < 4 && c < cnt_e; c++) {
                            int best = c;

                            for (kk = c + 1; kk < cnt_e; kk++) {
                                if (list[kk].w > list[best].w) {
                                    best = kk;
                                }
                            }
                            if (best != c) {
                                EnvEnt tmp = list[c];

                                list[c] = list[best];
                                list[best] = tmp;
                            }
                            jt[c] = (uint16_t)(list[c].node >= 0 ? list[c].node : 0);
                            wt[c] = list[c].node >= 0 ? list[c].w : 0.0f;
                            tot += wt[c];
                        }
                        if (cnt_e > 4) {
                            sc->dropped_weights++;
                        }
                        if (tot > 0) {
                            for (c = 0; c < 4; c++) {
                                wt[c] /= tot;
                            }
                        } else {
                            wt[0] = 1.0f;
                        }
                    }
                }
                found = id + 1;
            }
            seq[nseq++] = found - 1;
        }
        /* assemble triangles of this command */
        {
            uint32_t need = n_tri + (cnt > 2 ? cnt * 3 : 0);

            if (need > tri_cap) {
                tri_cap = need * 2 + 64;
                tri = (uint32_t*)realloc(tri, (size_t)tri_cap * sizeof(uint32_t) * 3);
            }
        }
        switch (cmd) {
        case 0x80: /* quads */
            for (v = 0; v + 3 < nseq; v += 4) {
                tri[n_tri * 3] = seq[v]; tri[n_tri * 3 + 1] = seq[v + 1]; tri[n_tri * 3 + 2] = seq[v + 2]; n_tri++;
                tri[n_tri * 3] = seq[v]; tri[n_tri * 3 + 1] = seq[v + 2]; tri[n_tri * 3 + 2] = seq[v + 3]; n_tri++;
            }
            break;
        case 0x90: /* triangles */
            for (v = 0; v + 2 < nseq; v += 3) {
                tri[n_tri * 3] = seq[v]; tri[n_tri * 3 + 1] = seq[v + 1]; tri[n_tri * 3 + 2] = seq[v + 2]; n_tri++;
            }
            break;
        case 0x98: /* strip */
            for (v = 0; v + 2 < nseq; v++) {
                if (v & 1) {
                    tri[n_tri * 3] = seq[v + 1]; tri[n_tri * 3 + 1] = seq[v]; tri[n_tri * 3 + 2] = seq[v + 2];
                } else {
                    tri[n_tri * 3] = seq[v]; tri[n_tri * 3 + 1] = seq[v + 1]; tri[n_tri * 3 + 2] = seq[v + 2];
                }
                n_tri++;
            }
            break;
        case 0xA0: /* fan */
            for (v = 1; v + 1 < nseq; v++) {
                tri[n_tri * 3] = seq[0]; tri[n_tri * 3 + 1] = seq[v]; tri[n_tri * 3 + 2] = seq[v + 1]; n_tri++;
            }
            break;
        default: /* lines and points are not geometry for a model viewer */
            break;
        }
    }
    free(seq);
    (void)i;
    /* HSD skins a vertex whose first envelope has weight 1 with the joint's own matrix (no inverse bind matrix) when the DObj sits on
     * the skeleton root (pobj.c SetupEnvelopeModelMtx); glTF skins every vertex with jointWorld * inverseBind. Such vertices are moved
     * into the space the inverse bind matrix expects: p' = inverse(IBM) * p. */
    if (have_right) {
        uint32_t v;

        for (v = 0; v < vs.n; v++) {
            float* p = vs.pos + (size_t)v * 3;
            float* nr = vs.nrm + (size_t)v * 3;
            float x = p[0], y = p[1], z = p[2], nx = nr[0], ny = nr[1], nz = nr[2];

            p[0] = right[0] * x + right[4] * y + right[8] * z + right[12];
            p[1] = right[1] * x + right[5] * y + right[9] * z + right[13];
            p[2] = right[2] * x + right[6] * y + right[10] * z + right[14];
            nr[0] = right[0] * nx + right[4] * ny + right[8] * nz;
            nr[1] = right[1] * nx + right[5] * ny + right[9] * nz;
            nr[2] = right[2] * nx + right[6] * ny + right[10] * nz;
        }
    }
    if (env_lists != NULL) {
        uint32_t v;

        for (v = 0; v < vs.n; v++) {
            if (vs.fix[v] && vs.weights[(size_t)v * 4] > 0.0f) {
                const MvNode* jn = &sc->nodes[vs.joints[(size_t)v * 4]];
                float inv[16], *p = vs.pos + (size_t)v * 3, *nr = vs.nrm + (size_t)v * 3;
                float x = p[0], y = p[1], z = p[2], nx = nr[0], ny = nr[1], nz = nr[2];

                invert_affine(jn->ibm4, inv); /* inverse(IBM) */
                p[0] = inv[0] * x + inv[4] * y + inv[8] * z + inv[12];
                p[1] = inv[1] * x + inv[5] * y + inv[9] * z + inv[13];
                p[2] = inv[2] * x + inv[6] * y + inv[10] * z + inv[14];
                nr[0] = inv[0] * nx + inv[4] * ny + inv[8] * nz;
                nr[1] = inv[1] * nx + inv[5] * ny + inv[9] * nz;
                nr[2] = inv[2] * nx + inv[6] * ny + inv[10] * nz;
            }
        }
    }
    if (n_tri == 0 || vs.n == 0) {
        free(tri);
        free(vs.pos); free(vs.nrm); free(vs.uv); free(vs.col); free(vs.slot); free(vs.fix); free(vs.keys); free(vs.hash); free(vs.joints); free(vs.weights);
        return 0;
    }
    memset(out, 0, sizeof(*out));
    out->node = node;
    out->material = material;
    out->skinned = env && n_env > 0;
    out->nv = vs.n;
    out->ni = n_tri * 3;
    out->pos = vs.pos;
    out->nrm = at[GX_VA_NRM].type != 0 ? vs.nrm : NULL;
    out->uv = at[GX_VA_TEX0].type != 0 ? vs.uv : NULL;
    out->col = at[GX_VA_CLR0].type != 0 ? vs.col : NULL;
    out->joints = out->skinned ? vs.joints : NULL;
    out->weights = out->skinned ? vs.weights : NULL;
    out->idx = tri;
    out->bad_vertices = bad;
    if (out->nrm == NULL) {
        free(vs.nrm);
    }
    if (out->uv == NULL) {
        free(vs.uv);
    }
    if (out->col == NULL) {
        free(vs.col);
    }
    if (!out->skinned) {
        free(vs.joints);
        free(vs.weights);
    }
    free(vs.slot);
    free(vs.fix);
    free(vs.keys);
    free(vs.hash);
    return 1;
}

/* ---- the walk -------------------------------------------------------------------------------------------------------- */

static void grow_bounds(MvScene* sc, const float* p, const float* world)
{
    float w[3];
    int i;

    if (world != NULL) {
        for (i = 0; i < 3; i++) {
            w[i] = world[i] * p[0] + world[4 + i] * p[1] + world[8 + i] * p[2] + world[12 + i];
        }
        p = w;
    }
    for (i = 0; i < 3; i++) {
        if (p[i] < sc->bmin[i]) {
            sc->bmin[i] = p[i];
        }
        if (p[i] > sc->bmax[i]) {
            sc->bmax[i] = p[i];
        }
    }
}

static void walk_dobjs(Build* b)
{
    MvScene* sc = b->sc;
    int ni;

    for (ni = 0; ni < sc->n_nodes; ni++) {
        const MvNode* n = &sc->nodes[ni];
        const HSD_DObjDesc* d;
        int di = 0;

        if (n->flags & (JOBJ_PTCL | JOBJ_SPLINE)) {
            continue;
        }
        if (n->instance) {
            continue;
        }
        for (d = n->joint->u.dobjdesc; d != NULL; d = d->next, di++) {
            const HSD_PObjDesc* po;
            int pi = 0;

            sc->n_dobjs++;
            if (d->mobjdesc != NULL) {
                sc->n_mobjs++;
            }
            for (po = d->pobjdesc; po != NULL; po = po->next, pi++) {
                MvPrim p;
                int mat, type = po->flags & 0x3000;
                uint32_t v;

                sc->n_pobjs++;
                if (type == POBJ_ENVELOPE) {
                    sc->n_envelope_pobjs++;
                } else if (type == POBJ_SHAPEANIM) {
                    sc->n_shape_pobjs++;
                }
                if (n->hidden) {
                    sc->n_hidden_pobjs++;
                    continue;
                }
                mat = material_index(b, d->mobjdesc, (n->flags & JOBJ_TEXEDGE) != 0, (po->flags & POBJ_CULLBACK) != 0);
                if (!decode_pobj(b, po, ni, mat, &p)) {
                    sc->n_unsupported++;
                    continue;
                }
                p.dobj_index = di;
                p.pobj_index = pi;
                if (p.skinned && !(n->flags & JOBJ_SKELETON_ROOT)) {
                    sc->right_matrix_prims++;
                }
                for (v = 0; v < p.nv; v++) {
                    if (p.skinned) {
                        float acc[3] = { 0, 0, 0 }, wsum = 0;
                        int k;

                        for (k = 0; k < 4; k++) {
                            float w = p.weights[v * 4 + k];
                            float sm[16], q[3];
                            const float* pp = p.pos + v * 3;
                            int ax;

                            if (w <= 0.0f) {
                                continue;
                            }
                            mul44(sc->nodes[p.joints[v * 4 + k]].world, sc->nodes[p.joints[v * 4 + k]].ibm4, sm);
                            for (ax = 0; ax < 3; ax++) {
                                q[ax] = sm[ax] * pp[0] + sm[4 + ax] * pp[1] + sm[8 + ax] * pp[2] + sm[12 + ax];
                                acc[ax] += w * q[ax];
                            }
                            wsum += w;
                        }
                        grow_bounds(sc, wsum > 0 ? acc : p.pos + v * 3, NULL);
                    } else {
                        grow_bounds(sc, p.pos + v * 3, n->world);
                    }
                }
                add_prim_to_scene(b, &p);
            }
        }
    }
}


/* ---- rest pose from the game's own joint tree ------------------------------------------------------------------------- */

/* The descriptor's translation, Euler angles and scale are not the whole story: joints with the classical-scale flag compensate their
 * parent's scale, and the IK joints and effectors (JOBJ_JOINT1/JOINT2/JOINT, with an RObj) get their matrices from the constraint solver.
 * HSD's own matrices at the rest pose are exact, so with a runtime tree the nodes are decomposed from those. */
static void mtx34_to_44(const f32 m[3][4], float* r)
{
    int i, j;

    for (j = 0; j < 4; j++) {
        for (i = 0; i < 3; i++) {
            r[j * 4 + i] = m[i][j];
        }
        r[j * 4 + 3] = j == 3 ? 1.0f : 0.0f;
    }
}

static void decompose(const float* m, float* t, float* q, float* sc3)
{
    float c0[3] = { m[0], m[1], m[2] }, c1[3] = { m[4], m[5], m[6] }, c2[3] = { m[8], m[9], m[10] };
    float sx = sqrtf(c0[0] * c0[0] + c0[1] * c0[1] + c0[2] * c0[2]);
    float sy = sqrtf(c1[0] * c1[0] + c1[1] * c1[1] + c1[2] * c1[2]);
    float sz = sqrtf(c2[0] * c2[0] + c2[1] * c2[1] + c2[2] * c2[2]);
    float cx = c0[1] * c1[2] - c0[2] * c1[1], cy = c0[2] * c1[0] - c0[0] * c1[2], cz = c0[0] * c1[1] - c0[1] * c1[0];
    float r[3][3], tr;

    if (cx * c2[0] + cy * c2[1] + cz * c2[2] < 0.0f) {
        sx = -sx;
    }
    t[0] = m[12];
    t[1] = m[13];
    t[2] = m[14];
    sc3[0] = sx;
    sc3[1] = sy;
    sc3[2] = sz;
    if (fabsf(sx) < 1e-12f) sx = 1e-12f;
    if (fabsf(sy) < 1e-12f) sy = 1e-12f;
    if (fabsf(sz) < 1e-12f) sz = 1e-12f;
    r[0][0] = c0[0] / sx; r[1][0] = c0[1] / sx; r[2][0] = c0[2] / sx;
    r[0][1] = c1[0] / sy; r[1][1] = c1[1] / sy; r[2][1] = c1[2] / sy;
    r[0][2] = c2[0] / sz; r[1][2] = c2[1] / sz; r[2][2] = c2[2] / sz;
    tr = r[0][0] + r[1][1] + r[2][2];
    if (tr > 0.0f) {
        float k = sqrtf(tr + 1.0f) * 2.0f;

        q[3] = 0.25f * k;
        q[0] = (r[2][1] - r[1][2]) / k;
        q[1] = (r[0][2] - r[2][0]) / k;
        q[2] = (r[1][0] - r[0][1]) / k;
    } else if (r[0][0] > r[1][1] && r[0][0] > r[2][2]) {
        float k = sqrtf(1.0f + r[0][0] - r[1][1] - r[2][2]) * 2.0f;

        q[3] = (r[2][1] - r[1][2]) / k;
        q[0] = 0.25f * k;
        q[1] = (r[0][1] + r[1][0]) / k;
        q[2] = (r[0][2] + r[2][0]) / k;
    } else if (r[1][1] > r[2][2]) {
        float k = sqrtf(1.0f + r[1][1] - r[0][0] - r[2][2]) * 2.0f;

        q[3] = (r[0][2] - r[2][0]) / k;
        q[0] = (r[0][1] + r[1][0]) / k;
        q[1] = 0.25f * k;
        q[2] = (r[1][2] + r[2][1]) / k;
    } else {
        float k = sqrtf(1.0f + r[2][2] - r[0][0] - r[1][1]) * 2.0f;

        q[3] = (r[1][0] - r[0][1]) / k;
        q[0] = (r[0][2] + r[2][0]) / k;
        q[1] = (r[1][2] + r[2][1]) / k;
        q[2] = 0.25f * k;
    }
}

typedef struct RtCtx {
    const MvScene* sc;
    float* world; /* n_nodes * 16, written */
    float* trs;   /* n_nodes * 10 (translation 3, quaternion 4, scale 3), written */
} RtCtx;

static void rt_walk(RtCtx* c, const HSD_JObj* j, int* idx, int parent, int dup_root)
{
    for (; j != NULL; j = dup_root ? NULL : j->next) {
        int i = (*idx)++;
        const MvNode* n;
        float local[16], pw[16], pinv[16], w[16];

        if (i >= c->sc->n_nodes) {
            return;
        }
        n = &c->sc->nodes[i];
        if (parent >= 0) {
            memcpy(pw, c->world + (size_t)parent * 16, sizeof(pw));
        } else {
            memset(pw, 0, sizeof(pw));
            pw[0] = pw[5] = pw[10] = pw[15] = 1.0f;
        }
        if (dup_root) {
            memset(local, 0, sizeof(local));
            local[0] = local[5] = local[10] = local[15] = 1.0f;
        } else if (n->dup) {
            float a[16], b[16], ainv[16];

            HSD_JObjSetupMatrix((HSD_JObj*)j);
            HSD_JObjSetupMatrix(j->parent);
            mtx34_to_44(j->parent->mtx, a);
            mtx34_to_44(j->mtx, b);
            invert_affine(a, ainv);
            mul44(ainv, b, local);
        } else {
            HSD_JObjSetupMatrix((HSD_JObj*)j);
            mtx34_to_44(j->mtx, w);
            invert_affine(pw, pinv);
            mul44(pinv, w, local);
        }
        mul44(pw, local, c->world + (size_t)i * 16);
        decompose(local, c->trs + (size_t)i * 10, c->trs + (size_t)i * 10 + 3, c->trs + (size_t)i * 10 + 7);
        if (j->flags & JOBJ_INSTANCE) {
            if (*idx < c->sc->n_nodes && c->sc->nodes[*idx].dup_root && c->sc->nodes[*idx].parent == i) {
                rt_walk(c, j->child, idx, i, 1);
            }
        } else {
            rt_walk(c, j->child, idx, i, 0);
        }
    }
}

void mv_scene_pose(const MvScene* sc, const HSD_JObj* first, float* trs_out, float* world_out)
{
    RtCtx c;
    int idx = 0;

    c.sc = sc;
    c.world = world_out;
    c.trs = trs_out;
    rt_walk(&c, first, &idx, -1, 0);
}

MvScene* mv_scene_build(const SceneData* sd, const HSD_JObj* runtime_first)
{
    Build b;
    MvScene* sc = (MvScene*)calloc(1, sizeof(*sc));
    int i;

    memset(&b, 0, sizeof(b));
    b.sc = sc;
    sc->bmin[0] = sc->bmin[1] = sc->bmin[2] = 1e30f;
    sc->bmax[0] = sc->bmax[1] = sc->bmax[2] = -1e30f;
    if (sd != NULL && sd->models != NULL) {
        for (i = 0; sd->models[i] != NULL; i++) {
            const HSD_Joint* j;

            sc->set_first_node = (int*)realloc(sc->set_first_node, (size_t)(i + 1) * sizeof(int));
            sc->set_first_node[i] = sc->n_nodes;
            for (j = sd->models[i]->joint; j != NULL; j = j->next) {
                visit_joint(&b, j, -1, i, 0, 0);
            }
            sc->n_sets = i + 1;
        }
    }
    if (runtime_first != NULL && sc->n_nodes > 0) {
        float* world = (float*)malloc((size_t)sc->n_nodes * 16 * sizeof(float));
        float* trs = (float*)malloc((size_t)sc->n_nodes * 10 * sizeof(float));

        mv_scene_pose(sc, runtime_first, trs, world);
        for (i = 0; i < sc->n_nodes; i++) {
            MvNode* n = &sc->nodes[i];
            float worst = 0;
            int k;

            for (k = 0; k < 16; k++) {
                float e = fabsf(n->world[k] - world[(size_t)i * 16 + (size_t)k]);

                if (e > worst) {
                    worst = e;
                }
            }
            if (!n->dup && worst > 1e-3f) {
                sc->n_rest_differs++;
            }
            memcpy(n->world, world + (size_t)i * 16, sizeof(n->world));
            memcpy(n->t, trs + (size_t)i * 10, 3 * sizeof(float));
            memcpy(n->q, trs + (size_t)i * 10 + 3, 4 * sizeof(float));
            memcpy(n->s, trs + (size_t)i * 10 + 7, 3 * sizeof(float));
        }
        free(world);
        free(trs);
    }
    for (i = 0; i < sc->n_nodes; i++) {
        MvNode* n = &sc->nodes[i];
        int r, c;

        if (n->has_ibm) {
            for (c = 0; c < 4; c++) {
                for (r = 0; r < 3; r++) {
                    n->ibm4[c * 4 + r] = n->ibm[r * 4 + c];
                }
                n->ibm4[c * 4 + 3] = c == 3 ? 1.0f : 0.0f;
            }
        } else {
            invert_affine(n->world, n->ibm4);
        }
    }
    walk_dobjs(&b);
    free((void*)b.mat_key);
    if (sc->bmin[0] > sc->bmax[0]) {
        memset(sc->bmin, 0, sizeof(sc->bmin));
        memset(sc->bmax, 0, sizeof(sc->bmax));
    }
    return sc;
}

void mv_scene_free(MvScene* sc)
{
    int i;

    if (sc == NULL) {
        return;
    }
    for (i = 0; i < sc->n_prims; i++) {
        free(sc->prims[i].pos);
        free(sc->prims[i].nrm);
        free(sc->prims[i].uv);
        free(sc->prims[i].col);
        free(sc->prims[i].joints);
        free(sc->prims[i].weights);
        free(sc->prims[i].idx);
    }
    free(sc->nodes);
    free(sc->prims);
    free(sc->mats);
    free(sc->texs);
    free(sc->set_first_node);
    free(sc);
}

int mv_scene_texture(const MvScene* sc, int i, MvImage* out)
{
    const MvTexture* t;
    const uint8_t* pal = NULL;
    int n_pal = 0, pal_fmt = 0;

    if (i < 0 || i >= sc->n_texs) {
        return 0;
    }
    t = &sc->texs[i];
    if (t->tlut != NULL && t->tlut->lut != NULL) {
        pal = (const uint8_t*)t->tlut->lut;
        n_pal = t->tlut->n_entries;
        pal_fmt = (int)t->tlut->fmt;
    }
    return mv_gx_decode((const uint8_t*)t->img->image_ptr, (size_t)1 << 26, t->w, t->h, t->fmt, pal, n_pal, pal_fmt, out);
}
