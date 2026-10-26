/*
 * Self test of the arena and stage tables (--selftest, called from port_selftest.c). The decomp defines them as typed
 * C data (src/game/card_tables.c: arena_defs is ArenaDef[20], stage_table is a StageTable with 27 StageDef records
 * and three empty ones; the types are in include/game/scene_def.h), so they are in host layout by construction. The
 * checks are the invariants the readers rely on (model ids, light types, finite positions, fog ranges, the camera
 * paths), which a field read at the wrong width or in the wrong byte order breaks at once, and a few values that were
 * taken straight from the console's bytes (a placement's flag bytes, the light set of arena 0, the size of the stage
 * table). PORT_TRACE_TABLES=1 prints the placements and lights of every record.
 */
#include "port_loop.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <game/card_data.h>
#include <game/model.h>
#include <game/scene_def.h>

static int failures;

static void check(int ok, const char* what)
{
    printf("[selftest] %s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) {
        failures++;
    }
}

static int sane_f(float v, float limit)
{
    return isfinite(v) && fabsf(v) <= limit;
}

static int sane_vec(const Vec* v, float limit)
{
    return sane_f(v->x, limit) && sane_f(v->y, limit) && sane_f(v->z, limit);
}

static int env_ok(const SceneEnv* e, int* lights)
{
    int i;

    /* fog_type is a GXFogType (0 = none, 2 to 7 perspective, 0xA to 0xF orthographic) */
    if (e->fog_type > 0xF || !sane_f(e->fog_start, 1e7f) || !sane_f(e->fog_end, 1e7f)) {
        return 0;
    }
    if (e->fog_type != 0 && e->fog_start > e->fog_end) {
        return 0;
    }
    for (i = 0; i < SCENE_LIGHTS; i++) {
        const SceneLight* l = &e->light[i];
        int type = l->flags >> 4;
        int k;

        if (type > 6) {
            return 0;
        }
        if (type != 0) {
            (*lights)++;
        }
        if (type >= 2 && !sane_vec(&l->pos, 1e7f)) {
            return 0;
        }
        if (type >= 5 && !sane_vec(&l->interest, 1e7f)) {
            return 0;
        }
        if (type >= 3) {
            for (k = 0; k < 6; k++) {
                float f;

                if (type == 3 && k > 2) {
                    break;
                }
                if (type == 5 && k > 4) {
                    break;
                }
                /* members that are f32: all of the attenuation and, for point and spot descriptions, the first/third/fourth */
                if ((type == 4 || type == 6) || k == 0 || (type == 3 && k == 1) || (type == 5 && (k == 0 || k == 2 || k == 3))) {
                    memcpy(&f, &l->desc[k], sizeof(f));
                    if (!sane_f(f, 1e7f)) {
                        return 0;
                    }
                }
            }
        }
    }
    return 1;
}

static void print_env(const SceneEnv* env)
{
    int k;

    for (k = 0; k < SCENE_STORIES; k++) {
        int l;

        printf("[tables]   story %d: fog %d (%02x%02x%02x%02x) %g..%g\n", k, env[k].fog_type, env[k].fog_color.r,
               env[k].fog_color.g, env[k].fog_color.b, env[k].fog_color.a, env[k].fog_start, env[k].fog_end);
        for (l = 0; l < SCENE_LIGHTS; l++) {
            const SceneLight* t = &env[k].light[l];

            if (t->flags >> 4) {
                printf("[tables]     light %d: type %d flags %x color %02x%02x%02x%02x pos %g %g %g interest %g %g %g desc %08x %08x %08x\n",
                       l, t->flags >> 4, t->flags & 15, t->color.r, t->color.g, t->color.b, t->color.a, t->pos.x, t->pos.y,
                       t->pos.z, t->interest.x, t->interest.y, t->interest.z, t->desc[0], t->desc[1], t->desc[2]);
            }
        }
    }
}

static int placements_ok(const ModelPlacement* p)
{
    int i;

    for (i = 0; i < MODEL_PLACEMENTS; i++) {
        /* Model ids are 100 * arena or stage + index (arena 14: 0x578...), 0x1F40 is in the last placement of every arena,
         * 0x270F (MODEL_ID_NONE) and 0x2710 mean unused. */
        if (p[i].model_id > 0x2710) {
            return 0;
        }
        if (abs(p[i].rot_deg[0]) > 3600 || abs(p[i].rot_deg[1]) > 3600 || abs(p[i].rot_deg[2]) > 3600) {
            return 0;
        }
    }
    return 1;
}

