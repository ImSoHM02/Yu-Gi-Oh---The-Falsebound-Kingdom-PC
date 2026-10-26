/*
 * Self test of the camera stack's light save and restore (--selftest, called from port_selftest.c). cam_push copies
 * every light slot (GameLight, game/light.h) into a CamLightSave record and cam_pop hands each record back to
 * light_restore as a GameLight*. On 64-bit the record must have GameLight's host layout up to `type` (camera.h, TARGET_PC):
 * with the console's 0x60 byte blob the restore read `type` from the next record and dropped or rebuilt the map's lights
 * (port/docs/lighting.md, cause 4). The test builds the map scene's light set (map_lights_init / map_lights_update in unit_800060C8.c:
 * slot 0 ambient, 1 infinite, 2 point), does what the event script draw (evt_draw_3d) does every frame (push, replace the
 * light set with an event light in slot 3, pop) and checks that the three map lights come back unchanged and the
 * event light is gone. The light slots it found are put back afterwards.
 */
#include "port_loop.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include <game/camera.h>
#include <game/light.h>

_Static_assert(offsetof(CamLightSave, desc) == offsetof(GameLight, desc), "CamLightSave.desc");
_Static_assert(offsetof(CamLightSave, position) == offsetof(GameLight, position), "CamLightSave.position");
_Static_assert(offsetof(CamLightSave, interest) == offsetof(GameLight, interest), "CamLightSave.interest");
_Static_assert(offsetof(CamLightSave, u) == offsetof(GameLight, u), "CamLightSave.u");
_Static_assert(offsetof(CamLightSave, type) == offsetof(GameLight, type), "CamLightSave.type");
_Static_assert(sizeof(CamLightSave) <= offsetof(GameLight, shadow), "CamLightSave keeps what the console keeps");

static int failures;

static void check(int ok, const char* what)
{
    printf("[selftest] %s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) {
        failures++;
    }
}

static int same_color(const GXColor* a, const GXColor* b)
{
    return a->r == b->r && a->g == b->g && a->b == b->b;
}

static int same_vec(const Vec3* a, const Vec3* b)
{
    return a->x == b->x && a->y == b->y && a->z == b->z;
}

int port_selftest_lights(void)
{
    static GameLight before[LIGHT_SLOT_COUNT];
    int had[LIGHT_SLOT_COUNT];
    GXColor amb = { 0x40, 0x48, 0x50, 0xFF };
    GXColor sun = { 0xC8, 0xC8, 0xC8, 0xFF };
    GXColor pt = { 0xFF, 0xF0, 0xE0, 0xFF };
    GXColor evt = { 0x4E, 0x48, 0x1E, 0xFF };
    Vec3 sun_pos = { 1000.0f, 2000.0f, -500.0f };
    Vec3 pt_pos = { 672.0f, 272.0f, -934.0f };
    HSD_LightPointDesc pt_desc = { 0.01f, 0.01f, 2 };
    HSD_CObj* prev = HSD_CObjGetCurrent();
    HSD_CObj* cobj = cam_get_cobj(0);
    GameLight* l;
    int i, pushed, rest;

    failures = 0;
    for (i = 0; i < LIGHT_SLOT_COUNT; i++) {
        l = light_get(i);
        had[i] = l != NULL;
        if (l != NULL) {
            before[i] = *l;
        }
    }

    for (i = 3; i < LIGHT_SLOT_COUNT; i++) {
        light_remove(i);
    }
    light_set_ambient(0, 4, &amb);
    light_set_infinite(1, 0xC, &sun, &sun_pos);
    light_set_point(2, 0xC, &pt, &pt_pos, &pt_desc);

    pushed = cobj != NULL && HSD_CObjSetCurrent(cobj) && cam_push(NULL, NULL, NULL, NULL);
    check(pushed, "lights: camera push");
    if (pushed) {
        /* evt_draw_3d: drop the light set, add an event light, draw, pop */
        light_end(-1);
        light_set_ambient(3, 4, &evt);
        light_begin(3);
        cam_pop();

        l = light_get(0);
        check(l != NULL && l->type == GAMELIGHT_AMBIENT && same_color(&l->desc.color, &amb), "lights: pop keeps the ambient light (slot 0)");
        l = light_get(1);
        check(l != NULL && l->type == GAMELIGHT_INFINITE && same_color(&l->desc.color, &sun) && same_vec(&l->position.pos, &sun_pos) &&
                  l->lobj != NULL,
              "lights: pop keeps the sun (slot 1, infinite)");
        l = light_get(2);
        check(l != NULL && l->type == GAMELIGHT_POINT && same_color(&l->desc.color, &pt) && same_vec(&l->position.pos, &pt_pos) &&
                  l->u.point.ref_br == pt_desc.ref_br && l->u.point.ref_dist == pt_desc.ref_dist && l->u.point.dist_func == pt_desc.dist_func,
              "lights: pop keeps the point light (slot 2)");
        rest = 0;
        for (i = 3; i < LIGHT_SLOT_COUNT; i++) {
            rest += light_get(i) != NULL;
        }
        check(rest == 0, "lights: pop removes the event light (slots 3 to 7 unused)");
    }

    /* put the slots back as they were */
    for (i = 0; i < LIGHT_SLOT_COUNT; i++) {
        light_remove(i);
        if (had[i]) {
            light_restore(i, &before[i]); /* rebuilt from scratch, so a shadow map the slot had comes back too */
        }
    }
    light_end(-1);
    if (prev != NULL) {
        HSD_CObjSetCurrent(prev);
    }
    return failures;
}
