/*
 * Self test of the decompiled effect modules on the host (--selftest, port/docs/effects.md): the module table the
 * build generated, the size of every module's work struct against the 0x8000-byte slot, a scripted effect through
 * the loader (z310, the black fade), and a start / tick / stop of every module in a private, canary-filled work area.
 */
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
 * the frame loop rewinds at the start of every frame (fn_800A1E80). Before the first frame they are not set up: do what
 * the frame start does, so a draw in the test goes somewhere.
 */
static HSD_CObj* saved_camera;

/* The modules project through the current camera (HSD_CObjGetCurrent), which the scene sets up; use the game's camera 0. */
static void set_test_camera(void)
{
    HSD_CObj* cam = fn_800944B4(0);

    if (saved_camera == NULL) {
        saved_camera = HSD_CObjGetCurrent();
    }
    if (cam != NULL) {
        HSD_CObjSetCurrent(cam);
    }
}

static void rewind_prim_buffer(void)
{
    fn_8008F7AC(game_arena_base, game_arena_base + 0xC0000);
    fn_800A19A4(fn_800A1998(), (GfxBucket*)(game_arena_base + 0xC0000), 12);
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
    check(fn_800A90AC(1, 310, 1, 0) == 1, "loader: module z310 loads");
    slot = fn_800A8BA8(1, 310, 0, 0, 0, fade_on_end, (void*)(intptr_t)1);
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
    check(fn_800A88F0(slot) == 1, "loader: the slot is running");
    for (i = 1; i <= 16; i++) {
        fn_800A8D9C(-1, -1);
        if (work[1] != 8 * i) {
            alpha_ok = 0;
        }
    }
    check(alpha_ok, "loader: the fade's alpha rises by 8 per tick up to 0x80 (the module writes the slot's arena area)");
    check(fn_800A8750(slot) == 16, "loader: 16 entry calls counted");
    check(work[0] == 0 && fn_800A879C(slot) == 0, "loader: still fading in (phase 0, result 0)");
    fn_800A8D9C(-1, -1);
    check(work[0] == 1 && work[1] == 0x80, "loader: one tick later the fade holds (phase 1)");
    check(fn_800A879C(slot) == 1, "loader: the entry's result of that tick (1) is kept");
    check(fn_800A8974(slot, 1) == 1 && fn_800A88F0(slot) == 5, "loader: a pause request is taken (running + pause bits)");
    fn_800A8D9C(-1, -1);
    check(fn_800A8750(slot) == 18, "loader: the paused slot still gets its entry call (cmd -2)");
    check(arena_view[0] == arena_before[0] && arena_view[1] == arena_before[1], "loader: the console's arena area of the slot was not touched");
    check(fn_800A8A7C(slot) == 1 && fade_ended == 1, "loader: stopping the slot runs on_end once");
    check(fn_800A87E4(1, 310) == 0 && fn_800A9700(1, 310, EFFECT_MODULE_IDLE) != NULL, "loader: no z310 slot is running and the module is idle");
    check(fn_800A9498(1, 310) == 1 && fn_800A93E0(1, 310) == 1 && fn_800A95EC(1, 310) == 1, "loader: idle -> linked -> idle, and the module can be unloaded");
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
    fn_8009005C(4, 0, 0);
    port_dvd_pump();
    check(fn_8008FC84(4, 0, 5) != NULL && fn_8008FC84(4, 0, 0x2B) != NULL, "the battle effect textures are loaded for the test");
    for (i = 0; i < port_effect_module_count; i++) {
        const PortEffectModule* m = &port_effect_module_table[i];
        int touched, end_touched;
        int result = 0;
        unsigned bad_before = port_fx_tex_bad_count();

        memset(area, CANARY, WORK_BYTES + GUARD_BYTES);
        rewind_prim_buffer();
        set_test_camera();
        fn_800A86B4(0);
        fn_800A8694(0);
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
    if (saved_camera != NULL) {
        HSD_CObjSetCurrent(saved_camera);
    }
    fn_8008FD14(4, 0);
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

    printf("[selftest] texture handles: a=%08X b=%08X again %08X real(a) %p (&a %p) real(b) %p (&b %p)\n", ha, hb, port_fx_tex_handle(&a),
           port_fx_tex_real(ha), (void*)&a, port_fx_tex_real(hb), (void*)&b);

    check(port_fx_tex_handle(NULL) == 0 && port_fx_tex_real(0) == NULL, "texture handles: NULL is 0 and 0 is NULL");
    check(ha != 0 && hb != 0 && ha != hb && ha < 0x10000000u, "texture handles: distinct, nonzero, 32-bit numbers");
    check(port_fx_tex_handle(&a) == ha && port_fx_tex_real(ha) == &a && port_fx_tex_real(hb) == &b,
          "texture handles: the same pointer keeps its handle and translates back");
    check(port_fx_tex_real(ha + 1) == NULL && port_fx_tex_real(0x7FFFFFF0u) == NULL, "texture handles: a number that was never issued is NULL");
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
    test_loader_fade();
    test_every_module();
    return failures;
}
