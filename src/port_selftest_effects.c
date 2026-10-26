/*
 * Self test of the decompiled effect modules on the host (--selftest, port/docs/effects.md): the module table the
 * build generated, the size of every module's work struct against the 0x8000-byte slot, a scripted effect through
 * the loader (z310, the black fade), and a start / tick / stop of every module in a private, canary-filled work area.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <game/asset_path.h>
#include <game/camera.h>
#include <game/effect_module.h>
#include <game/gxstate.h>
#include <game/sys_init.h>

#include "effect_modules.h"
#include "port_loop.h"

/*
 * The modules draw by queueing prims into the game's command buffer and ordering table (arena + 0, arena + 0xC0000), which
 * the frame loop rewinds at the start of every frame (gfx_begin_frame). Before the first frame they are not set up: do what
 * the frame start does, so a draw in the test goes somewhere.
 */
static HSD_CObj* saved_camera;

/* The modules project through the current camera (HSD_CObjGetCurrent), which the scene sets up; use the game's camera 0. */
static void set_test_camera(void)
{
    HSD_CObj* cam = cam_get_cobj(0);

    if (saved_camera == NULL) {
        saved_camera = HSD_CObjGetCurrent();
    }
    if (cam != NULL) {
        HSD_CObjSetCurrent(cam);
    }
}

void port_fifo_discard(void); /* port_fifo_tap.cpp */

static void rewind_prim_buffer(void)
{
    game_cmdbuf_init(game_arena_base, game_arena_base + 0xC0000);
    gfx_ot_init(gfx_get_ot(), (GfxBucket*)(game_arena_base + 0xC0000), 12);
    gfx_tex_table_reset();
}

#define WORK_BYTES 0x8000u
#define GUARD_BYTES 0x1000u
#define CANARY 0xCD

static int failures;

static void check(int ok, const char* what)
{
    printf("[selftest] %s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) {
        failures++;
    }
}

/* ---- the table ---------------------------------------------------------------------------------------------- */

static void test_table(void)
{
    int i, j;
    int bad_name = 0, bad_ptr = 0, dup = 0, too_big = 0, untyped = 0;
    unsigned largest = 0;
    const char* largest_name = "";

    check(port_effect_module_count > 0, "the module table is not empty");
    check(port_effect_find(1, 310) != NULL, "z310 (the black fade, matched) is in the table");
    check(port_effect_find(0, 0xFFFE) == NULL && port_effect_find(2, 0) == NULL, "lookup of a module that is not in C finds nothing");
    for (i = 0; i < port_effect_module_count; i++) {
        const PortEffectModule* m = &port_effect_module_table[i];
        int id = atoi(m->name + 1);

        if (!((m->name[0] == 'b' && m->kind == 0) || (m->name[0] == 'z' && m->kind == 1)) || id != m->id) {
            bad_name++;
        }
        if (m->prolog == NULL || m->epilog == NULL || m->entry == NULL || m->work_size == NULL) {
            bad_ptr++;
        }
        for (j = i + 1; j < port_effect_module_count; j++) {
            const PortEffectModule* o = &port_effect_module_table[j];

            if (strcmp(m->name, o->name) == 0 || (m->kind == o->kind && m->id == o->id)) {
                dup++;
            }
            if (m->entry == o->entry || m->prolog == o->prolog) {
                dup++; /* the renaming gave two modules one entry point */
            }
        }
        if (m->work_size != NULL) {
            if (*m->work_size == 0) {
                untyped++;
            }
            if (*m->work_size > WORK_BYTES) {
                too_big++;
                printf("[selftest]   %s: work struct %u bytes on this host\n", m->name, *m->work_size);
            }
            if (*m->work_size > largest) {
                largest = *m->work_size;
                largest_name = m->name;
            }
        }
    }
    printf("[selftest] %d modules in C; largest work struct %s %u bytes of %u\n", port_effect_module_count, largest_name, largest,
           WORK_BYTES);
    check(bad_name == 0, "every entry's name matches its (kind, id) and archive letter");
    check(bad_ptr == 0, "every entry has prolog, epilog, entry and a work size");
    check(dup == 0, "names, (kind, id) pairs and entry points are unique");
    check(untyped == 0, "every module's work struct type is known (its size is checked)");
    check(too_big == 0, "every module's work struct fits the 0x8000-byte slot on this host");
}

