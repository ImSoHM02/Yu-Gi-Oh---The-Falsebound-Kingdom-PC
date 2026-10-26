/*
 * Self test of the game's own IK on PC (--selftest, called from port_selftest.c), and a joint matrix dump for comparing the
 * game's drawing with other tools.
 *
 * A monster model is loaded into a slot through the game's loader (model_load), each animation set is attached with
 * model_select_anim and advanced one frame at a time the way a battle does it (model_set_anim_rate sets the rate, model_jobj_anim_all runs
 * HSD_JObjAnimAll), and the joint matrices are set up in the order HSD_JObjDispAll draws them. Checked on Dark Magician
 * (MONSTER.MRG member 24): every IK target with a position constraint lands on its goal joint (resolveIKJoint1/2,
 * HSD_RObjGetGlobalPosition); the staff (joint 88, a rigid piece on the hand joint 87 that the staff-arm chain 84/85 places)
 * stays in the hand in sets 0 and 2-4; and in set 1, which throws it, the staff rides its position constraint to the hidden
 * locator 144 and that locator meets the hand's grip point at both hand-overs, which checks the arm's solve against the
 * animation's own data (see the check below).
 *
 * PORT_DUMP_JOINTS=<member,...> with PORT_DUMP_JOINTS_DIR=<dir> also writes <dir>/joints_monster_NNN.bin for each MONSTER.MRG
 * member, in the format of the toolkit's --dump-joints (u32 "FKJ1", joints, records, 0; per record i32 set (-1 = rest),
 * i32 frame, then a row-major 3x4 float matrix per joint in draw order).
 */
#include "port_loop.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <game/model.h>
#include <sysdolphin/baselib/dobj.h>
#include <sysdolphin/baselib/jobj.h>
#include <sysdolphin/baselib/pobj.h>
#include <sysdolphin/baselib/robj.h>

s32 monster_from_card_number(s32 model_id); /* index of a model id in MONSTER.MRG, -1 = none (declared locally in model.c) */

#define IK_SLOT 0x13
#define DM_MEMBER 24
#define DM_JOINTS 145

static int failures;

static void check(int ok, const char* what)
{
    printf("[selftest] %s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) {
        failures++;
    }
}

/* ---- joint matrices in draw order ------------------------------------------------------------------------------------ */

typedef struct Walk {
    float* out; /* n * 12 */
    HSD_JObj** jobj;
    int n, idx;
} Walk;

static void m34_mul(const float a[12], const float b[12], float r[12])
{
    float t[12];
    int i, j;

    for (i = 0; i < 3; i++) {
        for (j = 0; j < 4; j++) {
            t[i * 4 + j] = a[i * 4 + 0] * b[0 * 4 + j] + a[i * 4 + 1] * b[1 * 4 + j] + a[i * 4 + 2] * b[2 * 4 + j] + (j == 3 ? a[i * 4 + 3] : 0.0f);
        }
    }
    memcpy(r, t, sizeof(t));
}

/* The order and the instance handling of the toolkit's dump (and of HSD_JObjDispAll). */
static void walk(Walk* w, HSD_JObj* j, const float pre[12], int depth, int single)
{
    for (; j != NULL; j = single ? NULL : j->next) {
        float mtx[12], world[12];
        int i = w->idx++, r, c;

        if (i >= w->n) {
            return;
        }
        HSD_JObjSetupMatrix(j);
        for (r = 0; r < 3; r++) {
            for (c = 0; c < 4; c++) {
                mtx[r * 4 + c] = j->mtx[r][c];
            }
        }
        m34_mul(pre, mtx, world);
        memcpy(w->out + (size_t)i * 12, world, sizeof(world));
        if (w->jobj != NULL) {
            w->jobj[i] = j;
        }
        if (!(j->flags & JOBJ_INSTANCE)) {
            walk(w, j->child, pre, depth, 0);
        } else if (j->child != NULL && !(j->flags & JOBJ_HIDDEN) && depth < 8) {
            Mtx inv;
            float tm[12], p2[12];

            HSD_JObjSetupMatrix(j->child);
            PSMTXInverse(j->child->mtx, inv);
            for (r = 0; r < 3; r++) {
                for (c = 0; c < 4; c++) {
                    tm[r * 4 + c] = inv[r][c];
                }
            }
            m34_mul(mtx, tm, p2);
            m34_mul(pre, p2, p2);
            walk(w, j->child, p2, depth + 1, 1);
        }
    }
}

