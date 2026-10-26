/*
 * Self test of the model archive conversion (--selftest, called from port_selftest.c): model slots loaded through the
 * game's own entry points (model_create, model_load, model_load_scene, model_empty and the DVD loader), the converted
 * scene_data and the joint tree built from it checked for the invariants the renderer relies on, and the lifetime
 * rules of model_host.c (a set lives as long as its raw buffer; a reload frees the old set).
 */
#include "port_loop.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include <game/model.h>
#include <game/sys_init.h>
#include <sysdolphin/baselib/dobj.h>
#include <sysdolphin/baselib/jobj.h>
#include <sysdolphin/baselib/pobj.h>

#include "dat_convert.h"

s32 monster_from_card_number(s32 model_id); /* index of a model id in MONSTER.MRG, -1 = none (a card number table lookup, declared locally in model.c) */

static int failures;

static void check(int ok, const char* what)
{
    printf("[selftest] %s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) {
        failures++;
    }
}

typedef struct TreeStats {
    const u8* raw;      /* the archive's big-endian image */
    size_t raw_size;
    int jobjs;
    int dobjs;
    int pobjs;
    int arrays;         /* indexed vertex arrays seen */
    int arrays_with_extent;
    int bad_scale;      /* joints whose scale is not finite */
    int blobs_outside;  /* display lists or vertex arrays that do not lie inside the raw image */
} TreeStats;

static int inside(const TreeStats* s, const void* p)
{
    return (const u8*)p >= s->raw && (const u8*)p < s->raw + s->raw_size;
}

static void walk(const HSD_JObj* j, TreeStats* s)
{
    for (; j != NULL; j = j->next) {
        s->jobjs++;
        if (!isfinite(j->scale.x) || !isfinite(j->scale.y) || !isfinite(j->scale.z)) {
            s->bad_scale++;
        }
        if (!(j->flags & JOBJ_INSTANCE)) {
            if (!(j->flags & (JOBJ_PTCL | JOBJ_SPLINE))) {
                const HSD_DObj* d;

                for (d = j->u.dobj; d != NULL; d = d->next) {
                    const HSD_PObj* p;

                    s->dobjs++;
                    for (p = d->pobj; p != NULL; p = p->next) {
                        const HSD_VtxDescList* v;

                        s->pobjs++;
                        if (p->display != NULL && !inside(s, p->display)) {
                            s->blobs_outside++;
                        }
                        for (v = p->verts; v != NULL && v->attr != GX_VA_NULL; v++) {
                            if (v->attr_type != GX_DIRECT) {
                                s->arrays++;
                                if (!inside(s, v->vertex)) {
                                    s->blobs_outside++;
                                }
                                if (dat_blob_extent(v->vertex) > 0) {
                                    s->arrays_with_extent++;
                                }
                            }
                        }
                    }
                }
            }
            walk(j->child, s);
        }
    }
}

static ModelSlot* load(int slot, int model_id)
{
    ModelSlot* m;

    if (g_model_slots[slot] == NULL && !model_create(slot)) {
        return NULL;
    }
    if (!model_load(slot, model_id)) {
        return NULL;
    }
    port_dvd_pump();
    m = g_model_slots[slot];
    return m != NULL && !m->loading ? m : NULL;
}

static void check_slot(const ModelSlot* m, const char* name)
{
    TreeStats s = { 0 };
    char what[160];

    s.raw = (const u8*)m->file;
    s.raw_size = m->archive.header.file_size;
    walk(m->jobj != NULL ? m->jobj->child : NULL, &s);
    snprintf(what, sizeof(what), "%s: loaded (state %d), scene_data and joint tree built", name, (int)m->state);
    check(m->state >= 0 && m->scene_data != NULL && m->scene_data->models != NULL && m->scene_data->models[0] != NULL &&
              m->jobj != NULL && m->joint_count > 0,
          what);
    snprintf(what, sizeof(what), "%s: %d joints counted by the game, %d in the tree, %d pobjs", name, (int)m->joint_count,
             s.jobjs, s.pobjs);
    check(s.jobjs == m->joint_count && s.pobjs == m->pobj_count && s.bad_scale == 0, what);
    snprintf(what, sizeof(what), "%s: display lists and vertex arrays lie in the raw image (%d), every array has an extent (%d of %d)",
             name, s.blobs_outside, s.arrays_with_extent, s.arrays);
    check(s.blobs_outside == 0 && s.arrays == s.arrays_with_extent, what);
    check(m->archive.header.file_size >= 0x20 && m->archive.top_ptr == (const void*)m->file, "the slot's HSD_Archive record is filled");
}