/* ---- a scripted effect through the loader --------------------------------------------------------------------- */

static int fade_ended;

static void fade_on_end(void* user)
{
    fade_ended += (int)(intptr_t)user;
}

/*
 * z310 is a full-screen fade whose work struct starts with {u8 phase, u8 alpha}: the loader hands it the slot's
 * work area in the arena (arena + 0x148000 + slot * 0x8000), and the test reads those bytes back, so the game's
 * view of the area (the pointer the loader computes) and the module's view agree.
 */
static void test_loader_fade(void)
{
    const u8* work;
    const u8* arena_view;
    u8 arena_before[2];
    int slot, i;
    int alpha_ok = 1;

    rewind_prim_buffer();
    set_test_camera();
    check(effect_module_load(1, 310, 1, 0) == 1, "loader: module z310 loads");
    slot = effect_start(1, 310, 0, 0, 0, fade_on_end, (void*)(intptr_t)1);
    check(slot >= 0 && slot < EFFECT_SLOT_COUNT, "loader: z310 starts in a slot (the fade does not finish by itself)");
    if (slot < 0) {
        return;
    }
    work = (const u8*)port_effect_work_area(slot);
    arena_view = (const u8*)game_arena_base + 0x148000 + (slot << 15);
    arena_before[0] = arena_view[0];
    arena_before[1] = arena_view[1];
    check(((uintptr_t)work & 0x1F) == 0 && (uintptr_t)work + WORK_BYTES <= 0xFFFFFFFFu, "loader: the slot's work area is 32-byte aligned and below 4 GB");
    check(work[0] == 0 && work[1] == 0, "loader: the create call cleared the fade state in the arena work area");
    check(effect_slot_status(slot) == 1, "loader: the slot is running");
    for (i = 1; i <= 16; i++) {
        effect_update(-1, -1);
        if (work[1] != 8 * i) {
            alpha_ok = 0;
        }
    }
    check(alpha_ok, "loader: the fade's alpha rises by 8 per tick up to 0x80 (the module writes the slot's arena area)");
    check(effect_slot_age(slot) == 16, "loader: 16 entry calls counted");
    check(work[0] == 0 && effect_slot_result(slot) == 0, "loader: still fading in (phase 0, result 0)");
    effect_update(-1, -1);
    check(work[0] == 1 && work[1] == 0x80, "loader: one tick later the fade holds (phase 1)");
    check(effect_slot_result(slot) == 1, "loader: the entry's result of that tick (1) is kept");
    check(effect_slot_set_pause(slot, 1) == 1 && effect_slot_status(slot) == 5, "loader: a pause request is taken (running + pause bits)");
    effect_update(-1, -1);
    check(effect_slot_age(slot) == 18, "loader: the paused slot still gets its entry call (cmd -2)");
    check(arena_view[0] == arena_before[0] && arena_view[1] == arena_before[1], "loader: the console's arena area of the slot was not touched");
    check(effect_slot_free(slot) == 1 && fade_ended == 1, "loader: stopping the slot runs on_end once");
    check(effect_slots_status(1, 310) == 0 && effect_module_search(1, 310, EFFECT_MODULE_IDLE) != NULL, "loader: no z310 slot is running and the module is idle");
    check(effect_module_revive(1, 310) == 1 && effect_module_mark_idle(1, 310) == 1 && effect_module_unload(1, 310) == 1, "loader: idle -> linked -> idle, and the module can be unloaded");
}

/* ---- every module, in a private work area ----------------------------------------------------------------------- */

