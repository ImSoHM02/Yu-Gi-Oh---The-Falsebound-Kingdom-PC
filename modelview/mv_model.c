/*
 * Model viewer and extractor: loading a model archive (the port's converter) and drawing it with the game's own HSD library.
 *
 * Loading is what the port does at game load (port/src/model_host.c): validate the header, convert the object graph of the
 * public symbol scene_data to host layout with the generated type descriptors, keep the big-endian raw buffer for the display
 * lists, vertex arrays and texels. Drawing is what the game's model code does (src/game/model.c fn_8009AE68 builds the joint
 * tree, fn_80098308 attaches an animation set, fn_8009927C draws with HSD_JObjDispAll), reduced to a camera, two lights and
 * the joint tree; no game scene, no model slots.
 */
#include "mv_model_priv.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <dolphin/gx.h>
#include <dolphin/gx/GXAurora.h>
#include <game/model.h>
#include <sysdolphin/baselib/aobj.h>
#include <sysdolphin/baselib/cobj.h>
#include <sysdolphin/baselib/initialize.h>
#include <sysdolphin/baselib/jobj.h>
#include <sysdolphin/baselib/lobj.h>
#include <sysdolphin/baselib/object.h>
#include <sysdolphin/baselib/state.h>
#include <sysdolphin/baselib/wobj.h>

#include "dat_types_gen.h"