static int count_joints(HSD_JObj* j, int depth, int single)
{
    int n = 0;

    for (; j != NULL; j = single ? NULL : j->next) {
        n++;
        if (!(j->flags & JOBJ_INSTANCE)) {
            n += count_joints(j->child, depth, 0);
        } else if (j->child != NULL && !(j->flags & JOBJ_HIDDEN) && depth < 8) {
            n += count_joints(j->child, depth + 1, 1);
        }
    }
    return n;
}

static void pose_matrices(ModelSlot* m, float* out, HSD_JObj** jobj, int n)
{
    static const float ident[12] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0 };
    Walk w;

    w.out = out;
    w.jobj = jobj;
    w.n = n;
    w.idx = 0;
    memset(out, 0, (size_t)n * 12 * sizeof(float));
    walk(&w, m->jobj->child, ident, 0, 0);
}

static int model_id_of_member(int member)
{
    static int ids[256];
    static int built;
    int i;

    if (!built) {
        for (i = 0; i < 256; i++) {
            ids[i] = -1;
        }
        for (i = 0; i < 0x10000; i++) {
            s32 index = monster_from_card_number(i);

            if (index >= 0 && index < 256 && ids[index] < 0) {
                ids[index] = i;
            }
        }
        built = 1;
    }
    return member >= 0 && member < 256 ? ids[member] : -1;
}

static ModelSlot* load_member(int member)
{
    int id = model_id_of_member(member);
    ModelSlot* m;

    if (id < 0) {
        return NULL;
    }
    if (g_model_slots[IK_SLOT] == NULL && !model_create(IK_SLOT)) {
        return NULL;
    }
    if (!model_load(IK_SLOT, id)) {
        return NULL;
    }
    port_dvd_pump();
    m = g_model_slots[IK_SLOT];
    return m != NULL && !m->loading && m->state >= 0 && m->jobj != NULL ? m : NULL;
}

/* Calls fn(set, frame, matrices) for every frame of every animation set, advanced the way a battle advances it. */
typedef void (*FrameFunc)(void* ctx, int set, int frame, const float* mtx, HSD_JObj** jobj, int n);

static void run_sets(ModelSlot* m, int n, FrameFunc fn, void* ctx)
{
    float* buf = (float*)malloc((size_t)n * 12 * sizeof(float));
    HSD_JObj** jobj = (HSD_JObj**)calloc((size_t)n, sizeof(HSD_JObj*));
    int set, fr;

    for (set = 0; set < 9; set++) {
        int len = (int)m->anim_length[set];

        if (len == 0 || !model_select_anim(m, set, 0.0f, 0.0f)) {
            continue;
        }
        model_jobj_anim_all(m);
        for (fr = 0;; fr++) {
            pose_matrices(m, buf, jobj, n);
            fn(ctx, set, fr, buf, jobj, n);
            if (fr >= len) {
                break;
            }
            model_set_anim_rate(m, 1.0f);
            model_jobj_anim_all(m);
        }
    }
    free(buf);
    free(jobj);
}

static HSD_JObj* goal_of(HSD_JObj* eff);

/* Descriptor of each runtime joint: the joint tree and the description tree have one shape (instances aside). */
static void map_desc(HSD_JObj* j, HSD_Joint* d, HSD_JObj** jobj, HSD_Joint** desc, int n)
{
    for (; j != NULL && d != NULL; j = j->next, d = d->next) {
        int i;

        for (i = 0; i < n; i++) {
            if (jobj[i] == j && desc[i] == NULL) {
                desc[i] = d;
                break;
            }
        }
        if (!(j->flags & JOBJ_INSTANCE)) {
            map_desc(j->child, d->child, jobj, desc, n);
        }
    }
}

/* Per joint: index, parent index, flags, IK goal index (-1 none), 1 when it carries a rigid PObj (POBJ_SKIN, drawn with
   the joint's matrix alone). */