/* Returns the offset of the highest byte below `end` that differs from the canary, -1 when none. */
static int highest_touched(const unsigned char* buf, unsigned end)
{
    unsigned i;

    for (i = end; i > 0; i--) {
        if (buf[i - 1] != CANARY) {
            return (int)(i - 1);
        }
    }
    return -1;
}

/* ---- the camera: what a module does to it -------------------------------------------------------------------------- */

typedef struct CamPose {
    Vec eye[CAM_SLOT_COUNT];
    Vec interest[CAM_SLOT_COUNT];
} CamPose;

static void cam_pose_read(CamPose* p)
{
    int s;

    for (s = 0; s < CAM_SLOT_COUNT; s++) {
        HSD_CObj* c = cam_get_cobj(s);

        if (c != NULL) {
            HSD_CObjGetEyePosition(c, &p->eye[s]);
            HSD_CObjGetInterest(c, &p->interest[s]);
        }
    }
}

static int cam_pose_same(const CamPose* a, const CamPose* b, int s)
{
    return a->eye[s].x == b->eye[s].x && a->eye[s].y == b->eye[s].y && a->eye[s].z == b->eye[s].z &&
           a->interest[s].x == b->interest[s].x && a->interest[s].y == b->interest[s].y && a->interest[s].z == b->interest[s].z;
}

/*
 * Ten modules (b014, b047, b053, b070, b097, b111, b148, b160, b165, b166: `cam_get_eye(-1, ...)` in src/effect) read the camera in
 * use when they start (cam_get_eye and cam_get_interest with slot -1: the HSD current camera, or the model camera, or the selected
 * slot), shake it for a while and write the pose back when the shake ends. Inside a scene's update the selected slot is 0, the 3D
 * camera, as main.c selects it before the update; with the HUD camera (slot 1) selected they would save the HUD camera's pose and
 * put it on the 3D camera (the camera "below the ground" of the first gallery runs). With the 3D camera selected, a finished
 * module must leave both cameras as it found them.
 *
 * b160 is left out of the run to the end: its bolts take their end points from battle handles (battle_model_attach_pos), which do not exist
 * here, so both ends coincide and `(rand() >> 4) % n` in fx_cbolts_step divides by zero (the console does not trap on that).
 */
static const char* const shake_modules[] = { "b014", "b047", "b053", "b070", "b097", "b111", "b148", "b165", "b166", NULL };