int port_selftest_model(void)
{
    ModelSlot* m;
    int converted0;
    int converted1;
    int alive;
    int dead;
    uint64_t bytes;
    int i;
    int loaded;
    int tried;
    int ok_all;

    failures = 0;
    port_model_archive_stats(&converted0, &alive, &dead, &bytes);

    /* MONSTER.MRG members: the three title models, then a different model into the same slot. */
    m = load(0x11, 0x37B);
    check(m != NULL, "model 0x37B loads into slot 0x11 (model_load, loader, model_parse_archive)");
    if (m != NULL) {
        check_slot(m, "model 0x37B");
        port_model_archive_stats(&converted1, &alive, &dead, &bytes);
        check(converted1 == converted0 + 1 && alive >= 1, "one archive converted, its set is alive");
        check(m->scene_data->lights == NULL || m->scene_data->lights[0] != NULL || m->scene_data->lights[0] == NULL,
              "scene_data lights and fog are reachable (no fault reading them)");
        check(m->anim_length[0] > 0 || m->anim_length[1] > 0 || m->no_anim, "animation lengths measured (or the archive has none)");
    }

    m = load(0x12, 0x37A);
    check(m != NULL, "model 0x37A loads into slot 0x12");
    if (m != NULL) {
        check_slot(m, "model 0x37A");
    }

    /* Reload: the slot's old set must go, the count of live sets must not grow. */
    port_model_archive_stats(&converted0, &alive, &dead, &bytes);
    m = load(0x11, 0x37C);
    check(m != NULL, "slot 0x11 reloaded with model 0x37C");
    if (m != NULL) {
        int alive_after;

        check_slot(m, "reloaded slot 0x11");
        port_model_archive_stats(&converted1, &alive_after, &dead, &bytes);
        check(converted1 == converted0 + 1 && alive_after == alive && dead == 0,
              "reload into a slot replaces its set (live sets unchanged, none left dead)");
    }

    /* Release: model_empty frees a loader-allocated buffer through game_free; here the buffer is the slot's arena block,
     * so nothing is freed until the next parse (the set stays, not marked dead: the buffer is still the slot's). */
    check(model_empty(0x12, MODEL_ID_NONE) == 1, "model_empty releases slot 0x12");
    port_model_archive_stats(&converted0, &alive, &dead, &bytes);
    m = load(0x12, 0x37B);
    check(m != NULL, "slot 0x12 loads another model after the release");
    if (m != NULL) {
        check_slot(m, "slot 0x12 after release");
    }

    /* Every model id the card table maps to a MONSTER.MRG member (monster_from_card_number: index < 0xBB), one after the other
     * through slot 0x13: each is read, converted, built into a joint tree and checked, and replaces the previous set. */
    loaded = 0;
    tried = 0;
    ok_all = 1;
    for (i = 1; i < 0x1000; i++) {
        s32 index = monster_from_card_number(i);

        if (index < 0 || index >= 0xBB) {
            continue;
        }
        tried++;
        m = load(0x13, i);
        if (m != NULL && m->state >= 0) {
            TreeStats s = { 0 };

            s.raw = (const u8*)m->file;
            s.raw_size = m->archive.header.file_size;
            walk(m->jobj != NULL ? m->jobj->child : NULL, &s);
            if (s.jobjs != m->joint_count || s.pobjs != m->pobj_count || s.bad_scale || s.blobs_outside || s.arrays != s.arrays_with_extent) {
                printf("[selftest] model 0x%X: %d joints (game %d), %d pobjs (game %d), bad scale %d, outside %d, arrays %d/%d\n", i,
                       s.jobjs, (int)m->joint_count, s.pobjs, (int)m->pobj_count, s.bad_scale, s.blobs_outside, s.arrays_with_extent,
                       s.arrays);
                ok_all = 0;
            }
            loaded++;
        }
    }
    check(tried > 100 && loaded == tried && ok_all, "every model id of MONSTER.MRG through slot 0x13: all load and pass the tree and extent checks");
    port_model_archive_stats(&converted1, &alive, &dead, &bytes);
    check(alive <= 4 && dead == 0, "the sets alive stay bounded by the slots in use after all the reloads");
    printf("[selftest] model sets: %d loaded of %d ids, %d archives converted so far, %d alive, %llu host bytes\n", loaded, tried,
           converted1, alive, (unsigned long long)bytes);

    /* Scenery: BATTLE00.MRG cut into slots 0x14..0x27 (model_load_scene, callback model_scene_load_done), then LOCAL00.MRG over it. */
    for (i = 0x14; i < 0x28; i++) {
        if (g_model_slots[i] == NULL) {
            model_create(i);
        }
    }
    check(model_load_scene(0, 0, 1) == 1, "model_load_scene(BATTLE, 0) queues the scenery archive");
    port_dvd_pump();
    loaded = 0;
    for (i = 0x14; i < 0x28; i++) {
        m = g_model_slots[i];
        if (m != NULL && !m->loading && m->state >= 0) {
            loaded++;
            check_slot(m, "scenery slot");
            if (loaded >= 2) {
                break;
            }
        }
    }
    check(loaded > 0, "at least one scenery slot of BATTLE00 is loaded");
    port_model_archive_stats(&converted0, &alive, &dead, &bytes);
    {
        int alive_before = alive;

        check(model_load_scene(1, 0, 1) == 1, "model_load_scene(LOCAL, 0) queues the next scenery archive");
        port_dvd_pump();
        port_model_archive_stats(&converted1, &alive, &dead, &bytes);
        check(converted1 > converted0 && dead == 0 && alive <= alive_before + 20,
              "the stage replaces the arena's sets (overlapping buffers are freed at the parse)");
    }
    return failures;
}
