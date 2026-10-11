/*
 * Frame generation: pairing of identical models. See port_framegen_inst.h and port/docs/frame-rate.md ("Identical models").
 *
 * The idea, with three Blue-Eyes White Dragons in a team as the example:
 *
 *  - The stream draws each dragon as ~40 meshes. The matrix writes before one mesh's draw are a *block*. The three dragons' first
 *    meshes are three blocks with the same draw hash and the same layout: a *group* of three. All ~40 groups have three blocks.
 *  - The game draws the dragons in its own order, which can change between ticks (the old pairing took the n-th block of a group
 *    in this tick for the n-th block of the group in the previous one, so a changed order blended one dragon's matrices with
 *    another's: wings jumped between dragons for a single frame).
 *  - Groups whose blocks are drawn in the same rounds (round 0: every mesh of the first dragon; round 1: of the second; ...) have the
 *    same signature and form a *family*: they are the same set of models. A family is matched as a whole: the cost of "dragon i
 *    of this tick is dragon j of the previous tick" is the motion of all their meshes (sampled) added up, and the minimum-cost
 *    assignment (Hungarian algorithm; a windowed greedy for more than FG_HUNG_MAX blocks) decides for all meshes at once.
 *  - A block that is bit for bit the same as the one drawn at its place in the previous tick is settled without a cost (a still scene
 *    costs one comparison per block), and is taken out of the problem.
 *  - Safety: if another assignment is nearly as good for a block (it could be one of two models), the block is not interpolated.
 */
#include "port_framegen_inst.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define SAMPLE_CAP 12   /* writes of a block that enter its cost (every block is sampled the same way) */
#define MAX_GROUP 1024  /* groups with more blocks than this are left to the identity pairing */

static double g_amb_rel = 0.5;  /* another assignment is "nearly as good" when it costs less than (1 + this) times as much, plus the tolerance below */
static double g_amb_abs = 2e-3; /* tolerance per sampled write, in view-space units */
static int g_window = 8;        /* greedy: how far from its place in the draw order a partner is looked for */

void fg_set_params(double amb_rel, double amb_abs, int window)
{
    if (amb_rel >= 0.0) {
        g_amb_rel = amb_rel;
    }
    if (amb_abs >= 0.0) {
        g_amb_abs = amb_abs;
    }
    if (window > 0) {
        g_window = window;
    }
}

static uint32_t fnv_u32(uint32_t h, uint32_t v)
{
    int i;

    for (i = 0; i < 4; i++) {
        h ^= (v >> (8 * i)) & 0xFFu;
        h *= 16777619u;
    }
    return h;
}

/* ---- blocks, groups, rounds ------------------------------------------------------------------------------------------------ */

void fg_blocks_free(FgBlocks* b)
{
    free(b->blk);
    free(b->grp);
    free(b->list);
    free(b->rec);
    free(b->ht);
    memset(b, 0, sizeof(*b));
}

static void* grow(void* p, int* cap, int need, size_t elem)
{
    if (need > *cap) {
        int c = *cap != 0 ? *cap : 64;

        while (c < need) {
            c *= 2;
        }
        p = realloc(p, (size_t)c * elem);
        if (p == NULL) {
            abort();
        }
        *cap = c;
    }
    return p;
}

static int hash_slot(const FgBlocks* b, uint32_t ctx, uint32_t layout)
{
    return (int)(fnv_u32(fnv_u32(2166136261u, ctx), layout) & (uint32_t)(b->hsize - 1));
}

static int fg_find(const FgBlocks* b, uint32_t ctx, uint32_t layout)
{
    int h;

    if (b->hsize == 0) {
        return -1;
    }
    h = hash_slot(b, ctx, layout);
    while (b->ht[h] >= 0) {
        const FgGrp* g = &b->grp[b->ht[h]];

        if (g->ctx == ctx && g->layout == layout) {
            return b->ht[h];
        }
        h = (h + 1) & (b->hsize - 1);
    }
    return -1;
}

