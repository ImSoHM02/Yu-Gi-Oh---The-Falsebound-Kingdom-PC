/*
 * Bring-up diagnostic (--debug-models): cycles every model of Model/MONSTER.MRG through slot 0x10 on whatever scene is
 * running, so that a long run draws all 186 archives through the real pipeline (loader, archive conversion, joint
 * tree, display lists and vertex arrays into Aurora's command processor) and a screenshot shows a model that no scene
 * of the reachable game has asked for. The scene's own 3D pass draws the slot (scene_draw_3d draws every visible
 * category 0 slot: model_draw_request_default per slot), so nothing here draws anything itself: it only uses the game's own model
 * functions (model_create, model_load, model_set_visible, model_set_scale, model_set_pos, monster_from_card_number). Nothing here is part of the
 * game.
 *
 * Every PORT_DEBUG_MODELS_PERIOD game frames (default 20) the next model id is loaded; once it is loaded it is made
 * visible, scaled to a fixed size from its bounds (the game records them: ModelSlot.bounds) and placed in front of the
 * default camera. A line per model is printed; the last line says how many were shown.
 */
#include "port_loop.h"

#include <stdio.h>
#include <stdlib.h>

#include <game/card_data.h>
#include <game/model.h>

#define DEBUG_SLOT 0x10

/* Called in the 3D pass, after the scene's own drawing: update (model_update) and queue (model_draw_request_default) the debug slot,
 * for scenes whose own 3D pass does not draw slot 0x10. */
void port_debug_models_3d(void)
{
    ModelSlot* m = g_model_slots[DEBUG_SLOT];

    if (m != NULL && !m->loading && m->state >= 0 && m->visible) {
        model_update(DEBUG_SLOT);
        model_draw_request_default(DEBUG_SLOT, 1);
    }
}

void port_debug_models_frame(int frame)
{
    static int next_id = 1;
    static int pending = -1; /* id being loaded, -1 = none */
    static int shown;
    static int period = -1;
    ModelSlot* m;

    if (period < 0) {
        const char* v = getenv("PORT_DEBUG_MODELS_PERIOD");

        period = v != NULL && atoi(v) > 0 ? atoi(v) : 20;
    }
    if (g_model_slots[DEBUG_SLOT] == NULL && !model_create(DEBUG_SLOT)) {
        return;
    }
    m = g_model_slots[DEBUG_SLOT];
    if (pending >= 0 && !m->loading) {
        if (m->state >= 0) {
            Vec pos = { 0.0f, -60.0f, 0.0f };
            Vec scale = { 1.0f, 1.0f, 1.0f };
            f32 size = m->bounds[1].x - m->bounds[0].x;
            f32 height = m->bounds[1].y - m->bounds[0].y;

            if (height > size) {
                size = height;
            }
            /* the set-up the title scene gives its models (title_draw_blend_image), then visible and animating */
            model_set_cull(DEBUG_SLOT, 0);
            model_set_default_set(DEBUG_SLOT, 0);
            model_play_anim(DEBUG_SLOT, 0);
            model_set_color_b(DEBUG_SLOT, 4, NULL);
            model_set_dir(DEBUG_SLOT, 1);
            model_set_visible(DEBUG_SLOT, 1);
            if (size > 1.0f && size < 1.0e6f) {
                scale.x = scale.y = scale.z = 160.0f / size;
            }
            model_set_scale(DEBUG_SLOT, &scale);
            model_set_pos(DEBUG_SLOT, &pos);
            shown++;
            printf("[debug-models] frame %d: model 0x%X shown (%d joints, %d pobjs)\n", frame, pending, (int)m->joint_count,
                   (int)m->pobj_count);
        } else {
            printf("[debug-models] frame %d: model 0x%X did not load\n", frame, pending);
        }
        pending = -1;
    }
    if (pending < 0 && frame % period == 0) {
        while (next_id < 0x1000) {
            s32 index = monster_from_card_number(next_id);

            if (index >= 0 && index < 0xBB) {
                break;
            }
            next_id++;
        }
        if (next_id >= 0x1000) {
            printf("[debug-models] done: %d models shown\n", shown);
            next_id = 1;
            shown = 0;
            return;
        }
        model_set_visible(DEBUG_SLOT, 0);
        pending = next_id;
        if (!model_load(DEBUG_SLOT, next_id)) {
            printf("[debug-models] frame %d: model 0x%X was not queued\n", frame, next_id);
            pending = -1;
        }
        next_id++;
    }
}