static uint32_t be32(const uint8_t* p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

/* ---- the longest frame of each animation set (src/game/model.c fn_8009AF68) ----------------------------------------- */

static void len_joint(const HSD_AnimJoint* j, float* max)
{
    if (j->aobjdesc != NULL && *max < j->aobjdesc->end_frame) {
        *max = j->aobjdesc->end_frame;
    }
    for (j = j->child; j != NULL; j = j->next) {
        len_joint(j, max);
    }
}

static void len_aobj(const HSD_AObjDesc* a, float* max)
{
    if (a != NULL && *max < a->end_frame) {
        *max = a->end_frame;
    }
}

static void len_mat(const HSD_MatAnimJoint* j, float* max)
{
    const HSD_MatAnim* mat;

    for (mat = j->matanim; mat != NULL; mat = mat->next) {
        if (mat->aobjdesc != NULL) {
            len_aobj(mat->aobjdesc, max);
        } else if (mat->texanim != NULL) {
            const HSD_TexAnim* t;

            for (t = mat->texanim; t != NULL; t = t->next) {
                len_aobj(t->aobjdesc, max);
            }
        } else if (mat->renderanim != NULL) {
            const HSD_ChanAnim* c;
            const HSD_TevRegAnim* r;

            if (mat->renderanim->chananim != NULL) {
                for (c = mat->renderanim->chananim; c != NULL; c = c->next) {
                    len_aobj(c->aobjdesc, max);
                }
            } else if (mat->renderanim->reganim != NULL) {
                for (r = mat->renderanim->reganim; r != NULL; r = r->next) {
                    len_aobj(r->aobjdesc, max);
                }
            }
        }
    }
    for (j = j->child; j != NULL; j = j->next) {
        len_mat(j, max);
    }
}

static void len_shape(const HSD_ShapeAnimJoint* j, float* max)
{
    const HSD_ShapeAnimDObj* d;

    for (d = j->shapeanimdobj; d != NULL; d = d->next) {
        const HSD_ShapeAnim* s;

        for (s = d->shapeanim; s != NULL; s = s->next) {
            len_aobj(s->aobjdesc, max);
        }
    }
    for (j = j->child; j != NULL; j = j->next) {
        len_shape(j, max);
    }
}

static void measure_anims(MvModel* m)
{
    int i, j;

    memset(m->anim_len, 0, sizeof(m->anim_len));
    if (m->scene->models == NULL) {
        return;
    }
    for (i = 0; m->scene->models[i] != NULL; i++) {
        const ModelSetDesc* d = m->scene->models[i];

        for (j = 0; d->anim != NULL && d->anim[j] != NULL && j < MV_MAX_SETS; j++) {
            float len = 0;

            len_joint(d->anim[j], &len);
            if (m->anim_len[j] < (int)len) {
                m->anim_len[j] = (int)len;
            }
        }
        for (j = 0; d->matanim != NULL && d->matanim[j] != NULL && j < MV_MAX_SETS; j++) {
            float len = 0;

            len_mat(d->matanim[j], &len);
            if (m->anim_len[j] < (int)len) {
                m->anim_len[j] = (int)len;
            }
        }
        for (j = 0; d->shapeanim != NULL && d->shapeanim[j] != NULL && j < MV_MAX_SETS; j++) {
            float len = 0;

            len_shape(d->shapeanim[j], &len);
            if (m->anim_len[j] < (int)len) {
                m->anim_len[j] = (int)len;
            }
        }
    }
}

/* ---- loading -------------------------------------------------------------------------------------------------------- */

static void set_err(char* err, int n, const char* what)
{
    if (err != NULL && n > 0) {
        snprintf(err, (size_t)n, "%s", what);
    }
}

MvModel* mv_model_load(MvDisc* disc, const MvEntry* e, char* err, int err_size)
{
    MvModel* m;
    uint32_t fsize, data_size, nb_reloc, nb_public, nb_extern;
    uint64_t tables;
    uint32_t root;
    int64_t got;
    const DatStats* st;
    char msg[200];

    if (e->kind != MV_KIND_MODEL) {
        set_err(err, err_size, "not a model entry");
        return NULL;
    }
    m = (MvModel*)calloc(1, sizeof(*m));
    m->entry = *e;
    m->raw = (uint8_t*)calloc(1, (size_t)e->size + 64);
    got = mv_disc_read(disc, e->path, e->offset, m->raw, e->size);
    if (got < 0x20) {
        set_err(err, err_size, "cannot read the archive from the disc");
        goto fail;
    }
    fsize = be32(m->raw);
    data_size = be32(m->raw + 4);
    nb_reloc = be32(m->raw + 8);
    nb_public = be32(m->raw + 12);
    nb_extern = be32(m->raw + 16);
    tables = 0x20ull + data_size + (uint64_t)nb_reloc * 4 + (uint64_t)nb_public * 8 + (uint64_t)nb_extern * 8;
    if (fsize < 0x20 || fsize > e->size || fsize > (uint64_t)got || tables > fsize) {
        snprintf(msg, sizeof(msg), "not an HSD archive (header says %u bytes, the slot has %u)", (unsigned)fsize, (unsigned)e->size);
        set_err(err, err_size, msg);
        goto fail;
    }
    m->raw_size = fsize;
    m->ctx = dat_open(m->raw, fsize, 0);
    if (m->ctx == NULL) {
        set_err(err, err_size, "the converter rejected the archive header");
        goto fail;
    }
    root = dat_public(m->ctx, "scene_data");
    m->scene = root != 0xFFFFFFFFu ? (SceneData*)dat_convert_root(m->ctx, &T_SceneData, root) : NULL;
    if (m->scene == NULL) {
        set_err(err, err_size, "the archive has no scene_data");
        goto fail;
    }
    st = dat_stats(m->ctx);
    if (st->unrelocated_ptr != 0 || st->relocated_scalar != 0 || st->reached_twice_as_different_type != 0) {
        snprintf(msg, sizeof(msg), "descriptors disagree with the data (%u unrelocated, %u relocated scalars, %u retyped)",
                 (unsigned)st->unrelocated_ptr, (unsigned)st->relocated_scalar, (unsigned)st->reached_twice_as_different_type);
        set_err(err, err_size, msg);
        goto fail;
    }
    dat_trim(m->ctx);
    measure_anims(m);
    m->sc = mv_scene_build(m->scene);
    {
        MvModelInfo* in = &m->info;

        in->n_sets = m->sc->n_sets;
        in->joints = m->sc->n_nodes;
        in->dobjs = m->sc->n_dobjs;
        in->pobjs = m->sc->n_pobjs;
        in->mobjs = m->sc->n_mobjs;
        in->tobjs = m->sc->n_tobjs;
        in->envelope_pobjs = m->sc->n_envelope_pobjs;
        in->shape_pobjs = m->sc->n_shape_pobjs;
        in->textures = m->sc->n_texs;
        in->has_camera = m->scene->camera != NULL;
        in->has_fog = m->scene->fog != NULL;
        if (m->scene->lights != NULL) {
            while (m->scene->lights[in->n_lights] != NULL) {
                in->n_lights++;
            }
        }
        in->raw_size = fsize;
        memcpy(in->bmin, m->sc->bmin, sizeof(in->bmin));
        memcpy(in->bmax, m->sc->bmax, sizeof(in->bmax));
    }
    m->cur_set = -2;
    return m;
fail:
    mv_model_free(m);
    return NULL;
}

void mv_model_free(MvModel* m)
{
    if (m == NULL) {
        return;
    }
    if (m->root != NULL) {
        HSD_JObjRemoveAll(m->root);
    }
    mv_scene_free(m->sc);
    if (m->ctx != NULL) {
        dat_close(m->ctx);
    }
    free(m->raw);
    free(m);
}

const MvEntry* mv_model_entry(const MvModel* m)
{
    return &m->entry;
}

void mv_model_anim_lengths(const MvModel* m, int lens[MV_MAX_SETS])
{
    memcpy(lens, m->anim_len, sizeof(m->anim_len));
}

const MvModelInfo* mv_model_info(const MvModel* m)
{
    return &m->info;
}

/* ---- HSD runtime ------------------------------------------------------------------------------------------------------ */

static HSD_CObj* g_cobj;
static HSD_LObj* g_ambient;
static HSD_LObj* g_sun;
static HSD_LightDesc g_ambient_desc, g_sun_desc;
static HSD_WObjDesc g_eye_desc, g_interest_desc, g_sun_pos_desc;
static HSD_CameraDescPerspective g_cam_desc;
static int g_gfx_ready;

int mv_gfx_init(void)
{
    if (g_gfx_ready) {
        return 1;
    }
    AuroraSetViewportPolicy(AURORA_VIEWPORT_NATIVE);
    HSD_SetInitParameter(HSD_INIT_AUDIO_HEAP_SIZE, 0);
    HSD_InitComponent();
    g_eye_desc.pos.x = 0;
    g_eye_desc.pos.y = 0;
    g_eye_desc.pos.z = 300;
    g_interest_desc.pos.x = g_interest_desc.pos.y = g_interest_desc.pos.z = 0;
    g_cam_desc.projection_type = PROJ_PERSPECTIVE;
    g_cam_desc.viewport.xmin = 0;
    g_cam_desc.viewport.xmax = 640;
    g_cam_desc.viewport.ymin = 0;
    g_cam_desc.viewport.ymax = 480;
    g_cam_desc.scissor.left = 0;
    g_cam_desc.scissor.right = 640;
    g_cam_desc.scissor.top = 0;
    g_cam_desc.scissor.bottom = 480;
    g_cam_desc.eyepos = &g_eye_desc;
    g_cam_desc.interest = &g_interest_desc;
    g_cam_desc.roll = 0;
    g_cam_desc.up_vector = NULL;
    g_cam_desc.nnear = 1.0f;
    g_cam_desc.ffar = 100000.0f;
    g_cam_desc.fov = 45.0f;
    g_cam_desc.aspect = 4.0f / 3.0f;
    g_cobj = HSD_CObjLoadDesc((HSD_CObjDesc*)&g_cam_desc);
    g_ambient_desc.flags = LOBJ_AMBIENT | 4;
    g_ambient_desc.color.r = g_ambient_desc.color.g = g_ambient_desc.color.b = 0x60;
    g_ambient_desc.color.a = 0xFF;
    g_ambient = HSD_LObjLoadDesc(&g_ambient_desc);
    g_sun_pos_desc.pos.x = 1000.0f;
    g_sun_pos_desc.pos.y = 2000.0f;
    g_sun_pos_desc.pos.z = 1000.0f;
    g_sun_desc.flags = LOBJ_INFINITE | 0xC;
    g_sun_desc.color.r = g_sun_desc.color.g = g_sun_desc.color.b = 0xC0;
    g_sun_desc.color.a = 0xFF;
    g_sun_desc.position = &g_sun_pos_desc;
    g_sun = HSD_LObjLoadDesc(&g_sun_desc);
    g_gfx_ready = g_cobj != NULL && g_ambient != NULL && g_sun != NULL;
    return g_gfx_ready;
}

int mv_model_build(MvModel* m)
{
    HSD_JObj* root;
    int i;

    if (m->root != NULL) {
        HSD_JObjRemoveAll(m->root);
        m->root = NULL;
    }
    if (m->scene->models == NULL) {
        return 0;
    }
    root = HSD_JObjAlloc();
    if (root == NULL) {
        return 0;
    }
    for (i = 0; m->scene->models[i] != NULL; i++) {
        HSD_JObjAddChild(root, HSD_JObjLoadJoint(m->scene->models[i]->joint));
    }
    m->root = root;
    m->cur_set = -2;
    return 1;
}

/* HSD_ForeachAnim callback: args = { rewind, end, frame, rate } like src/game/model.c fn_800981DC (a negative value leaves it alone). */
static void anim_args(HSD_AObj* aobj, f32* args)
{
    f32 value;

    if (aobj == NULL) {
        return;
    }
    if (args[0] >= 0.0f) {
        aobj->rewind_frame = args[0];
    }
    if (args[1] >= 0.0f) {
        aobj->end_frame = args[1];
    }
    value = args[2];
    if (value >= 0.0f) {
        if (value > aobj->end_frame) {
            value = aobj->end_frame;
        }
        HSD_AObjReqAnim(aobj, value);
    }
    if (args[3] >= 0.0f) {
        aobj->framerate = args[3];
    }
}

/* Attaches animation set `set` of every model set to the joint tree (fn_80098308). */
static int attach_set(MvModel* m, int set)
{
    HSD_JObj* cur = m->root != NULL ? m->root->child : NULL;
    int i, found = 0;

    for (i = 0; m->scene->models[i] != NULL; i++) {
        const ModelSetDesc* d = m->scene->models[i];
        int na = 0, nm = 0, ns = 0;

        if (d->anim != NULL) {
            for (; na <= set && d->anim[na] != NULL; na++) {
            }
        }
        if (d->matanim != NULL) {
            for (; nm <= set && d->matanim[nm] != NULL; nm++) {
            }
        }
        if (d->shapeanim != NULL) {
            for (; ns <= set && d->shapeanim[ns] != NULL; ns++) {
            }
        }
        if (na > set || nm > set || ns > set) {
            HSD_JObjAddAnimAll(cur, na > set ? d->anim[set] : NULL, nm > set ? d->matanim[set] : NULL, ns > set ? d->shapeanim[set] : NULL);
            found = 1;
        }
        cur = cur != NULL ? cur->child : NULL;
    }
    return found;
}

void mv_model_pose(MvModel* m, int set, float frame)
{
    f32 args[4];

    if (m->root == NULL) {
        return;
    }
    if (set != m->cur_set) {
        if (set < 0 || set >= MV_MAX_SETS || m->anim_len[set] == 0) {
            if (m->cur_set >= 0) {
                mv_model_build(m); /* back to the rest pose of the file */
            }
            m->cur_set = -1;
            return;
        }
        if (m->cur_set >= 0) {
            mv_model_build(m);
        }
        if (!attach_set(m, set)) {
            m->cur_set = -1;
            return;
        }
        m->cur_set = set;
    }
    if (m->cur_set < 0) {
        return;
    }
    args[0] = 0.0f;
    args[1] = -1.0f;
    args[2] = frame;
    args[3] = 0.0f; /* the viewer sets the frame itself: no automatic advance */
    HSD_ForeachAnim(m->root, JOBJ_TYPE, ALL_TYPE_MASK, anim_args, AOBJ_ARG_AV, args);
    HSD_JObjAnimAll(m->root);
}

/* ---- check of the exporter's rest-pose world matrices against HSD's own ---------------------------------------------------- */

static void check_tree(const HSD_JObj* j, const MvScene* sc, int* idx, float* worst, int* worst_node, int dup_root)
{
    for (; j != NULL; j = dup_root ? NULL : j->next) {
        int i = *idx, r, c;

        if (i >= sc->n_nodes) {
            return;
        }
        if (!sc->nodes[i].dup) {
            HSD_JObjSetupMatrix((HSD_JObj*)j);
            for (r = 0; r < 3; r++) {
                for (c = 0; c < 4; c++) {
                    float d = fabsf(j->mtx[r][c] - sc->nodes[i].world[c * 4 + r]);

                    if (d > *worst) {
                        *worst = d;
                        *worst_node = i;
                    }
                }
            }
        }
        (*idx)++;
        if (j->flags & JOBJ_INSTANCE) {
            if (*idx < sc->n_nodes && sc->nodes[*idx].dup_root && sc->nodes[*idx].parent == i) {
                check_tree(j->child, sc, idx, worst, worst_node, 1);
            }
        } else {
            check_tree(j->child, sc, idx, worst, worst_node, 0);
        }
    }
}

float mv_model_check_world(MvModel* m, int* worst_node)
{
    int idx = 0;
    float worst = 0;

    *worst_node = -1;
    if (m->root == NULL && !mv_model_build(m)) {
        return -1.0f;
    }
    check_tree(m->root->child, m->sc, &idx, &worst, worst_node, 0);
    return worst;
}

/* ---- baking for export ------------------------------------------------------------------------------------------------ */

static void sample_tree(const HSD_JObj* j, float* out, int* idx, const MvScene* sc, int dup_root)
{
    for (; j != NULL; j = dup_root ? NULL : j->next) {
        float* o;
        float e[3], cx, sx, cy, sy, cz, sz;
        int self = *idx;

        if (self >= sc->n_nodes) {
            return;
        }
        o = out + (size_t)self * 10;
        if (dup_root) { /* the copy of an instance's tree takes the instance's place (mv_scene.c) */
            o[0] = o[1] = o[2] = 0.0f;
            o[3] = o[4] = o[5] = 0.0f;
            o[6] = 1.0f;
            o[7] = o[8] = o[9] = 1.0f;
        } else {
            o[0] = j->translate.x;
            o[1] = j->translate.y;
            o[2] = j->translate.z;
            if (j->flags & JOBJ_USE_QUATERNION) {
                o[3] = j->rotate.x;
                o[4] = j->rotate.y;
                o[5] = j->rotate.z;
                o[6] = j->rotate.w;
            } else {
                e[0] = j->rotate.x * 0.5f;
                e[1] = j->rotate.y * 0.5f;
                e[2] = j->rotate.z * 0.5f;
                cx = cosf(e[0]); sx = sinf(e[0]);
                cy = cosf(e[1]); sy = sinf(e[1]);
                cz = cosf(e[2]); sz = sinf(e[2]);
                o[6] = cz * cy * cx + sz * sy * sx;
                o[3] = cz * cy * sx - sz * sy * cx;
                o[4] = cz * sy * cx + sz * cy * sx;
                o[5] = sz * cy * cx - cz * sy * sx;
            }
            o[7] = j->scale.x;
            o[8] = j->scale.y;
            o[9] = j->scale.z;
        }
        (*idx)++;
        if (j->flags & JOBJ_INSTANCE) {
            if (*idx < sc->n_nodes && sc->nodes[*idx].dup_root && sc->nodes[*idx].parent == self) {
                sample_tree(j->child, out, idx, sc, 1);
            }
        } else {
            sample_tree(j->child, out, idx, sc, 0);
        }
    }
}

MvAnimClip* mv_model_bake(MvModel* m, int fps, int* n_clips)
{
    MvAnimClip* clips = NULL;
    int n = 0, set, i, s;
    int nodes = m->sc->n_nodes;

    *n_clips = 0;
    if (m->root == NULL && !mv_model_build(m)) {
        return NULL;
    }
    for (set = 0; set < MV_MAX_SETS; set++) {
        MvAnimClip* c;
        int frames;
        float last[4] = { 0 };

        if (m->anim_len[set] <= 0) {
            continue;
        }
        frames = (int)ceilf((float)m->anim_len[set] * (float)fps / 30.0f) + 1;
        clips = (MvAnimClip*)realloc(clips, (size_t)(n + 1) * sizeof(MvAnimClip));
        c = &clips[n++];
        c->set = set;
        c->n_frames = frames;
        c->fps = (float)fps;
        c->trs = (float*)calloc((size_t)frames * (size_t)nodes, 10 * sizeof(float));
        m->cur_set = -2;
        for (s = 0; s < frames; s++) {
            float game_frame = (float)s * 30.0f / (float)fps;
            int idx = 0;

            if (game_frame > (float)m->anim_len[set]) {
                game_frame = (float)m->anim_len[set];
            }
            mv_model_pose(m, set, game_frame);
            if (m->cur_set != set) {
                break;
            }
            sample_tree(m->root->child, c->trs + (size_t)s * (size_t)nodes * 10, &idx, m->sc, 0);
        }
        /* keep quaternions on one side of the sphere from sample to sample (glTF interpolates linearly in the sign it is given) */
        for (i = 0; i < nodes; i++) {
            for (s = 0; s < frames; s++) {
                float* q = c->trs + ((size_t)s * (size_t)nodes + (size_t)i) * 10 + 3;
                float len = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);

                if (len > 0) {
                    q[0] /= len; q[1] /= len; q[2] /= len; q[3] /= len;
                }
                if (s > 0 && last[0] * q[0] + last[1] * q[1] + last[2] * q[2] + last[3] * q[3] < 0) {
                    q[0] = -q[0]; q[1] = -q[1]; q[2] = -q[2]; q[3] = -q[3];
                }
                memcpy(last, q, sizeof(last));
            }
        }
    }
    mv_model_build(m); /* leave the tree at its rest pose */
    *n_clips = n;
    return clips;
}