void fg_blocks_build(FgBlocks* b, MatRec* mats, int n)
{
    int i, nb = 0, nr = 0, g, bi, e, hneed;
    uint32_t cur_blk = FG_NO_BLK;
    int32_t* last_epoch;

    b->nblk = b->ngrp = b->nrec = 0;
    b->handled = 0;
    b->rec = (int32_t*)grow(b->rec, &b->crec, n > 0 ? n : 1, sizeof(int32_t));
    for (i = 0; i < n; i++) {
        MatRec* r = &mats[i];
        FgBlk* k;

        if (r->kind == KIND_PROJ || r->blk == FG_NO_BLK) {
            r->bi = -1;
            continue;
        }
        if (nb == 0 || r->blk != cur_blk) {
            b->blk = (FgBlk*)grow(b->blk, &b->cblk, nb + 1, sizeof(FgBlk));
            k = &b->blk[nb];
            memset(k, 0, sizeof(*k));
            k->rfirst = nr;
            k->ctx = r->ctx;
            k->layout = 2166136261u;
            k->grp = -1;
            k->epoch = -1;
            k->partner = k->dpartner = -1;
            k->alt = -1.0f;
            cur_blk = r->blk;
            nb++;
        }
        k = &b->blk[nb - 1];
        k->count++;
        k->layout = fnv_u32(k->layout, (uint32_t)r->kind | ((uint32_t)r->nwords << 8) | ((uint32_t)r->slot << 16));
        r->bi = nb - 1;
        b->rec[nr++] = i;
    }
    b->nblk = nb;
    b->nrec = nr;

    /* groups: blocks with the same draw and layout */
    hneed = 16;
    while (hneed < 2 * nb) {
        hneed *= 2;
    }
    if (b->hsize != hneed) {
        b->ht = (int32_t*)realloc(b->ht, (size_t)hneed * sizeof(int32_t));
        if (b->ht == NULL) {
            abort();
        }
        b->hsize = hneed;
    }
    memset(b->ht, 0xFF, (size_t)b->hsize * sizeof(int32_t));
    b->grp = (FgGrp*)grow(b->grp, &b->cgrp, nb > 0 ? nb : 1, sizeof(FgGrp));
    for (bi = 0; bi < nb; bi++) {
        FgBlk* k = &b->blk[bi];
        int h = hash_slot(b, k->ctx, k->layout);

        while (b->ht[h] >= 0 && !(b->grp[b->ht[h]].ctx == k->ctx && b->grp[b->ht[h]].layout == k->layout)) {
            h = (h + 1) & (b->hsize - 1);
        }
        if (b->ht[h] < 0) {
            FgGrp* gp = &b->grp[b->ngrp];

            memset(gp, 0, sizeof(*gp));
            gp->ctx = k->ctx, gp->layout = k->layout;
            b->ht[h] = b->ngrp++;
        }
        k->grp = b->ht[h];
        k->occ = b->grp[k->grp].n++;
    }
    {
        int total = 0;

        for (g = 0; g < b->ngrp; g++) {
            b->grp[g].first = total;
            total += b->grp[g].n;
        }
        b->list = (int32_t*)grow(b->list, &b->clist, total > 0 ? total : 1, sizeof(int32_t));
        for (bi = 0; bi < nb; bi++) {
            b->list[b->grp[b->blk[bi].grp].first + b->blk[bi].occ] = bi;
        }
    }
    /* rounds: a new round starts when a group that has several blocks shows up again within the current one */
    last_epoch = (int32_t*)malloc((size_t)(b->ngrp > 0 ? b->ngrp : 1) * sizeof(int32_t));
    if (last_epoch == NULL) {
        abort();
    }
    for (g = 0; g < b->ngrp; g++) {
        last_epoch[g] = -1;
    }
    e = 0;
    for (bi = 0; bi < nb; bi++) {
        FgBlk* k = &b->blk[bi];

        if (b->grp[k->grp].n < 2) {
            continue;
        }
        if (last_epoch[k->grp] == e) {
            e++;
        }
        last_epoch[k->grp] = e;
        k->epoch = e;
    }
    free(last_epoch);
    for (g = 0; g < b->ngrp; g++) {
        FgGrp* gp = &b->grp[g];
        uint32_t h = fnv_u32(2166136261u, (uint32_t)gp->n);
        int j;

        for (j = 0; j < gp->n; j++) {
            h = fnv_u32(h, (uint32_t)b->blk[b->list[gp->first + j]].epoch);
        }
        gp->sig = h;
    }
}