static void write_joint_info(ModelSlot* m, int n, const char* path)
{
    float* buf = (float*)malloc((size_t)n * 12 * sizeof(float));
    HSD_JObj** jobj = (HSD_JObj**)calloc((size_t)n, sizeof(HSD_JObj*));
    FILE* f = fopen(path, "w");
    int i, k;

    HSD_Joint** desc = (HSD_Joint**)calloc((size_t)n, sizeof(HSD_Joint*));

    pose_matrices(m, buf, jobj, n);
    if (m->scene_data != NULL && m->scene_data->models != NULL && m->scene_data->models[0] != NULL) {
        map_desc(m->jobj->child, m->scene_data->models[0]->joint, jobj, desc, n);
    }
    if (f != NULL) {
        for (i = 0; i < n; i++) {
            HSD_JObj* j = jobj[i];
            HSD_JObj* g = (j->flags & JOBJ_JOINT) == JOBJ_EFFECTOR ? goal_of(j) : NULL;
            int parent = -1, goal = -1, rigid = 0;

            for (k = 0; k < n; k++) {
                if (jobj[k] == j->parent && parent < 0) {
                    parent = k;
                }
                if (g != NULL && jobj[k] == g && goal < 0) {
                    goal = k;
                }
            }
            if (!(j->flags & (JOBJ_INSTANCE | JOBJ_PTCL | JOBJ_SPLINE))) {
                HSD_DObj* d;

                for (d = j->u.dobj; d != NULL; d = d->next) {
                    HSD_PObj* p;

                    for (p = d->pobj; p != NULL; p = p->next) {
                        if ((p->flags & 0x3000) == POBJ_SKIN) {
                            rigid = 1;
                        }
                    }
                }
            }
            fprintf(f, "%d %d %08X %d %d", i, parent, (unsigned)j->flags, goal, rigid);
            {
                HSD_RObj* rp;

                /* the joint's references: type (top nibble), subtype, active bit; limits with their value, IK hints
                   with bone length and twist */
                for (rp = j->robj; rp != NULL; rp = rp->next) {
                    u32 type = rp->flags & ROBJ_TYPE_MASK;

                    fprintf(f, " r%X:%u:%d", (unsigned)(type >> 28), (unsigned)(rp->flags & 0x0FFFFFFF), (rp->flags & 0x80000000u) ? 1 : 0);
                    if (type == REFTYPE_JOBJ) {
                        for (k = 0; k < n && jobj[k] != rp->u.jobj; k++) {
                        }
                        fprintf(f, "@%d", k < n ? k : -1);
                    } else if (type == REFTYPE_LIMIT) {
                        fprintf(f, ":%g", rp->u.limit);
                    } else if (type == REFTYPE_IKHINT) {
                        fprintf(f, ":%g:%g", rp->u.ik_hint.bone_length, rp->u.ik_hint.rotate_x);
                    }
                }
            }
            if (desc[i] != NULL) {
                const HSD_Joint* d = desc[i];

                fprintf(f, " d%g,%g,%g/%g,%g,%g/%g,%g,%g", d->position.x, d->position.y, d->position.z, d->rotation.x,
                        d->rotation.y, d->rotation.z, d->scale.x, d->scale.y, d->scale.z);
            }
            fprintf(f, "\n");
        }
        fclose(f);
    }
    free(desc);
    free(buf);
    free(jobj);
}

/* ---- the dump ------------------------------------------------------------------------------------------------------- */

typedef struct DumpCtx {
    FILE* f;
    int records;
} DumpCtx;

static void dump_frame(void* ctx, int set, int frame, const float* mtx, HSD_JObj** jobj, int n)
{
    DumpCtx* d = (DumpCtx*)ctx;
    int32_t hd[2] = { set, frame };

    (void)jobj;
    fwrite(hd, sizeof(hd), 1, d->f);
    fwrite(mtx, sizeof(float) * 12, (size_t)n, d->f);
    d->records++;
}