void mv_anim_clips_free(MvAnimClip* c, int n)
{
    int i;

    for (i = 0; c != NULL && i < n; i++) {
        free(c[i].trs);
    }
    free(c);
}

/* ---- drawing ---------------------------------------------------------------------------------------------------------- */

static void orbit_eye(const MvView* v, Vec3* eye, Vec3* target)
{
    float cp = cosf(v->pitch), sp = sinf(v->pitch);

    target->x = v->target[0];
    target->y = v->target[1];
    target->z = v->target[2];
    eye->x = target->x + v->dist * cp * sinf(v->yaw);
    eye->y = target->y + v->dist * sp;
    eye->z = target->z + v->dist * cp * cosf(v->yaw);
}

static int setup_camera(const MvView* v)
{
    Vec3 eye, target;
    HSD_RectS16 vp;
    float aspect = v->vp_h > 0 ? (float)v->vp_w / (float)v->vp_h : 1.0f;
    float radius = v->dist;

    if (!g_gfx_ready || v->vp_w <= 0 || v->vp_h <= 0) {
        return 0;
    }
    orbit_eye(v, &eye, &target);
    HSD_CObjSetEyePosition(g_cobj, &eye);
    HSD_CObjSetInterest(g_cobj, &target);
    HSD_CObjSetPerspective(g_cobj, v->fov_deg, aspect);
    HSD_CObjSetNear(g_cobj, radius > 20.0f ? radius * 0.01f : 0.2f);
    HSD_CObjSetFar(g_cobj, radius * 200.0f + 1000.0f);
    vp.xmin = (s16)v->vp_x;
    vp.xmax = (s16)(v->vp_x + v->vp_w);
    vp.ymin = (s16)v->vp_y;
    vp.ymax = (s16)(v->vp_y + v->vp_h);
    HSD_CObjSetViewport(g_cobj, &vp);
    HSD_CObjSetScissorx4(g_cobj, (u16)vp.xmin, (u16)vp.xmax, (u16)vp.ymin, (u16)vp.ymax);
    return 1;
}

