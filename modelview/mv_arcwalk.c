/* Model import: walking the model structures of a raw archive graph. See mv_arcwalk.h. */
#include "mv_arcwalk.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define F_HIDDEN (1u << 4)
#define F_PTCL (1u << 5)
#define F_INSTANCE (1u << 12)
#define F_SPLINE (1u << 14)
#define F_TEXEDGE (1u << 20)
#define POBJ_CULLBACK_F 0x8000

int aw_null(AwRef r)
{
    return r.b < 0;
}

static const HaArc* g_arc; /* the archive aw_add normalises against (set by aw_walk) */

AwRef aw_add(AwRef r, uint32_t off)
{
    r.o += off;
    /* an array that a pointer into its middle split continues in the next block of the original layout */
    if (g_arc != NULL && r.b >= 0) {
        while (r.b + 1 < g_arc->nb && r.o >= g_arc->b[r.b].size && g_arc->b[r.b].orig_off != UINT32_MAX &&
               g_arc->b[r.b + 1].orig_off == g_arc->b[r.b].orig_off + g_arc->b[r.b].size && !g_arc->b[r.b + 1].dead) {
            r.o -= g_arc->b[r.b].size;
            r.b++;
        }
    }
    return r;
}

AwRef aw_ptr(const HaArc* a, AwRef at)
{
    AwRef r = { -1, 0 };

    if (at.b >= 0) {
        ha_get_ptr(a, at.b, at.o, &r.b, &r.o);
    }
    return r;
}

uint32_t aw_u32(const HaArc* a, AwRef at)
{
    return at.b >= 0 ? ha_u32(a, at.b, at.o) : 0;
}

uint32_t aw_tex_size(int w, int h, int fmt, int levels)
{
    uint32_t total = 0;
    int l;

    for (l = 0; l < levels; l++) {
        int bw = 4, bh = 4, bb = 32, lw = w >> l, lh = h >> l;

        if (lw < 1) lw = 1;
        if (lh < 1) lh = 1;
        switch (fmt) {
        case 0: case 8: case 14: bw = 8; bh = 8; break;
        case 1: case 2: case 9: bw = 8; bh = 4; break;
        case 6: bb = 64; break;
        default: break;
        }
        total += (uint32_t)(((lw + bw - 1) / bw) * ((lh + bh - 1) / bh) * bb);
    }
    return total;
}

/* original data offset of a reference (for gluing) */
static uint32_t orig_of(const HaArc* a, AwRef r)
{
    return a->b[r.b].orig_off + r.o;
}

static void visit(AwModel* m, AwRef j, int parent, int set, int depth, int dup_root)
{
    HaArc* a = m->a;
    AwNode* n;
    int idx;
    uint32_t flags;

    if (m->n_nodes == m->cap_nodes) {
        m->cap_nodes = m->cap_nodes * 2 + 64;
        m->nodes = (AwNode*)realloc(m->nodes, (size_t)m->cap_nodes * sizeof(AwNode));
    }
    idx = m->n_nodes++;
    n = &m->nodes[idx];
    memset(n, 0, sizeof(*n));
    flags = aw_u32(a, aw_add(j, JD_FLAGS));
    n->joint = j;
    n->parent = parent;
    n->set = set;
    n->flags = flags;
    n->dup = depth > 0;
    n->hidden = (flags & F_HIDDEN) != 0;
    n->instance = (flags & F_INSTANCE) != 0;
    (void)dup_root;
    if (!n->instance) {
        AwRef c;

        for (c = aw_ptr(a, aw_add(j, JD_CHILD)); !aw_null(c); c = aw_ptr(a, aw_add(c, JD_NEXT))) {
            visit(m, c, idx, set, depth, 0);
        }
    } else {
        AwRef c = aw_ptr(a, aw_add(j, JD_CHILD));

        if (!aw_null(c) && !(flags & F_HIDDEN) && depth < 8 && m->n_nodes < 20000) {
            visit(m, c, idx, set, depth + 1, 1);
        }
    }
}