/* ---- the assignment -------------------------------------------------------------------------------------------------------- */

/* Rows n <= columns m (the classic potentials method). C is n x m row-major. row_col[i] = column of row i. */
static void hungarian(const double* C, int n, int m, int* row_col)
{
    double u[FG_HUNG_MAX + 1], v[FG_HUNG_MAX + 1], minv[FG_HUNG_MAX + 1];
    int p[FG_HUNG_MAX + 1], way[FG_HUNG_MAX + 1];
    unsigned char used[FG_HUNG_MAX + 1];
    int i, j;

    for (j = 0; j <= m; j++) {
        u[j] = v[j] = 0.0;
        p[j] = way[j] = 0;
    }
    for (i = 0; i <= n; i++) {
        u[i] = 0.0;
    }
    for (i = 1; i <= n; i++) {
        int j0 = 0;

        p[0] = i;
        for (j = 0; j <= m; j++) {
            minv[j] = 1e300;
            used[j] = 0;
        }
        do {
            int i0 = p[j0], j1 = 0;
            double delta = 1e300;

            used[j0] = 1;
            for (j = 1; j <= m; j++) {
                if (!used[j]) {
                    double c = C[(i0 - 1) * m + (j - 1)];
                    double cur;

                    if (!(c < 1e30)) {
                        c = 1e30; /* NaN, inf: a match nobody wants */
                    }
                    cur = c - u[i0] - v[j];
                    if (cur < minv[j]) {
                        minv[j] = cur, way[j] = j0;
                    }
                    if (minv[j] < delta) {
                        delta = minv[j], j1 = j;
                    }
                }
            }
            for (j = 0; j <= m; j++) {
                if (used[j]) {
                    u[p[j]] += delta, v[j] -= delta;
                } else {
                    minv[j] -= delta;
                }
            }
            j0 = j1;
        } while (p[j0] != 0);
        do {
            int j1 = way[j0];

            p[j0] = p[j1];
            j0 = j1;
        } while (j0 != 0);
    }
    for (i = 0; i < n; i++) {
        row_col[i] = -1;
    }
    for (j = 1; j <= m; j++) {
        if (p[j] != 0) {
            row_col[p[j] - 1] = j - 1;
        }
    }
}

double fg_assign(const double* C, int n_c, int n_p, int* partner)
{
    static double T[FG_HUNG_MAX * FG_HUNG_MAX];
    int rc[FG_HUNG_MAX];
    int i, j;
    double total = 0.0;

    for (i = 0; i < n_c; i++) {
        partner[i] = -1;
    }
    if (n_c <= 0 || n_p <= 0 || n_c > FG_HUNG_MAX || n_p > FG_HUNG_MAX) {
        return 0.0;
    }
    if (n_c <= n_p) {
        hungarian(C, n_c, n_p, partner);
    } else {
        for (i = 0; i < n_c; i++) {
            for (j = 0; j < n_p; j++) {
                T[j * n_c + i] = C[i * n_p + j];
            }
        }
        hungarian(T, n_p, n_c, rc);
        for (j = 0; j < n_p; j++) {
            if (rc[j] >= 0) {
                partner[rc[j]] = j;
            }
        }
    }
    for (i = 0; i < n_c; i++) {
        if (partner[i] >= 0) {
            total += C[i * n_p + partner[i]];
        }
    }
    return total;
}

/* ---- costs ----------------------------------------------------------------------------------------------------------------- */