void mv_draw_clear(const MvView* v)
{
    GXColor c;

    c.r = (u8)(v->bg[0] * 255.0f);
    c.g = (u8)(v->bg[1] * 255.0f);
    c.b = (u8)(v->bg[2] * 255.0f);
    c.a = 255;
    GXSetCopyClear(c, 0xFFFFFF);
}

static void draw_grid(const MvView* v)
{
    Mtx view;
    int i, n = 10;
    float step = v->dist * 0.1f, ext, y = 0.0f;
    float magnitude = 1.0f;

    /* round the step to a 1-2-5 value so the lines mean something */
    while (step > 10.0f * magnitude) {
        magnitude *= 10.0f;
    }
    step = step > 5.0f * magnitude ? 10.0f * magnitude : (step > 2.0f * magnitude ? 5.0f * magnitude : (step > magnitude ? 2.0f * magnitude : magnitude));
    ext = step * (float)n;
    HSD_CObjGetViewingMtx(g_cobj, view);
    GXLoadPosMtxImm(view, GX_PNMTX0);
    GXSetCurrentMtx(GX_PNMTX0);
    GXSetNumChans(1);
    GXSetChanCtrl(GX_COLOR0A0, GX_DISABLE, GX_SRC_REG, GX_SRC_VTX, GX_LIGHT_NULL, GX_DF_NONE, GX_AF_NONE);
    GXSetNumTexGens(0);
    GXSetNumTevStages(1);
    GXSetTevOrder(GX_TEVSTAGE0, GX_TEXCOORD_NULL, GX_TEXMAP_NULL, GX_COLOR0A0);
    GXSetTevOp(GX_TEVSTAGE0, GX_PASSCLR);
    GXSetBlendMode(GX_BM_BLEND, GX_BL_SRCALPHA, GX_BL_INVSRCALPHA, GX_LO_CLEAR);
    GXSetZMode(GX_TRUE, GX_LEQUAL, GX_TRUE);
    GXSetCullMode(GX_CULL_NONE);
    GXClearVtxDesc();
    GXSetVtxDesc(GX_VA_POS, GX_DIRECT);
    GXSetVtxDesc(GX_VA_CLR0, GX_DIRECT);
    GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_POS, GX_POS_XYZ, GX_F32, 0);
    GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_CLR0, GX_CLR_RGBA, GX_RGBA8, 0);
    GXSetLineWidth(6, GX_TO_ZERO);
    GXBegin(GX_LINES, GX_VTXFMT0, (u16)((n * 2 + 1) * 4));
    for (i = -n; i <= n; i++) {
        u8 a = i == 0 ? 200 : 90;
        u8 g = i == 0 ? 190 : 150;

        GXPosition3f32(-ext, y, step * (float)i);
        GXColor4u8(g, g, g, a);
        GXPosition3f32(ext, y, step * (float)i);
        GXColor4u8(g, g, g, a);
        GXPosition3f32(step * (float)i, y, -ext);
        GXColor4u8(g, g, g, a);
        GXPosition3f32(step * (float)i, y, ext);
        GXColor4u8(g, g, g, a);
    }
}