static void glue_textures(AwModel* m, AwRef mobj)
{
    HaArc* a = m->a;
    AwRef t;

    for (t = aw_ptr(a, aw_add(mobj, MD_TEXDESC)); !aw_null(t); t = aw_ptr(a, aw_add(t, TD_NEXT))) {
        AwRef img = aw_ptr(a, aw_add(t, TD_IMAGE));

        if (!aw_null(img)) {
            AwRef data = aw_ptr(a, aw_add(img, ID_IMAGE));
            int w = ha_u16(a, img.b, img.o + ID_W), h = ha_u16(a, img.b, img.o + ID_H), fmt = (int)aw_u32(a, aw_add(img, ID_FMT));
            int mip = (int)aw_u32(a, aw_add(img, ID_MIPMAP));
            int levels = mip ? (int)ha_f32(a, img.b, img.o + ID_MAXLOD) + 1 : 1;

            if (!aw_null(data) && data.b < a->nb && a->b[data.b].orig_off != UINT32_MAX) {
                ha_glue_range(a, orig_of(a, data), aw_tex_size(w, h, fmt, levels < 1 ? 1 : (levels > 11 ? 11 : levels)));
            }
        }
    }
}

int aw_walk(HaArc* a, AwModel* m, char* err, int err_size)
{
    int i, ni;
    AwRef models;

    memset(m, 0, sizeof(*m));
    m->a = a;
    g_arc = a;
    m->scene.b = -1;
    for (i = 0; i < a->n_pub; i++) {
        if (strcmp(a->pub[i].name, "scene_data") == 0) {
            m->scene.b = a->pub[i].blk;
            m->scene.o = a->pub[i].off;
        }
    }
    if (aw_null(m->scene)) {
        snprintf(err, (size_t)err_size, "the archive has no scene_data");
        return 0;
    }
    models = aw_ptr(a, aw_add(m->scene, SD_MODELS));
    for (i = 0; !aw_null(models) && i < 16; i++) {
        AwRef set = aw_ptr(a, aw_add(models, (uint32_t)i * 4));
        AwRef j;

        if (aw_null(set)) {
            break;
        }
        m->sets[m->n_sets++] = set;
        for (j = aw_ptr(a, aw_add(set, MS_JOINT)); !aw_null(j); j = aw_ptr(a, aw_add(j, JD_NEXT))) {
            visit(m, j, -1, i, 0, 0);
        }
    }
    /* materials in the exporter's order (mv_scene.c walk_dobjs / material_index), display lists and texels glued */
    for (ni = 0; ni < m->n_nodes; ni++) {
        const AwNode* n = &m->nodes[ni];
        AwRef d;

        if ((n->flags & (F_PTCL | F_SPLINE)) || n->instance) {
            continue;
        }
        for (d = aw_ptr(a, aw_add(n->joint, JD_DOBJ)); !aw_null(d); d = aw_ptr(a, aw_add(d, DD_NEXT))) {
            AwRef mobj = aw_ptr(a, aw_add(d, DD_MOBJ));
            AwRef po;

            if (!aw_null(mobj)) {
                glue_textures(m, mobj);
            }
            for (po = aw_ptr(a, aw_add(d, DD_POBJ)); !aw_null(po); po = aw_ptr(a, aw_add(po, PD_NEXT))) {
                uint32_t pf = ha_u16(a, po.b, po.o + PD_FLAGS);
                AwRef dl = aw_ptr(a, aw_add(po, PD_DISPLAY));
                int texedge = (n->flags & F_TEXEDGE) != 0, cull = (pf & POBJ_CULLBACK_F) != 0, k;

                if (!aw_null(dl) && a->b[dl.b].orig_off != UINT32_MAX) {
                    ha_glue_range(a, orig_of(a, dl), (uint32_t)ha_u16(a, po.b, po.o + PD_NDISPLAY) << 5);
                }
                {
                    /* the vertex descriptor list (shape sets point into the middle of it) */
                    AwRef vd = aw_ptr(a, aw_add(po, PD_VERTS));
                    int nvd = 0;

                    if (!aw_null(vd) && a->b[vd.b].orig_off != UINT32_MAX) {
                        while (nvd < 32 && aw_u32(a, aw_add(vd, (uint32_t)nvd * VD_SIZE)) != 0xFF) {
                            nvd++;
                        }
                        ha_glue_range(a, orig_of(a, vd), (uint32_t)(nvd + 1) * VD_SIZE);
                    }
                }
                if (n->hidden) {
                    continue;
                }
                for (k = 0; k < m->n_mats; k++) {
                    if (m->mats[k].mobj.b == mobj.b && m->mats[k].mobj.o == mobj.o && m->mats[k].texedge == texedge && m->mats[k].cull_back == cull) {
                        break;
                    }
                }
                if (k == m->n_mats) {
                    if (m->n_mats == m->cap_mats) {
                        m->cap_mats = m->cap_mats * 2 + 16;
                        m->mats = (AwMat*)realloc(m->mats, (size_t)m->cap_mats * sizeof(AwMat));
                    }
                    m->mats[k].mobj = mobj;
                    m->mats[k].texedge = texedge;
                    m->mats[k].cull_back = cull;
                    m->n_mats++;
                }
            }
        }
    }
    return 1;
}