typedef struct CostCtx {
    FgBlocks* cb;
    const FgBlocks* pb;
    const MatRec *cm, *pm;
    const float* cv; /* NULL, or 12 floats per write of cm */
} CostCtx;

static const float* cur_val(const CostCtx* x, int rec)
{
    return x->cv != NULL ? x->cv + 12 * (size_t)rec : x->cm[rec].v;
}

/* How far a write moved: a position matrix by its translation (view-space units) plus the change of its 3x3 part, a normal matrix by the change of its 3x3 part. */
static double rec_cost(int kind, const float* b, const float* a)
{
    double s = 0.0;
    int r, c;

    if (kind == KIND_POS) {
        double dx = (double)b[3] - a[3], dy = (double)b[7] - a[7], dz = (double)b[11] - a[11];
        double f = 0.0;

        for (r = 0; r < 3; r++) {
            for (c = 0; c < 3; c++) {
                double d = (double)b[r * 4 + c] - a[r * 4 + c];

                f += d * d;
            }
        }
        return sqrt(dx * dx + dy * dy + dz * dz) + sqrt(f);
    }
    if (kind == KIND_NRM) {
        for (r = 0; r < 9; r++) {
            double d = (double)b[r] - a[r];

            s += d * d;
        }
        return sqrt(s);
    }
    return 0.0;
}

static int sample_step(int count)
{
    return count > SAMPLE_CAP ? (count + SAMPLE_CAP - 1) / SAMPLE_CAP : 1;
}

static int sample_count(int count)
{
    int step = sample_step(count);

    return (count + step - 1) / step;
}

/* The motion that matches block cbi of this tick with block pbi of the previous one (a sample of their writes). */
static double pair_cost(const CostCtx* x, int cbi, int pbi)
{
    const FgBlk* c = &x->cb->blk[cbi];
    const FgBlk* p = &x->pb->blk[pbi];
    int cnt = c->count < p->count ? c->count : p->count;
    int step = sample_step(cnt), t;
    double s = 0.0;

    for (t = 0; t < cnt; t += step) {
        int ci = x->cb->rec[c->rfirst + t], pi = x->pb->rec[p->rfirst + t];
        const MatRec* cr = &x->cm[ci];
        const MatRec* pr = &x->pm[pi];

        if (cr->kind != pr->kind || cr->nwords != pr->nwords) {
            s += 1e6;
            continue;
        }
        s += rec_cost(cr->kind, cur_val(x, ci), pr->v);
    }
    return s;
}

/* Bit for bit the same values (as written, not taken back into the previous view space). */
static int blocks_identical(const CostCtx* x, int cbi, int pbi)
{
    const FgBlk* c = &x->cb->blk[cbi];
    const FgBlk* p = &x->pb->blk[pbi];
    int t;

    if (c->count != p->count) {
        return 0;
    }
    for (t = 0; t < c->count; t++) {
        const MatRec* cr = &x->cm[x->cb->rec[c->rfirst + t]];
        const MatRec* pr = &x->pm[x->pb->rec[p->rfirst + t]];

        if (cr->kind != pr->kind || cr->nwords != pr->nwords || memcmp(cr->v, pr->v, (size_t)cr->nwords * sizeof(float)) != 0) {
            return 0;
        }
    }
    return 1;
}

/* ---- matching a family ----------------------------------------------------------------------------------------------------- */

typedef struct HG {
    uint32_t fk;  /* family key: the rounds of the blocks in both ticks, and their numbers */
    int g, h;     /* group of this tick, its counterpart in the previous tick */
} HG;

static int hg_cmp(const void* a, const void* b)
{
    const HG* x = (const HG*)a;
    const HG* y = (const HG*)b;

    if (x->fk != y->fk) {
        return x->fk < y->fk ? -1 : 1;
    }
    return x->g - y->g;
}