void mv_model_draw(MvModel* m, const MvView* v)
{
    Vec3 lp;

    static int dbg_frames;
    int dbg = dbg_frames < 3 && getenv("MV_DEBUG") != NULL;

    if (!setup_camera(v)) {
        if (dbg) printf("[mv] setup_camera failed (gfx %d, vp %dx%d)\n", g_gfx_ready, v->vp_w, v->vp_h);
        return;
    }
    mv_draw_clear(v);
    if (!HSD_CObjSetCurrent(g_cobj)) {
        if (dbg) printf("[mv] HSD_CObjSetCurrent failed\n");
        return;
    }
    if (dbg) {
        Vec3 e, t;
        Scissor sc;
        HSD_RectF32 vf;

        HSD_CObjGetScissor(g_cobj, &sc);
        HSD_CObjGetViewportf(g_cobj, &vf);
        printf("[mv] cobj scissor l%u r%u t%u b%u viewport x %.1f..%.1f y %.1f..%.1f\n", sc.left, sc.right, sc.top, sc.bottom, vf.xmin, vf.xmax, vf.ymin, vf.ymax);
        orbit_eye(v, &e, &t);
        printf("[mv] frame %d: vp %d,%d %dx%d eye %.1f %.1f %.1f target %.1f %.1f %.1f dist %.1f root %p\n", dbg_frames, v->vp_x, v->vp_y, v->vp_w, v->vp_h,
               e.x, e.y, e.z, t.x, t.y, t.z, v->dist, m != NULL ? (void*)m->root : NULL);
        dbg_frames++;
    }
    /* lights: the sun follows the camera (or stays), the ambient light is what is not lit */
    {
        float yaw = v->light_yaw + (v->light_follows_camera ? v->yaw : 0.0f);
        float cp = cosf(v->light_pitch);
        GXColor c;
        u8 amb = (u8)(fminf(v->light_ambient, 1.0f) * 255.0f), dif = (u8)(fminf(v->light_diffuse, 1.0f) * 255.0f);

        lp.x = 1000.0f * cp * sinf(yaw);
        lp.y = 1000.0f * sinf(v->light_pitch);
        lp.z = 1000.0f * cp * cosf(yaw);
        HSD_LObjSetPosition(g_sun, &lp);
        c.r = c.g = c.b = dif;
        c.a = 255;
        HSD_LObjSetColor(g_sun, c);
        c.r = c.g = c.b = v->lighting ? amb : 255;
        HSD_LObjSetColor(g_ambient, c);
    }
    HSD_LObjDeleteCurrentAll(NULL);
    HSD_LObjAddCurrent(g_ambient);
    if (v->lighting) {
        HSD_LObjAddCurrent(g_sun);
    }
    HSD_LObjSetupInit(HSD_CObjGetCurrent());
    if (v->grid) {
        draw_grid(v);
        HSD_StateInvalidate(-1);
    }
    if (m != NULL && m->root != NULL) {
        HSD_JObjDispAll(m->root, NULL, 5, 0);
        if (v->show_xlu) {
            HSD_JObjDispAll(m->root, NULL, 2, 0);
        }
    }
    HSD_LObjDeleteCurrentAll(NULL);
    HSD_LObjSetupInit(HSD_CObjGetCurrent());
    HSD_CObjEndCurrent();
}