void aw_dump(const AwModel* m, FILE* f)
{
    const HaArc* a = m->a;
    int ni;

    fprintf(f, "%d blocks, %d sets, %d nodes, %d materials\n", a->nb, m->n_sets, m->n_nodes, m->n_mats);
    for (ni = 0; ni < m->n_nodes; ni++) {
        const AwNode* n = &m->nodes[ni];
        AwRef d;
        AwRef mtx = aw_ptr(a, aw_add(n->joint, JD_MTX));

        fprintf(f, "node %d parent %d set %d flags %08X%s%s ibm %s (block %d @%X)\n", ni, n->parent, n->set, (unsigned)n->flags, n->dup ? " dup" : "",
                n->hidden ? " hidden" : "", aw_null(mtx) ? "no" : "yes", n->joint.b, (unsigned)a->b[n->joint.b].orig_off);
        if (n->dup || (n->flags & ((1u << 5) | (1u << 14)))) {
            continue;
        }
        for (d = aw_ptr(a, aw_add(n->joint, JD_DOBJ)); !aw_null(d); d = aw_ptr(a, aw_add(d, DD_NEXT))) {
            AwRef mo = aw_ptr(a, aw_add(d, DD_MOBJ));
            AwRef po;

            fprintf(f, "  dobj block %d mobj %d rendermode %08X\n", d.b, mo.b, (unsigned)aw_u32(a, aw_add(mo, MD_RENDERMODE)));
            for (po = aw_ptr(a, aw_add(d, DD_POBJ)); !aw_null(po); po = aw_ptr(a, aw_add(po, PD_NEXT))) {
                AwRef dl = aw_ptr(a, aw_add(po, PD_DISPLAY)), vd = aw_ptr(a, aw_add(po, PD_VERTS)), u = aw_ptr(a, aw_add(po, PD_U));
                int nenv = 0;

                fprintf(f, "    pobj flags %04X n_display %u dl block %d (@%X size %X) u %d", ha_u16(a, po.b, po.o + PD_FLAGS), ha_u16(a, po.b, po.o + PD_NDISPLAY),
                        dl.b, dl.b >= 0 ? (unsigned)a->b[dl.b].orig_off : 0u, dl.b >= 0 ? (unsigned)a->b[dl.b].size : 0u, u.b);
                if ((ha_u16(a, po.b, po.o + PD_FLAGS) & 0x3000) == 0x2000 && !aw_null(u)) {
                    while (!aw_null(aw_ptr(a, aw_add(u, (uint32_t)nenv * 4)))) {
                        nenv++;
                    }
                    fprintf(f, " envelopes %d", nenv);
                }
                fprintf(f, "\n      vtx:");
                for (int nv = 0; nv < 32 && !aw_null(vd) && aw_u32(a, vd) != 0xFF; nv++, vd = aw_add(vd, VD_SIZE)) {
                    AwRef arr = aw_ptr(a, aw_add(vd, VD_VERTEX));

                    fprintf(f, " [attr %u type %u cnt %u comp %u frac %u stride %u arr %d]", (unsigned)aw_u32(a, aw_add(vd, VD_ATTR)),
                            (unsigned)aw_u32(a, aw_add(vd, VD_ATTRTYPE)), (unsigned)aw_u32(a, aw_add(vd, VD_COMPCNT)), (unsigned)aw_u32(a, aw_add(vd, VD_COMPTYPE)),
                            a->b[vd.b].data[vd.o + VD_FRAC], ha_u16(a, vd.b, vd.o + VD_STRIDE), arr.b);
                }
                fprintf(f, "\n");
            }
        }
    }
}

void aw_free(AwModel* m)
{
    if (g_arc == m->a) {
        g_arc = NULL;
    }
    free(m->nodes);
    free(m->mats);
    memset(m, 0, sizeof(*m));
}