static void family(const CostCtx* x, const HG* m, int nm, FgMatchInfo* info)
{
    static unsigned char settled[MAX_GROUP];
    static int R[MAX_GROUP], S[MAX_GROUP];
    static double C[FG_HUNG_MAX * FG_HUNG_MAX];
    int partner[FG_HUNG_MAX];
    unsigned char amb[FG_HUNG_MAX], used[FG_HUNG_MAX];
    double alt_min[FG_HUNG_MAX];
    FgBlocks* cb = x->cb;
    const FgBlocks* pb = x->pb;
    int nc = cb->grp[m[0].g].n, np = pb->grp[m[0].h].n;
    int minn = nc < np ? nc : np;
    int k, j, a, b, f, nR = 0, nS = 0;
    double tol;
    int nsamp = 0;

    info->families++;
    for (f = 0; f < nm; f++) {
        for (k = 0; k < nc; k++) {
            FgBlk* c = &cb->blk[cb->list[cb->grp[m[f].g].first + k]];

            c->handled = 1;
            c->pn = (uint16_t)np;
            c->dpartner = k < np ? pb->list[pb->grp[m[f].h].first + k] : -1;
            cb->handled++;
        }
        nsamp += sample_count(cb->blk[cb->list[cb->grp[m[f].g].first]].count);
    }
    tol = g_amb_abs * (double)nsamp;
    /* blocks that did not change at all, at their place in the draw order, are settled */
    for (k = 0; k < minn; k++) {
        int same = 1;

        for (f = 0; f < nm && same; f++) {
            same = blocks_identical(x, cb->list[cb->grp[m[f].g].first + k], pb->list[pb->grp[m[f].h].first + k]);
        }
        settled[k] = (unsigned char)same;
        if (same) {
            for (f = 0; f < nm; f++) {
                FgBlk* c = &cb->blk[cb->list[cb->grp[m[f].g].first + k]];

                c->partner = pb->list[pb->grp[m[f].h].first + k];
                c->how = FG_HOW_SAME;
                info->same++;
            }
        }
    }
    for (k = 0; k < nc; k++) {
        if (!(k < minn && settled[k])) {
            R[nR++] = k;
        }
    }
    for (j = 0; j < np; j++) {
        if (!(j < minn && settled[j])) {
            S[nS++] = j;
        }
    }
    if (nR == 0) {
        return;
    }
    if (nS == 0) {
        for (a = 0; a < nR; a++) {
            for (f = 0; f < nm; f++) {
                cb->blk[cb->list[cb->grp[m[f].g].first + R[a]]].how = FG_HOW_NEW;
                info->fresh++;
            }
        }
        return;
    }
    if (nR <= FG_HUNG_MAX && nS <= FG_HUNG_MAX) {
        double total;

        for (a = 0; a < nR; a++) {
            for (b = 0; b < nS; b++) {
                double s = 0.0;

                for (f = 0; f < nm; f++) {
                    s += pair_cost(x, cb->list[cb->grp[m[f].g].first + R[a]], pb->list[pb->grp[m[f].h].first + S[b]]);
                }
                C[a * nS + b] = s;
            }
        }
        total = fg_assign(C, nR, nS, partner);
        (void)total;
        memset(amb, 0, sizeof(amb));
        memset(used, 0, sizeof(used));
        for (a = 0; a < nR; a++) {
            alt_min[a] = -1.0;
            if (partner[a] >= 0) {
                used[partner[a]] = 1;
            }
        }
#define NOTE_ALT(row, alt_cost) \
    do { if (alt_min[row] < 0.0 || (alt_cost) < alt_min[row]) alt_min[row] = (alt_cost); } while (0)
        for (a = 0; a < nR; a++) {
            double c1;

            if (partner[a] < 0) {
                continue;
            }
            c1 = C[a * nS + partner[a]];
            for (b = a + 1; b < nR; b++) { /* swap the partners of two matched blocks */
                double c2, alt_a, alt_b;

                if (partner[b] < 0) {
                    continue;
                }
                c2 = C[b * nS + partner[b]];
                alt_a = C[a * nS + partner[b]]; /* a takes b's partner */
                alt_b = C[b * nS + partner[a]]; /* and b takes a's */
                NOTE_ALT(a, alt_a);
                NOTE_ALT(b, alt_b);
                /* a swap is a doubt only if each of the two finds the other's partner nearly as good as its own (a model that jumps far away
                 * makes every swap with it look cheap in total, but the model it would swap with could never be taken for it) */
                if (alt_a < (1.0 + g_amb_rel) * c1 + tol && alt_b < (1.0 + g_amb_rel) * c2 + tol) {
                    amb[a] = amb[b] = 1;
                }
            }
            for (b = 0; b < nS; b++) { /* take a partner nobody has */
                double alt;

                if (used[b]) {
                    continue;
                }
                alt = C[a * nS + b];
                NOTE_ALT(a, alt);
                if (alt < (1.0 + g_amb_rel) * c1 + tol) {
                    amb[a] = 1;
                }
            }
            for (b = 0; b < nR; b++) { /* a block without a partner takes this one */
                double alt;

                if (partner[b] >= 0) {
                    continue;
                }
                alt = C[b * nS + partner[a]];
                NOTE_ALT(a, alt);
                if (alt < (1.0 + g_amb_rel) * c1 + tol) {
                    amb[a] = 1;
                    amb[b] = 1;
                }
            }
        }
#undef NOTE_ALT
        for (a = 0; a < nR; a++) {
            for (f = 0; f < nm; f++) {
                FgBlk* c = &cb->blk[cb->list[cb->grp[m[f].g].first + R[a]]];

                if (partner[a] < 0) {
                    c->how = FG_HOW_NEW;
                    info->fresh++;
                    continue;
                }
                c->partner = pb->list[pb->grp[m[f].h].first + S[partner[a]]];
                c->cost = (float)C[a * nS + partner[a]];
                c->alt = (float)alt_min[a];
                if (amb[a]) {
                    c->how = FG_HOW_AMBIGUOUS;
                    info->ambiguous++;
                } else if (S[partner[a]] == R[a]) {
                    c->how = FG_HOW_ORDER;
                    info->order++;
                } else {
                    c->how = FG_HOW_MOTION;
                    info->motion++;
                }
            }
        }
    } else {
        /* a large family (too big for the assignment): no block is ever given a partner other than the one the draw order gives it. The draw
         * order's partner stays if it is clearly the best of the blocks within a window of its place; if one of them is nearly as good or better, the
         * draw order is in doubt (a changed order) and the block is not paired. A partner outside the window cannot be found this way: the pairing
         * jump limit is all that guards those. */
        int W = g_window > 32 ? 32 : g_window;

        for (a = 0; a < nR; a++) {
            int row = R[a], bid = -1, l = 0, h = nS;
            double c_id = 1e300, best_other = 1e300;
            int bo = -1;

            while (l < h) { /* S is ascending: the column of the draw order's partner, and the window around it */
                int mid = (l + h) / 2;

                if (S[mid] < row - W) {
                    l = mid + 1;
                } else {
                    h = mid;
                }
            }
            for (b = l; b < nS && S[b] <= row + W; b++) {
                double sc = 0.0;

                for (f = 0; f < nm; f++) {
                    sc += pair_cost(x, cb->list[cb->grp[m[f].g].first + row], pb->list[pb->grp[m[f].h].first + S[b]]);
                }
                if (S[b] == row) {
                    bid = b, c_id = sc;
                } else if (sc < best_other) {
                    best_other = sc, bo = b;
                }
            }
            for (f = 0; f < nm; f++) {
                FgBlk* c = &cb->blk[cb->list[cb->grp[m[f].g].first + row]];

                if (bid < 0) { /* no block of the draw order's place in the previous tick: a new one */
                    c->how = FG_HOW_NEW;
                    info->fresh++;
                    continue;
                }
                c->cost = (float)c_id;
                c->alt = best_other < 1e300 ? (float)best_other : -1.0f;
                if (c_id * (1.0 + g_amb_rel) + tol < best_other) {
                    c->partner = pb->list[pb->grp[m[f].h].first + S[bid]];
                    c->how = FG_HOW_WINDOW;
                    info->window++;
                } else {
                    c->partner = pb->list[pb->grp[m[f].h].first + S[bo >= 0 && best_other < c_id ? bo : bid]];
                    c->how = FG_HOW_AMBIGUOUS;
                    info->ambiguous++;
                }
            }
        }
    }
}