static void dump_members(const char* list, const char* dir)
{
    const char* p = list;

    while (*p != '\0') {
        int member = (int)strtol(p, (char**)&p, 0);
        ModelSlot* m = load_member(member);

        if (m == NULL) {
            printf("[joints] member %d: not loaded\n", member);
        } else {
            char path[512];
            DumpCtx d = { NULL, 0 };
            int n = count_joints(m->jobj->child, 0, 0);
            uint32_t hd[4] = { 0x314A4B46u, (uint32_t)n, 0, 0 };

            snprintf(path, sizeof(path), "%s/joints_monster_%03d.bin", dir, member);
            d.f = fopen(path, "wb");
            if (d.f == NULL) {
                printf("[joints] cannot write %s\n", path);
            } else {
                float* buf = (float*)malloc((size_t)n * 12 * sizeof(float));

                fwrite(hd, sizeof(hd), 1, d.f);
                pose_matrices(m, buf, NULL, n); /* the tree as built, before any set is attached: the rest pose */
                dump_frame(&d, -1, 0, buf, NULL, n);
                free(buf);
                run_sets(m, n, dump_frame, &d);
                hd[2] = (uint32_t)d.records;
                fseek(d.f, 0, SEEK_SET);
                fwrite(hd, sizeof(hd), 1, d.f);
                fclose(d.f);
                printf("[joints] member %d: %d joints, %d records -> %s\n", member, n, d.records, path);
                snprintf(path, sizeof(path), "%s/joints_monster_%03d.txt", dir, member);
                write_joint_info(m, n, path);
            }
        }
        while (*p == ',' || *p == ' ') {
            p++;
        }
        if (*p != '\0' && (*p < '0' || *p > '9')) {
            break;
        }
    }
}

/* ---- the checks ----------------------------------------------------------------------------------------------------- */

typedef struct IkCtx {
    int frames;
    float max_gap;        /* largest distance between a constrained IK target and its goal joint */
    int gap_set, gap_frame, gap_joint;
    int targets;          /* constrained targets seen in the last frame */
    int have_grip;
    float grip[3];        /* the staff joint 88 in the hand joint 87's space, as animation set 0 holds it */
    float in_hand;        /* sets 0, 2-4: largest distance of the staff from the grip point */
    int on_locator;       /* set 1: frames where the staff sits on the hidden locator 144 (its position constraint is on) */
    int last_on;          /* set 1: last frame of the throw on the locator */
    int catch_frame;      /* set 1: the first frame back in the hand */
    float handoff[2];     /* set 1: locator 144 against the grip point at frame 0 and at the frame the constraint lets go */
} IkCtx;

/* p = M * v for a row-major 3x4 matrix */
static void m34_point(const float* m, const float* v, float* p)
{
    int r;

    for (r = 0; r < 3; r++) {
        p[r] = m[r * 4 + 0] * v[0] + m[r * 4 + 1] * v[1] + m[r * 4 + 2] * v[2] + m[r * 4 + 3];
    }
}

/* v = inverse(M) * p for a row-major 3x4 affine matrix */
static void m34_inv_point(const float* m, const float* p, float* v)
{
    float a = m[0], b = m[1], c = m[2], d = m[4], e = m[5], f = m[6], g = m[8], h = m[9], k = m[10];
    float det = a * (e * k - f * h) - b * (d * k - f * g) + c * (d * h - e * g);
    float x = p[0] - m[3], y = p[1] - m[7], z = p[2] - m[11];

    v[0] = ((e * k - f * h) * x - (b * k - c * h) * y + (b * f - c * e) * z) / det;
    v[1] = (-(d * k - f * g) * x + (a * k - c * g) * y - (a * f - c * d) * z) / det;
    v[2] = ((d * h - e * g) * x - (a * h - b * g) * y + (a * e - b * d) * z) / det;
}

static HSD_JObj* goal_of(HSD_JObj* eff)
{
    HSD_RObj* rp;

    for (rp = eff->robj; rp != NULL; rp = rp->next) {
        if ((rp->flags & ROBJ_TYPE_MASK) == REFTYPE_JOBJ && (rp->flags & 0x80000000u) && (rp->flags & 0x0FFFFFFF) == 1) {
            return rp->u.jobj;
        }
    }
    return NULL;
}

static float dist3(const float* a, const float* b)
{
    float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];

    return sqrtf(x * x + y * y + z * z);
}