int port_selftest_tables(void)
{
    int arena_bad = 0;
    int stage_bad = 0;
    int lights = 0;
    int placed = 0;
    int i;
    int trace = getenv("PORT_TRACE_TABLES") != NULL;

    failures = 0;
    for (i = 0; i < ARENA_DEF_COUNT; i++) {
        const ArenaDef* a = arena_def_get(i);
        int k;
        int ok = placements_ok(a->place);

        for (k = 0; k < MODEL_PLACEMENTS; k++) {
            placed += a->place[k].model_id != MODEL_ID_NONE;
        }
        for (k = 0; k < SCENE_STORIES; k++) {
            ok = ok && env_ok(&a->env[k], &lights);
        }
        for (k = 0; k < 10 * 3; k++) {
            ok = ok && sane_vec(&a->cam_pos_a[k / 3][k % 3], 1e7f);
        }
        for (k = 0; k < 5; k++) {
            ok = ok && sane_vec(&a->cam_pos_b[k], 1e7f) && sane_vec(&a->cam_pos_c[k], 1e7f);
        }
        ok = ok && sane_f(a->cam_max, 1e7f);
        if (trace) {
            printf("[tables] arena %d: %s, cam_max %g, masks %04x %04x %04x %04x %04x\n", i, ok ? "ok" : "BAD", a->cam_max,
                   a->cursor_mask[0], a->cursor_mask[1], a->cursor_mask[2], a->cursor_mask_b, a->cursor_mask_c);
            for (k = 0; k < MODEL_PLACEMENTS; k++) {
                if (a->place[k].model_id != MODEL_ID_NONE) {
                    printf("[tables]   place %2d: model %04x pos %d %d %d rot %d %d %d flags %02x %02x joints %08x %08x %08x\n", k,
                           a->place[k].model_id, a->place[k].pos[0], a->place[k].pos[1], a->place[k].pos[2],
                           a->place[k].rot_deg[0], a->place[k].rot_deg[1], a->place[k].rot_deg[2], a->place[k].flags_e,
                           a->place[k].flags_f, a->place[k].joint_mask[0], a->place[k].joint_mask[1],
                           a->place[k].joint_mask[2]);
                }
            }
            print_env(a->env);
        }
        arena_bad += !ok;
    }
    for (i = 0; i < STAGE_DEF_COUNT; i++) {
        const StageDef* s = stage_def_get(i);
        int k;
        int ok = placements_ok(s->place);

        for (k = 0; k < SCENE_STORIES; k++) {
            ok = ok && env_ok(&s->env[k], &lights);
        }
        if (trace || !ok) {
            printf("[tables] stage %d: %s, placements %s\n", i, ok ? "ok" : "BAD", placements_ok(s->place) ? "ok" : "BAD");
            print_env(s->env);
        }
        stage_bad += !ok;
    }
    check(arena_bad == 0, "the 20 arena records read back sane (placements, three stories of fog and lights, camera paths)");
    check(stage_bad == 0, "the 27 stage records read back sane (placements, three stories of fog and lights)");
    check(placed > 20 && lights > 20, "and they hold scenery and lights at all");
    {
        /* The console's bytes: arena 0 placement 0 ends in 2B C0 (visibility 0x2B, render flags 0xC0), at offsets 0xE and 0xF. */
        const ArenaDef* a = arena_def_get(0);
        const unsigned char* raw = (const unsigned char*)a;

        check(a->place[0].flags_e == 0x2B && a->place[0].flags_f == 0xC0 && raw[0xE] == 0x2B && raw[0xF] == 0xC0,
              "arena 0, placement 0: flag bytes 2B C0 at their offsets");
        check(a->env[0].light[1].flags == 0x2B && a->env[0].light[1].pos.x == 1000.0f && a->env[0].light[1].pos.z == -500.0f,
              "arena 0, story 0, light 1: infinite light (flags 2B) at 1000, 2000, -500");
        check(stage_def_get(0)->place[0].model_id == 5000 && stage_def_get(0)->place[1].model_id == 5001,
              "stage record 0 starts with the model ids 5000, 5001");
    }
    {
        /* The table is one object of 0xE3D0 bytes: 27 stages, then three empty records up to the monster table. */
        int ok = sizeof(stage_table) == 0xE3D0 && (const void*)&stage_table.blank == (const void*)(&stage_table.stage[27]);
        int j;

        for (j = 0; j < BLANK_STAGE_DEF_COUNT; j++) {
            for (i = 0; i < MODEL_PLACEMENTS; i++) {
                ok = ok && stage_table.blank[j].place[i].model_id == MODEL_ID_NONE && stage_table.blank[j].place[i].flags == 7;
            }
            for (i = 0; i < SCENE_STORIES; i++) {
                ok = ok && stage_table.blank[j].env[i].fog_type == 0;
            }
        }
        check(ok, "the stage table is 27 stages plus three empty records");
    }
    check(arena_def_get(20) == NULL && stage_def_get(30) == NULL, "ids past the tables are refused");
    return failures;
}
