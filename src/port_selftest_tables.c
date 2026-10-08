/*
 * Self test of the host-layout arena and stage tables (--selftest, called from port_selftest.c): static_tables.c
 * rebuilds ArenaDef[20] and StageDef[27] from the big-endian words of card_tables.c, and card_data_host.c hands the
 * game pointers into the copies. The checks are the invariants the readers rely on (model ids, light types, finite
 * positions, fog ranges, the camera paths), which a field read at the wrong width or byte order breaks at once, and
 * a few values taken straight from the raw words of the table (a placement's flags bytes, the light set of arena 0).
 * PORT_TRACE_TABLES=1 prints the converted placements and lights of every record.
 */
#include "port_loop.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <game/card_data.h>
#include <game/model.h>

/* Same layout as effect.c's ArenaLight / ArenaEnv (the decomp declares them privately). */
typedef struct TLight {
    uint8_t flags;
    uint8_t color[4];
    uint8_t pad5[3];
    float pos[3];
    float interest[3];
    uint32_t desc[6];
} TLight;

typedef struct TEnv {
    uint8_t fog_type;
    uint8_t fog_color[4];
    uint8_t pad5[3];
    float fog_start;
    float fog_end;
    TLight light[8];
} TEnv;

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

static int env_ok(const TEnv* e, int* lights)
{
    int i;

    /* fog_type is a GXFogType (0 = none, 2 to 7 perspective, 0xA to 0xF orthographic) */
    if (e->fog_type > 0xF || !sane_f(e->fog_start, 1e7f) || !sane_f(e->fog_end, 1e7f)) {
        return 0;
    }
    if (e->fog_type != 0 && e->fog_start > e->fog_end) {
        return 0;
    }
    for (i = 0; i < 8; i++) {
        const TLight* l = &e->light[i];
        int type = l->flags >> 4;
        int k;

        if (type > 6) {
            return 0;
        }
        if (type != 0) {
            (*lights)++;
        }
        if (type >= 2) {
            for (k = 0; k < 3; k++) {
                if (!sane_f(l->pos[k], 1e7f) || (type >= 5 && !sane_f(l->interest[k], 1e7f))) {
                    return 0;
                }
            }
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
    port_static_tables_init();
    for (i = 0; i < 20; i++) {
        const ArenaDef* a = (const ArenaDef*)fn_800A592C(i);
        const TEnv* env = (const TEnv*)a->env;
        int k;
        int ok = placements_ok(a->place);

        for (k = 0; k < MODEL_PLACEMENTS; k++) {
            placed += a->place[k].model_id != MODEL_ID_NONE;
        }
        for (k = 0; k < 3; k++) {
            ok = ok && env_ok(&env[k], &lights);
        }
        for (k = 0; k < 10 * 3; k++) {
            ok = ok && sane_f(((const float*)a->cam_pos_a)[k * 3], 1e7f) && sane_f(((const float*)a->cam_pos_a)[k * 3 + 2], 1e7f);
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
                           a->place[k].flags_f, ((const uint32_t*)&a->place[k].joint_mask)[0],
                           ((const uint32_t*)&a->place[k].joint_mask)[1], ((const uint32_t*)&a->place[k].joint_mask)[2]);
                }
            }
            for (k = 0; k < 3; k++) {
                int l;

                printf("[tables]   story %d: fog %d (%02x%02x%02x%02x) %g..%g\n", k, env[k].fog_type, env[k].fog_color[0],
                       env[k].fog_color[1], env[k].fog_color[2], env[k].fog_color[3], env[k].fog_start, env[k].fog_end);
                for (l = 0; l < 8; l++) {
                    const TLight* t = &env[k].light[l];

                    if (t->flags >> 4) {
                        printf("[tables]     light %d: type %d flags %x color %02x%02x%02x%02x pos %g %g %g interest %g %g %g\n", l,
                               t->flags >> 4, t->flags & 15, t->color[0], t->color[1], t->color[2], t->color[3], t->pos[0],
                               t->pos[1], t->pos[2], t->interest[0], t->interest[1], t->interest[2]);
                    }
                }
            }
        }
        arena_bad += !ok;
    }
    for (i = 0; i < 27; i++) {
        const StageDef* s = (const StageDef*)fn_800A5900(i);
        const TEnv* env = (const TEnv*)s->env;
        int k;
        int ok = placements_ok(s->place);

        for (k = 0; k < 3; k++) {
            ok = ok && env_ok(&env[k], &lights);
        }
        if (trace || !ok) {
            printf("[tables] stage %d: %s, placements %s\n", i, ok ? "ok" : "BAD", placements_ok(s->place) ? "ok" : "BAD");
            for (k = 0; k < 3; k++) {
                int dummy = 0;
                int l;

                printf("[tables]   story %d: %s, fog %d (%02x%02x%02x%02x) %g..%g\n", k, env_ok(&env[k], &dummy) ? "ok" : "BAD",
                       env[k].fog_type, env[k].fog_color[0], env[k].fog_color[1], env[k].fog_color[2], env[k].fog_color[3],
                       env[k].fog_start, env[k].fog_end);
                for (l = 0; l < 8; l++) {
                    const TLight* t = &env[k].light[l];

                    if (t->flags >> 4) {
                        printf("[tables]     light %d: type %d flags %x color %02x%02x%02x%02x pos %g %g %g interest %g %g %g desc %08x %08x %08x\n",
                               l, t->flags >> 4, t->flags & 15, t->color[0], t->color[1], t->color[2], t->color[3], t->pos[0],
                               t->pos[1], t->pos[2], t->interest[0], t->interest[1], t->interest[2], t->desc[0], t->desc[1],
                               t->desc[2]);
                    }
                }
            }
        }
        stage_bad += !ok;
    }
    check(arena_bad == 0, "the 20 arena records read back sane (placements, three stories of fog and lights, camera paths)");
    check(stage_bad == 0, "the 27 stage records read back sane (placements, three stories of fog and lights)");
    check(placed > 20 && lights > 20, "and they hold scenery and lights at all");
    {
        /* From the raw words of card_tables.c: arena 0 placement 0 ends in 0x2BC0 (visibility 0x2B, render flags 0xC0). */
        const ArenaDef* a = (const ArenaDef*)fn_800A592C(0);

        check(a->place[0].flags_e == 0x2B && a->place[0].flags_f == 0xC0, "arena 0, placement 0: flag bytes 2B C0 as in the table's words");
    }
    check(fn_800A592C(20) == NULL && fn_800A5900(30) == NULL, "ids past the tables are refused");
    return failures;
}