void fg_match(FgBlocks* cb, const MatRec* cm, const float* cvals, const FgBlocks* pb, const MatRec* pm, FgMatchInfo* info)
{
    CostCtx x;
    HG* hg;
    int nh = 0, g, i;

    memset(info, 0, sizeof(*info));
    x.cb = cb, x.pb = pb, x.cm = cm, x.pm = pm, x.cv = cvals;
    for (i = 0; i < cb->nblk; i++) {
        FgBlk* k = &cb->blk[i];

        k->partner = k->dpartner = -1;
        k->how = FG_HOW_NONE;
        k->handled = 0;
        k->pn = 0;
        k->cost = 0.0f;
        k->alt = -1.0f;
    }
    cb->handled = 0;
    if (cb->ngrp == 0) {
        return;
    }
    hg = (HG*)malloc((size_t)cb->ngrp * sizeof(HG));
    if (hg == NULL) {
        return;
    }
    for (g = 0; g < cb->ngrp; g++) {
        const FgGrp* gp = &cb->grp[g];
        int h = fg_find(pb, gp->ctx, gp->layout);
        int np = h >= 0 ? pb->grp[h].n : 0;

        for (i = 0; i < gp->n; i++) {
            cb->blk[cb->list[gp->first + i]].pn = (uint16_t)np;
        }
        if (h < 0 || (gp->n == 1 && np == 1) || gp->n > MAX_GROUP || np > MAX_GROUP) {
            continue; /* nothing to tell apart (or nothing to match with): the identity pairing stands */
        }
        hg[nh].fk = fnv_u32(fnv_u32(fnv_u32(fnv_u32(2166136261u, gp->sig), pb->grp[h].sig), (uint32_t)gp->n), (uint32_t)np);
        hg[nh].g = g;
        hg[nh].h = h;
        nh++;
    }
    qsort(hg, (size_t)nh, sizeof(HG), hg_cmp);
    for (i = 0; i < nh;) {
        int j = i + 1;

        while (j < nh && hg[j].fk == hg[i].fk) {
            j++;
        }
        family(&x, hg + i, j - i, info);
        i = j;
    }
    free(hg);
    info->blocks = cb->handled;
}