static void test_camera_restore(unsigned char* area)
{
    int i, t;
    int changed3d = 0, changedhud = 0, shaken = 0, missing = 0;
    s32 prev_slot = g_cur_cam_slot;

    for (i = 0; shake_modules[i] != NULL; i++) {
        const PortEffectModule* m = port_effect_find(0, atoi(shake_modules[i] + 1));
        CamPose before, after;
        int result;

        if (m == NULL) {
            missing++; /* a module in the list that is not in C (yet) */
            continue;
        }
        memset(area, CANARY, WORK_BYTES + GUARD_BYTES);
        rewind_prim_buffer();
        cam_select(CAM_SLOT_3D);
        cam_pose_read(&before);
        effect_set_arg_b(0);
        effect_set_arg_c(0);
        m->prolog();
        result = m->entry(area, 0);
        for (t = 0; t < 400 && result != EFFECT_RESULT_DONE; t++) {
            rewind_prim_buffer();
            result = m->entry(area, EFFECT_CMD_TICK);
        }
        if (result != EFFECT_RESULT_DONE) {
            m->entry(area, EFFECT_CMD_STOP);
            m->entry(area, EFFECT_CMD_TICK);
        }
        m->epilog();
        cam_pose_read(&after);
        if (!cam_pose_same(&before, &after, CAM_SLOT_3D)) {
            changed3d++;
            printf("[selftest]   %s left the 3D camera moved (eye %.2f %.2f %.2f -> %.2f %.2f %.2f)\n", m->name, before.eye[0].x,
                   before.eye[0].y, before.eye[0].z, after.eye[0].x, after.eye[0].y, after.eye[0].z);
        }
        if (!cam_pose_same(&before, &after, CAM_SLOT_HUD)) {
            changedhud++;
            printf("[selftest]   %s changed the HUD camera\n", m->name);
        }
        shaken++;
    }
    printf("[selftest] camera: %d camera-shake modules run to their end with the 3D camera selected (%d of the list not in C)\n", shaken,
           missing);
    check(shaken > 0, "camera: the camera-shake modules are in the table");
    check(changedhud == 0, "camera: no module changes the HUD camera");
    check(changed3d == 0, "camera: every module that shakes the camera puts the 3D camera's pose back");

    /* The mistake the first gallery made: b111 created with the HUD camera selected, ticked in the 3D pass. It saves the HUD
     * camera's pose and puts it on the 3D camera. This is what the check above is for (and why the gallery now selects slot 0). */
    {
        const PortEffectModule* m = port_effect_find(0, 111);

        if (m != NULL) {
            CamPose before, after;
            int result;

            memset(area, CANARY, WORK_BYTES + GUARD_BYTES);
            rewind_prim_buffer();
            cam_select(CAM_SLOT_3D);
            cam_pose_read(&before);
            cam_select(CAM_SLOT_HUD);
            effect_set_arg_b(0);
            effect_set_arg_c(0);
            m->prolog();
            result = m->entry(area, 0);
            cam_select(CAM_SLOT_3D);
            for (t = 0; t < 400 && result != EFFECT_RESULT_DONE; t++) {
                rewind_prim_buffer();
                result = m->entry(area, EFFECT_CMD_TICK);
            }
            m->epilog();
            cam_pose_read(&after);
            check(!cam_pose_same(&before, &after, CAM_SLOT_3D) && after.eye[CAM_SLOT_3D].z == before.eye[CAM_SLOT_HUD].z,
                  "camera: a shake module created with the HUD camera selected puts the HUD camera's pose on the 3D camera (the old gallery's mistake)");
            HSD_CObjSetEyePosition(cam_get_cobj(CAM_SLOT_3D), &before.eye[CAM_SLOT_3D]);
            HSD_CObjSetInterest(cam_get_cobj(CAM_SLOT_3D), &before.interest[CAM_SLOT_3D]);
        }
    }
    g_cur_cam_slot = prev_slot; /* the selftest runs before the first frame, which selects its own camera */
}