static void ik_frame(void* ctx, int set, int frame, const float* mtx, HSD_JObj** jobj, int n)
{
    IkCtx* c = (IkCtx*)ctx;
    int i, k, targets = 0;

    c->frames++;
    for (i = 0; i < n; i++) {
        HSD_JObj* g;

        if ((jobj[i]->flags & JOBJ_JOINT) != JOBJ_EFFECTOR || (g = goal_of(jobj[i])) == NULL) {
            continue;
        }
        for (k = 0; k < n; k++) {
            if (jobj[k] == g) {
                float a[3] = { mtx[i * 12 + 3], mtx[i * 12 + 7], mtx[i * 12 + 11] };
                float b[3] = { mtx[k * 12 + 3], mtx[k * 12 + 7], mtx[k * 12 + 11] };
                float d = dist3(a, b);

                targets++;
                if (d > c->max_gap) {
                    c->max_gap = d;
                    c->gap_set = set;
                    c->gap_frame = frame;
                    c->gap_joint = i;
                }
                break;
            }
        }
    }
    c->targets = targets;
    if (n == DM_JOINTS) {
        float s[3] = { mtx[88 * 12 + 3], mtx[88 * 12 + 7], mtx[88 * 12 + 11] };
        float loc[3] = { mtx[144 * 12 + 3], mtx[144 * 12 + 7], mtx[144 * 12 + 11] };
        float g[3];

        if (set == 0 && frame == 0) {
            m34_inv_point(&mtx[87 * 12], s, c->grip);
            c->have_grip = 1;
        }
        if (!c->have_grip) {
            return;
        }
        m34_point(&mtx[87 * 12], c->grip, g);
        if (set != 1) {
            if (dist3(s, g) > c->in_hand) {
                c->in_hand = dist3(s, g);
            }
        } else {
            int on = dist3(s, loc) < 1e-4f && dist3(s, g) > 1e-3f;

            if (frame == 0) {
                c->handoff[0] = dist3(loc, g);
            }
            /* the throw: from frame 0 to the catch (the set's last frames switch the constraint on again for its loop) */
            if (c->catch_frame == 0) {
                if (on) {
                    c->on_locator++;
                    c->last_on = frame;
                } else if (frame > 0 && frame == c->last_on + 1) {
                    c->catch_frame = frame;
                    c->handoff[1] = dist3(loc, g); /* the first frame back in the hand */
                }
            }
        }
    }
}

int port_selftest_ik(void)
{
    const char* list = getenv("PORT_DUMP_JOINTS");
    const char* dir = getenv("PORT_DUMP_JOINTS_DIR");
    ModelSlot* m;
    char what[256];

    failures = 0;
    if (list != NULL && *list != '\0') {
        dump_members(list, dir != NULL && *dir != '\0' ? dir : ".");
    }

    m = load_member(DM_MEMBER);
    check(m != NULL, "Dark Magician (MONSTER.MRG member 24) loads through model_load");
    if (m != NULL) {
        IkCtx c;
        int n = count_joints(m->jobj->child, 0, 0);

        memset(&c, 0, sizeof(c));
        check(n == DM_JOINTS, "Dark Magician: 145 joints in draw order");
        run_sets(m, n, ik_frame, &c);
        snprintf(what, sizeof(what),
                 "Dark Magician, %d frames of all sets: the %d constrained IK targets land on their goal joints (largest gap %.5f, set %d frame %d joint %d)",
                 c.frames, c.targets, c.max_gap, c.gap_set, c.gap_frame, c.gap_joint);
        check(c.frames > 700 && c.targets == 6 && c.max_gap < 0.01f, what);
        snprintf(what, sizeof(what),
                 "Dark Magician sets 0, 2-4: the staff (joint 88) stays in the hand (largest distance from the grip %.5f)", c.in_hand);
        check(c.have_grip && c.in_hand < 0.01f, what);
        /* Set 1 throws the staff: its position constraint (RObj, REFTYPE_JOBJ type 1) to the hidden locator 144 is switched on by
           the set's RObj animation, and the locator was animated to leave the grip point and come back to it. The hand is placed
           by the staff-arm IK chain 84/85 (target 91 on goal 131, which hangs below the constrained locators 127-129), so the
           locator meeting the grip at both hand-overs checks the whole arm solve against the animation's own data. */
        snprintf(what, sizeof(what),
                 "Dark Magician set 1: the staff rides the locator for %d frames (caught at frame %d) and meets the hand at both hand-overs (%.4f, %.4f)",
                 c.on_locator, c.catch_frame, c.handoff[0], c.handoff[1]);
        check(c.on_locator > 90 && c.catch_frame > 100 && c.catch_frame < 115 && c.handoff[0] < 0.01f && c.handoff[1] < 0.01f, what);
    }
    return failures;
}
