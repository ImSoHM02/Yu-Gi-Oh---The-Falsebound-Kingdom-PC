/*
 * Round trip of model archives through the archive writer (mv_hsdarc.c): read, write back in the original layout and compare
 * byte for byte; write again with every block moved (reversed order), check every relocation of that image against the graph,
 * load it through the port's converter and compare the decoded model (joints, meshes, materials, textures) with the original's.
 * See port/docs/model-import.md "Round trip".
 */
#include "mv_import.h"
#include "mv_arcwalk.h"
#include "mv_hsdarc.h"
#include "mv_model_priv.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t be32(const uint8_t* p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static int same_floats(const float* a, const float* b, size_t n)
{
    return (a == NULL) == (b == NULL) && (a == NULL || memcmp(a, b, n * sizeof(float)) == 0);
}

/* Compares two decoded models: 1 when every node, primitive, material and texture is the same. */
int mv_scene_equal(const MvModel* x, const MvModel* y, char* why, int why_size)
{
    const MvScene* a = x->sc;
    const MvScene* b = y->sc;
    int i;

    if (a->n_nodes != b->n_nodes || a->n_prims != b->n_prims || a->n_mats != b->n_mats || a->n_texs != b->n_texs || a->n_dobjs != b->n_dobjs ||
        a->n_pobjs != b->n_pobjs) {
        snprintf(why, (size_t)why_size, "counts differ (nodes %d/%d, prims %d/%d, mats %d/%d, texs %d/%d)", a->n_nodes, b->n_nodes, a->n_prims, b->n_prims,
                 a->n_mats, b->n_mats, a->n_texs, b->n_texs);
        return 0;
    }
    for (i = 0; i < a->n_nodes; i++) {
        const MvNode* p = &a->nodes[i];
        const MvNode* q = &b->nodes[i];

        if (p->parent != q->parent || p->flags != q->flags || memcmp(p->world, q->world, sizeof(p->world)) != 0 ||
            memcmp(p->ibm4, q->ibm4, sizeof(p->ibm4)) != 0) {
            snprintf(why, (size_t)why_size, "node %d differs", i);
            return 0;
        }
    }
    for (i = 0; i < a->n_prims; i++) {
        const MvPrim* p = &a->prims[i];
        const MvPrim* q = &b->prims[i];

        if (p->nv != q->nv || p->ni != q->ni || p->node != q->node || p->material != q->material || p->skinned != q->skinned ||
            !same_floats(p->pos, q->pos, (size_t)p->nv * 3) || !same_floats(p->nrm, q->nrm, (size_t)p->nv * 3) ||
            !same_floats(p->uv, q->uv, (size_t)p->nv * 2) || memcmp(p->idx, q->idx, (size_t)p->ni * 4) != 0 ||
            (p->col != NULL && memcmp(p->col, q->col, (size_t)p->nv * 4) != 0) ||
            (p->skinned && (memcmp(p->joints, q->joints, (size_t)p->nv * 8) != 0 || !same_floats(p->weights, q->weights, (size_t)p->nv * 4)))) {
            snprintf(why, (size_t)why_size, "primitive %d differs", i);
            return 0;
        }
    }
    for (i = 0; i < a->n_mats; i++) {
        const MvMaterial* p = &a->mats[i];
        const MvMaterial* q = &b->mats[i];

        if (memcmp(p->base, q->base, sizeof(p->base)) != 0 || p->tex != q->tex || p->rendermode != q->rendermode || p->n_layers != q->n_layers) {
            snprintf(why, (size_t)why_size, "material %d differs", i);
            return 0;
        }
    }
    for (i = 0; i < a->n_texs; i++) {
        MvImage u, v;
        int same;

        memset(&u, 0, sizeof(u));
        memset(&v, 0, sizeof(v));
        mv_scene_texture(a, i, &u);
        mv_scene_texture(b, i, &v);
        same = u.w == v.w && u.h == v.h && (u.rgba == NULL) == (v.rgba == NULL) && (u.rgba == NULL || memcmp(u.rgba, v.rgba, (size_t)u.w * u.h * 4) == 0);
        mv_image_free(&u);
        mv_image_free(&v);
        if (!same) {
            snprintf(why, (size_t)why_size, "texture %d differs", i);
            return 0;
        }
    }
    {
        int la[MV_MAX_SETS], lb[MV_MAX_SETS];

        mv_model_anim_lengths(x, la);
        mv_model_anim_lengths(y, lb);
        if (memcmp(la, lb, sizeof(la)) != 0) {
            snprintf(why, (size_t)why_size, "animation lengths differ");
            return 0;
        }
    }
    return 1;
}

int mv_roundtrip_entry(MvDisc* disc, const MvEntry* e, MvRoundtrip* r)
{
    uint8_t* raw = (uint8_t*)calloc(1, (size_t)e->size + 64);
    int64_t got;
    uint32_t fsize, i;
    HaArc* arc;
    uint8_t* img;
    size_t n;

    memset(r, 0, sizeof(*r));
    got = mv_disc_read(disc, e->path, e->offset, raw, e->size);
    if (got < 0x20) {
        snprintf(r->msg, sizeof(r->msg), "cannot read");
        free(raw);
        return 0;
    }
    fsize = be32(raw);
    r->file_size = fsize;
    if (fsize > (uint64_t)got) {
        snprintf(r->msg, sizeof(r->msg), "header size %u past the record", (unsigned)fsize);
        free(raw);
        return 0;
    }
    r->tail_zero = 1;
    for (i = fsize; i < (uint32_t)got; i++) {
        if (raw[i] != 0) {
            r->tail_zero = 0;
            break;
        }
    }
    arc = ha_parse(raw, fsize, r->msg, sizeof(r->msg));
    if (arc == NULL) {
        free(raw);
        return 0;
    }
    r->blocks = arc->nb;
    {
        AwModel wm;
        char e3[200];

        if (aw_walk(arc, &wm, e3, sizeof(e3))) { /* glues display lists and texels that a pointer into them splits */
            aw_free(&wm);
        }
    }
    {
        int k;

        for (k = 0; k < arc->nb; k++) {
            r->pointers += arc->b[k].n_ptr;
        }
    }
    /* 1. the original layout: byte for byte */
    img = ha_write(arc, HA_LAYOUT_ORIGINAL, &n);
    r->identical = n == fsize && memcmp(img, raw, n) == 0;
    if (!r->identical) {
        size_t k, lim = n < fsize ? n : fsize;

        for (k = 0; k < lim && img[k] == raw[k]; k++) {
        }
        r->first_diff = (uint32_t)k;
        r->written_size = (uint32_t)n;
    }
    free(img);
    /* 2. every block moved: relocations checked against the graph, then the decoded model compared */
    img = ha_write(arc, HA_LAYOUT_REVERSED, &n);
    r->moved_relocs_ok = ha_check_written(arc, img, n, r->msg, sizeof(r->msg));
    if (r->moved_relocs_ok) {
        char e1[200] = "", e2[200] = "";
        MvModel* a = mv_model_load_bytes(e, raw, fsize, e1, sizeof(e1));
        MvModel* b = mv_model_load_bytes(e, img, n, e2, sizeof(e2));

        if (a == NULL || b == NULL) {
            snprintf(r->msg, sizeof(r->msg), "load failed: original '%s', moved '%s'", e1, e2);
        } else {
            r->moved_equivalent = mv_scene_equal(a, b, r->msg, sizeof(r->msg));
        }
        mv_model_free(a);
        mv_model_free(b);
    }
    free(img);
    ha_free(arc);
    free(raw);
    return 1;
}