static void test_every_module(void)
{
    int i, t;
    int overrun = 0, ran = 0, beyond_struct = 0, worst = -1, bad_tex = 0;
    const char* worst_name = "";
    unsigned char* area = (unsigned char*)port_effect_test_area();

    check(area != NULL && (uintptr_t)area + EFFECT_TEST_BYTES <= 0xFFFFFFFFu, "the private work area is in the low 4 GB");
    if (area == NULL) {
        return;
    }
    /* The battle loads the effect texture file (Texture/4_battle/battle_effect.tpl, asset kind 4) before any effect runs; a
     * module whose textures are missing returns early from its create call and ticks over an unset work area. */
    asset_load(4, 0, 0);
    port_dvd_pump();
    check(asset_get_image(4, 0, 5) != NULL && asset_get_image(4, 0, 0x2B) != NULL, "the battle effect textures are loaded for the test");
    for (i = 0; i < port_effect_module_count; i++) {
        const PortEffectModule* m = &port_effect_module_table[i];
        int touched, end_touched;
        int result = 0;
        unsigned bad_before = port_fx_tex_bad_count();

        memset(area, CANARY, WORK_BYTES + GUARD_BYTES);
        rewind_prim_buffer();
        set_test_camera();
        effect_set_arg_b(0);
        effect_set_arg_c(0);
        m->prolog();
        result = m->entry(area, 0); /* create: the argument is the effect variant */
        for (t = 0; t < 12 && result != EFFECT_RESULT_DONE; t++) {
            result = m->entry(area, EFFECT_CMD_TICK);
        }
        if (result != EFFECT_RESULT_DONE) {
            m->entry(area, EFFECT_CMD_STOP);
            m->entry(area, EFFECT_CMD_TICK);
        }
        m->epilog();
        port_fifo_discard(); /* immediate GX the module issued (screen copies) is not published: no frame is active */
        ran++;
        if (port_fx_tex_bad_count() != bad_before) {
            bad_tex++;
            printf("[selftest]   %s passed a texture handle that was never issued to the game (uninitialised texture field)\n", m->name);
        }
        touched = highest_touched(area, WORK_BYTES);
        end_touched = highest_touched(area + WORK_BYTES, GUARD_BYTES);
        if (end_touched >= 0) {
            overrun++;
            printf("[selftest]   %s wrote past the 0x8000-byte work area (guard byte +%d)\n", m->name, end_touched);
        }
        if (touched > worst) {
            worst = touched;
            worst_name = m->name;
        }
        if (touched >= (int)*m->work_size) {
            beyond_struct++; /* the sub-areas that follow the typed part, e.g. FxOrbSet after FxChainTop: by design */
        }
    }
    test_camera_restore(area);
    if (saved_camera != NULL) {
        HSD_CObjSetCurrent(saved_camera);
    }
    asset_release(4, 0);
    printf("[selftest] %d modules use a trailing sub-area beyond their typed work struct; the highest byte any module touched is "
           "0x%X (%s) of 0x8000\n", beyond_struct, worst, worst_name);
    check(ran == port_effect_module_count, "every module in C was created, ticked 12 times and stopped without a crash");
    check(overrun == 0, "no module wrote past its 0x8000-byte work area");
    check(worst < (int)WORK_BYTES, "every module stays inside its work area");
    check(bad_tex == 0, "no module passes a texture handle it never got (a field the create call left uninitialised)");
}

/* ---- texture handles ----------------------------------------------------------------------------------------------- */

static void test_tex_handles(void)
{
    int a, b;
    unsigned ha = port_fx_tex_handle(&a), hb = port_fx_tex_handle(&b);

    check(port_fx_tex_handle(NULL) == 0 && port_fx_tex_real(0) == NULL, "texture handles: NULL is 0 and 0 is NULL");
    check(ha != 0 && hb != 0 && ha != hb && ha < 0x10000000u, "texture handles: distinct, nonzero, 32-bit numbers");
    check(port_fx_tex_handle(&a) == ha && port_fx_tex_real(ha) == &a && port_fx_tex_real(hb) == &b,
          "texture handles: the same pointer keeps its handle and translates back");
    check(port_fx_tex_real(ha + 1) == NULL && port_fx_tex_real(0x7FFFFFF0u) == NULL, "texture handles: a number that was never issued is NULL");
}

/* ---- the library's square root and aim (2026-10-14) ------------------------------------------------------------------- */

/*
 * fx_sqrtf calls the CodeWarrior intrinsic __frsqrte. Until 2026-10-14 fxlib.h had no prototype for it, clang assumed `int __frsqrte()`,
 * read the result from the wrong register and fx_sqrtf returned infinity: every effect that aims at its target through the angle
 * atan2(sqrt(dx*dx + dz*dz), dy) got a pitch of exactly 90 degrees (the funnel's mesh and the beam families' outer shells went level
 * while their guide line went to the target), and the splines that normalise by a length were NaN. The compile now refuses implicit
 * declarations in the module sources (CMakeLists.txt); this checks the numbers.
 */
