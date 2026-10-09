/*
 * Self test of the camera stack's light save and restore (--selftest, called from port_selftest.c). fn_80093F48 copies
 * every light slot (GameLight, game/light.h) into a CamLightSave record and fn_80093E40 hands each record back to
 * fn_800A3BB0 as a GameLight*. On 64-bit the record must have GameLight's host layout up to `type` (camera.h, TARGET_PC):
 * with the console's 0x60 byte blob the restore read `type` from the next record and dropped or rebuilt the map's lights
 * (port/docs/lighting.md, cause 4). The test builds the map scene's light set (fn_8001C464 / fn_8001BE54 in unit_800060C8.c:
 * slot 0 ambient, 1 infinite, 2 point), does what the event script draw (fn_800D176C) does every frame (push, replace the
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
    HSD_CObj* cobj = fn_800944B4(0);
    GameLight* l;
    int i, pushed, rest;

    failures = 0;
    for (i = 0; i < LIGHT_SLOT_COUNT; i++) {
        l = fn_800A3E1C(i);
        had[i] = l != NULL;
        if (l != NULL) {
            before[i] = *l;
        }
    }

    for (i = 3; i < LIGHT_SLOT_COUNT; i++) {
        fn_800A4B94(i);
    }
    fn_800A4A68(0, 4, &amb);
    fn_800A48BC(1, 0xC, &sun, &sun_pos);
    fn_800A46E4(2, 0xC, &pt, &pt_pos, &pt_desc);

    pushed = cobj != NULL && HSD_CObjSetCurrent(cobj) && fn_80093F48(NULL, NULL, NULL, NULL);
    check(pushed, "lights: camera push");
    if (pushed) {
        /* fn_800D176C: drop the light set, add an event light, draw, pop */
        fn_800A36B0(-1);
        fn_800A4A68(3, 4, &evt);
        fn_800A3740(3);
        fn_80093E40();

        l = fn_800A3E1C(0);
        check(l != NULL && l->type == GAMELIGHT_AMBIENT && same_color(&l->desc.color, &amb), "lights: pop keeps the ambient light (slot 0)");
        l = fn_800A3E1C(1);
        check(l != NULL && l->type == GAMELIGHT_INFINITE && same_color(&l->desc.color, &sun) && same_vec(&l->position.pos, &sun_pos) &&
                  l->lobj != NULL,
              "lights: pop keeps the sun (slot 1, infinite)");
        l = fn_800A3E1C(2);
        check(l != NULL && l->type == GAMELIGHT_POINT && same_color(&l->desc.color, &pt) && same_vec(&l->position.pos, &pt_pos) &&
                  l->u.point.ref_br == pt_desc.ref_br && l->u.point.ref_dist == pt_desc.ref_dist && l->u.point.dist_func == pt_desc.dist_func,
              "lights: pop keeps the point light (slot 2)");
        rest = 0;
        for (i = 3; i < LIGHT_SLOT_COUNT; i++) {
            rest += fn_800A3E1C(i) != NULL;
        }
        check(rest == 0, "lights: pop removes the event light (slots 3 to 7 unused)");
    }

    /* put the slots back as they were */
    for (i = 0; i < LIGHT_SLOT_COUNT; i++) {
        fn_800A4B94(i);
        if (had[i]) {
            fn_800A3BB0(i, &before[i]); /* rebuilt from scratch, so a shadow map the slot had comes back too */
        }
    }
    fn_800A36B0(-1);
    if (prev != NULL) {
        HSD_CObjSetCurrent(prev);
    }
    return failures;
}