/* ---- applying the decisions ------------------------------------------------------------------------------------------------ */

static int partner_rec(const FgBlocks* pb, const MatRec* pm, int pblk, int t, const MatRec* r)
{
    const FgBlk* p;
    int pi;

    if (pblk < 0) {
        return -1;
    }
    p = &pb->blk[pblk];
    if (t >= p->count) {
        return -1;
    }
    pi = pb->rec[p->rfirst + t];
    if (pm[pi].kind != r->kind || pm[pi].nwords != r->nwords || pm[pi].slot != r->slot) {
        return -1;
    }
    return pi;
}

void fg_apply(const FgBlocks* cb, MatRec* cm, const FgBlocks* pb, const MatRec* pm, int final)
{
    int bi, t;

    for (bi = 0; bi < cb->nblk; bi++) {
        const FgBlk* c = &cb->blk[bi];
        int use, cand;

        if (!c->handled) {
            continue;
        }
        use = cand = c->partner;
        if (c->how == FG_HOW_AMBIGUOUS) {
            use = final ? -1 : c->dpartner;
        } else if (c->how == FG_HOW_NEW) {
            use = cand = -1;
        }
        for (t = 0; t < c->count; t++) {
            MatRec* r = &cm[cb->rec[c->rfirst + t]];

            r->pair = partner_rec(pb, pm, use, t, r);
            r->cand = partner_rec(pb, pm, cand, t, r);
            r->why = (uint8_t)(final && c->how == FG_HOW_AMBIGUOUS ? 4 : 0);
        }
    }
}