static void test_library_sqrt_and_aim(void)
{
    static const float tests[][6] = {
        /* a (x y z), b (x y z): level, pitched down, pitched up, steep, straight up, diagonal */
        { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 100.0f },
        { 0.0f, 0.0f, 0.0f, 0.0f, -10.0f, 100.0f },
        { 5.0f, 2.0f, -3.0f, -40.0f, 30.0f, -90.0f },
        { 0.0f, 0.0f, 0.0f, 3.0f, -60.0f, 4.0f },
        { 1.0f, 1.0f, 1.0f, 1.0f, 50.0f, 1.0f },
        { -12.0f, 8.0f, 20.0f, 33.0f, -5.0f, -41.0f },
    };
    const double pi = 3.14159265358979323846;
    int ok_sqrt, ok_aim = 1, i, pitched = 0;
    float r25 = port_fx_probe_sqrtf(25.0f), r2 = port_fx_probe_sqrtf(2.0f), r1e6 = port_fx_probe_sqrtf(1.0e6f);
    float r0 = port_fx_probe_sqrtf(0.0f), rneg = port_fx_probe_sqrtf(-4.0f);

    ok_sqrt = fabs(r25 - 5.0) < 1e-4 && fabs(r2 - 1.4142135623730951) < 1e-5 && fabs(r1e6 - 1000.0) < 1e-2 && r0 == 0.0f &&
              rneg == -4.0f;
    if (!ok_sqrt) {
        printf("[selftest]   fx_sqrtf(25) = %g, (2) = %.7g, (1e6) = %g, (0) = %g, (-4) = %g\n", r25, r2, r1e6, r0, rneg);
    }
    check(ok_sqrt, "effect library: fx_sqrtf is the square root (it returned infinity while __frsqrte had no prototype)");
    for (i = 0; i < (int)(sizeof(tests) / sizeof(tests[0])); i++) {
        const float* t = tests[i];
        double dx = (double)t[3] - t[0], dy = (double)t[4] - t[1], dz = (double)t[5] - t[2];
        double len = sqrt(dx * dx + dz * dz);
        int rx = -1, ry = -1, ex, ey;

        /* fx_atan2(y, x) is atan2 with x == 0 answered as +-pi/2: pitch = atan2(len, dy), heading = atan2(dx, dz) */
        ex = (int)(32768.0 * (dy == 0.0 ? pi / 2 : atan2(len, dy)) / pi);
        ey = (int)(32768.0 * (dz == 0.0 ? (dx >= 0.0 ? pi / 2 : -pi / 2) : atan2(dx, dz)) / pi);
        port_fx_probe_aim(t, t + 3, &rx, &ry);
        if (abs(rx - ex) > 2 || abs(ry - ey) > 2) {
            ok_aim = 0;
            printf("[selftest]   aim case %d: rx %d (expected %d), ry %d (expected %d)\n", i, rx, ex, ry, ey);
        }
        if (dy != 0.0 && rx != 16384) {
            pitched++;
        }
    }
    check(ok_aim && pitched == 5,
          "effect library: fx_beam_aim gives the pitch and heading of a line (a pitched line no longer comes out level)");
}

/* ---- the game's side of the work area -------------------------------------------------------------------------------- */

static void test_work_areas(void)
{
    int j;
    int low = 1, aligned = 1, apart = 1;

    for (j = 0; j < EFFECT_SLOT_COUNT; j++) {
        unsigned char* w = (unsigned char*)port_effect_work_area(j);

        if (w == NULL || (uintptr_t)w + WORK_BYTES > 0xFFFFFFFFu) {
            low = 0;
            continue;
        }
        if (((uintptr_t)w & 0x1F) != 0) {
            aligned = 0;
        }
        if (j > 0 && (unsigned char*)port_effect_work_area(j - 1) + WORK_BYTES != w) {
            apart = 0;
        }
    }
    check(low, "work areas: all four slots are in the low 4 GB (the pointers a module keeps in its work area are 32 bits)");
    check(aligned && apart, "work areas: 32-byte aligned and 0x8000 bytes apart, as the console's arena + 0x148000 + slot * 0x8000");
}

int port_selftest_effects(void)
{
    failures = 0;
    test_table();
    test_tex_handles();
    test_work_areas();
    test_library_sqrt_and_aim();
    test_loader_fade();
    test_every_module();
    return failures;
}
