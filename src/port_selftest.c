/*
 * Boot-time self test of the port's replacements of game units (--selftest): the host DVD loader and the
 * effect module stub, driven through the game's own entry points after game_init. Prints PASS/FAIL lines;
 * returns the number of failures.
 */
#include "port_loop.h"
#include "port_net.h"
#include "port_upnp.h"
#include "port_pipeline_seed.h"
#include "port_shadermsg.h"
#include "port_cardjump.h"

#include <stdio.h>
#include <string.h>

#include <game/dvd_file.h>
#include <game/effect_module.h>
#include <game/gxstate.h>
#include <game/sys_init.h>

#include "effect_modules.h"
#include "port_cheats.h"
#include "port_fastfwd.h"
#include "port_manifest.h"
#include "port_menu.h"
#include "port_mission_select.h"
#include "port_versus.h"
#include "port_vs_online.h"
#include "port_vs_replay.h"

static int failures;

static void check(int ok, const char* what)
{
    printf("[selftest] %s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) {
        failures++;
    }
}

typedef struct DvdProbe {
    int calls;
    int ok;
    s32 size;
    void* dest;
} DvdProbe;

static void dvd_probe_cb(DvdRequest* req, int ok)
{
    DvdProbe* p = (DvdProbe*)req->user;

    p->calls++;
    p->ok = ok;
    p->size = req->size;
    p->dest = req->dest;
}

static void test_dvd(void)
{
    DvdProbe good = { 0 };
    DvdProbe bad = { 0 };
    DvdProbe ranged = { 0 };
    DvdRequest* r_good;
    DvdRequest* r_bad;
    DvdRequest* r_ranged;
    u8* buf;

    port_dvd_pump(); /* the requests game_init queued */
    check(game_dvd.head == NULL, "loader queue empty after the first pump");

    check(dvd_file_exists("sd_intr/SECTL.MRG") == 1, "dvd_file_exists: a file that is on the disc");
    check(dvd_file_exists("nothing/here.bin") == 0, "dvd_file_exists: a file that is not");

    r_good = dvd_request_queue_simple(0x40000000, "sd_intr/SECTL.MRG", NULL, -1, dvd_probe_cb, &good);
    r_bad = dvd_request_queue_simple(0x40000001, "nothing/here.bin", NULL, -1, dvd_probe_cb, &bad);
    buf = game_alloc(0x40);
    memset(buf, 0xEE, 0x40);
    r_ranged = dvd_request_queue(0x40000002, 0, "sd_intr/SECTL.MRG", buf, 0x10, 0x20, dvd_probe_cb, &ranged);
    check(r_good != NULL && r_bad != NULL && r_ranged != NULL, "requests are accepted");
    check(good.calls == 0 && bad.calls == 0 && ranged.calls == 0, "no callback runs inside the queueing call");
    check(dvd_request_find(4, 1) != NULL && dvd_any_pending() == 1, "category 4 request is pending (dvd_request_find, dvd_any_pending)");

    check(port_dvd_pump() == 3, "pump serves the three requests");
    check(good.calls == 1 && good.ok == 1 && good.size > 0 && good.dest != NULL, "whole file: callback once, ok, size, allocated dest");
    check(bad.calls == 1 && bad.ok == 0, "missing file: callback once with ok = 0");
    check(ranged.calls == 1 && ranged.ok == 1 && ranged.size == 0x10 && ranged.dest == buf, "range read: caller's buffer, size 0x10");
    /* The loader reads whole 32-byte units into the caller's buffer, so bytes 0x10..0x1F hold file data too. */
    check(buf[0x20] == 0xEE && buf[0x3F] == 0xEE, "range read: nothing past the 32-byte unit is touched");
    check(game_dvd.head == NULL && dvd_any_pending() == 0, "queue empty after the pump");

    if (good.dest != NULL) {
        game_free(good.dest);
    }
    game_free(buf);
}

static int on_end_calls;

static void on_end_cb(void* user)
{
    on_end_calls += (int)(intptr_t)user;
}

static void test_effects(void)
{
    int slot;

    g_port_effects_force_stub = 1; /* the stub's behaviour: module b005 may have C one day */
    effect_module_unload(0, 5);
    check(effect_module_load(0, 5, 1, 0) == 1, "effect module load request is accepted");
    check(effect_module_search(0, 5, EFFECT_MODULE_LOADING) == NULL, "module is never in the LOADING state");
    check(effect_module_find(0, 5) != NULL, "module (0, 5) is available at once");
    slot = effect_start(0, 5, 0, 1, 2, on_end_cb, (void*)(intptr_t)1);
    check(slot == -1, "effect finishes inside the start call (slot -1)");
    check(on_end_calls == 1, "on_end callback ran once");
    check(effect_slots_status(-1, -1) == 0, "no slot is running afterwards");
    check(effect_start(1, 9, 0, 0, 0, NULL, NULL) == -1, "starting a module that was never loaded returns -1");
    check(effect_module_mark_idle(-1, -1) >= 0 && effect_module_search(0, 5, EFFECT_MODULE_IDLE) != NULL, "unused module goes IDLE (effect_module_mark_idle)");
    effect_update(-1, -1);
    check(effect_module_unload(0, 5) == 1 && effect_module_find(0, 5) == NULL, "module can be unloaded");
    g_port_effects_force_stub = 0;
}

/*
 * The prim buffer's 32-bit handles (gxstate.c under TARGET_PC, docs/prim-handles.md): the records of the
 * byte stream keep the console layout, links and texture slots round-trip, and the game's own submit calls
 * build an ordering table that a walk like gfx_replay_ot's visits in the console's order. A private ordering
 * table in the game's arena stands in for g_gfx_ot; the frame loop rebuilds both before the next frame.
 */
static void test_prims(void)
{
    GfxOT ot;
    GfxRectPrim q;
    GfxPrim* node;
    GfxLink next;
    u8* buffer = game_arena_base;
    u8* table = game_arena_base + 0xC0000;
    int ids[8];
    int count = 0;
    int cmds = 0;
    int i;
    u32 tex_a, tex_b;
    int dummy[4];

    check(sizeof(GfxPrim) == 0x10 && sizeof(GfxBucket) == 8 && sizeof(GfxPrimTex) == 8, "prim header 0x10, bucket 8, texture block 8 bytes");
    check(sizeof(GfxRectLayer) == 0x18 && sizeof(GfxQuadPrim) == 0x40 && sizeof(GfxRectPrim) == 0x30, "layer 0x18, quad prim 0x40, rect prim 0x30 bytes");
    check(sizeof(GfxCmd) == 0x20, "GfxCmd is 0x20 bytes on the host (function and argument are host pointers)");

    check(gfx_link_encode(NULL) == GFX_LINK_NULL && gfx_link_decode(GFX_LINK_NULL) == NULL, "link: NULL round-trips");
    check(gfx_link_decode(gfx_link_encode((GfxPrim*)buffer)) == (GfxPrim*)buffer, "link: the first prim of the buffer (offset 0) round-trips");
    check(gfx_link_encode((GfxPrim*)buffer) != GFX_LINK_NULL && gfx_link_encode((GfxPrim*)buffer) != GFX_LINK_END, "link: no valid prim encodes as NULL or END");
    check(gfx_link_decode(gfx_link_encode((GfxPrim*)(table + 0x7FF8))) == (GfxPrim*)(table + 0x7FF8), "link: the last bucket of the table round-trips");

    gfx_tex_table_reset();
    tex_a = gfx_tex_ref(&dummy[0]);
    tex_b = gfx_tex_ref(&dummy[1]);
    check(tex_a != 0 && tex_b != 0 && tex_a != tex_b && gfx_tex_ref(&dummy[0]) == tex_a, "texture refs: distinct non-zero, interned");
    check(gfx_tex_deref(tex_a) == (GameTexBuf*)&dummy[0] && gfx_tex_deref(tex_b) == (GameTexBuf*)&dummy[1], "texture refs: deref returns the pointer");
    check(gfx_tex_ref(NULL) == 0 && gfx_tex_deref(0) == NULL && gfx_tex_deref(99) == NULL && gfx_tex_deref(0xFFFFFFFFu) == NULL, "texture refs: NULL, 0 and unknown refs");
    gfx_tex_table_reset();
    check(gfx_tex_deref(tex_a) == NULL, "texture refs: reset empties the table");

    /* A textured rectangle, filled in through the game's own functions: the slot is a 32-bit handle in the texture block. */
    {
        union {
            GfxQuadPrim q;
            u8 raw[0x50];
        } t;
        GfxPrimTex* block = (GfxPrimTex*)(t.raw + 0x3C); /* right after the second corner, as the callers lay it out (tag 0x48) */

        memset(&t, 0, sizeof(t));
        t.q.hdr.flags = 0x807;
        t.q.hdr.tag = 0x48;
        t.q.hdr.count_m1 = 1;
        check(prim_set_tex_keep_mode(&t.q.hdr, (GameTexBuf*)&dummy[2], 0) == 1, "prim_set_tex_keep_mode accepts a texture");
        check(gfx_tex_deref(block->tex) == (GameTexBuf*)&dummy[2] && (t.q.hdr.flags & GFX_PRIM_TEX_BOUND) == 0, "prim_set_tex_keep_mode: handle stored in the texture block (GfxPrimTex.tex)");
        check(prim_set_tex(&t.q.hdr, (GameTexBuf*)&dummy[3], 0, 0, 0, 0, 0) == 1 && (t.q.hdr.flags & GFX_PRIM_TEX_BOUND) != 0 && gfx_tex_deref(block->tex) == (GameTexBuf*)&dummy[3],
              "prim_set_tex: handle stored, bound flag set");
        gfx_tex_table_reset();
    }

    /* Queue three rectangles (ids in the colour word) and a command through the game's submit calls. */
    game_cmdbuf_init(buffer, buffer + 0xC0000);
    gfx_ot_init(&ot, (GfxBucket*)table, 12);
    for (i = 0; i < 3; i++) {
        static const u32 prio[3] = { 3, 9, 3 };
        u8* before = game_cmdbuf_get_cursor();

        memset(&q, 0, sizeof(q));
        q.hdr.flags = 7;
        q.hdr.tag = 0x30;
        q.hdr.count_m1 = 1;
        q.hdr.vtx_prog = 0x99B;
        q.color.r = (u8)(i + 1);
        gfx_submit(&q.hdr, &ot, prio[i]);
        check(game_cmdbuf_get_cursor() == before + 0x30, "queued rectangle takes 0x30 bytes of the buffer");
    }
    {
        u8* before = game_cmdbuf_get_cursor();

        gfx_queue_color_update(1, &ot, 5);
        check(game_cmdbuf_get_cursor() == before + sizeof(GfxCmd), "queued command takes sizeof(GfxCmd) bytes of the buffer");
        check(((GfxPrim*)before)->tag == sizeof(GfxCmd) && (((GfxPrim*)before)->flags & 0xF) == 9, "the command's copy carries its real size in the tag");
    }
    /* The walk of gfx_replay_ot, collecting what it visits. */
    node = (GfxPrim*)(table + (((1 << ot.shift) - 1) << 3));
    do {
        next = node->next;
        if ((node->flags & 0xF) == 7 && count < 8) {
            ids[count++] = ((GfxRectPrim*)node)->color.r;
        } else if ((node->flags & 0xF) == 9) {
            cmds++;
        }
        node = gfx_link_decode(next);
    } while (next != GFX_LINK_END);
    check(count == 3 && ids[0] == 2 && ids[1] == 3 && ids[2] == 1, "table walk: highest bucket first, newest first inside a bucket");
    check(cmds == 1, "table walk: the command is visited once");
    game_cmdbuf_init(buffer, buffer + 0xC0000);
}

int port_selftest(void)
{
    failures = 0;
    test_dvd();
    test_effects();
    failures += port_selftest_effects(); /* port_selftest_effects.c */
    test_prims();
    failures += port_selftest_tpl(); /* port_selftest_tpl.c */
    failures += port_selftest_model(); /* port_selftest_model.c */
    failures += port_selftest_ik();    /* port_selftest_ik.c */
    failures += port_selftest_files(); /* port_selftest_files.c */
    failures += port_selftest_thp();   /* port_selftest_thp.c */
    failures += port_selftest_tables(); /* port_selftest_tables.c */
    failures += port_selftest_lights(); /* port_selftest_lights.c */
    failures += port_selftest_div();    /* port_selftest_div.c */
    failures += port_selftest_battle_bits(); /* port_selftest_battle_bits.c */
    failures += port_selftest_mods();   /* port_selftest_mods.c */
    failures += port_selftest_moddata(); /* port_selftest_moddata.c */
    failures += port_selftest_doldata(); /* port_selftest_doldata.c */
    failures += port_selftest_monsters(); /* port_selftest_monsters.c */
    failures += port_selftest_newmission(); /* port_selftest_newmission.c */
    failures += port_selftest_nmpolish();   /* port_selftest_nmpolish.c */
    failures += port_selftest_stages(); /* port_selftest_stages.c */
    failures += port_selftest_arena();  /* port_selftest_arena.c */
    failures += port_selftest_newarena(); /* port_selftest_newarena.c */
    failures += port_selftest_props(); /* port_selftest_props.c */
    failures += port_selftest_vground(); /* port_selftest_vground.c */
    failures += port_selftest_engage(); /* port_selftest_engage.c */
    failures += port_selftest_routes(); /* port_selftest_routes.c */
    failures += port_selftest_fxskin(); /* port_selftest_fxskin.c */
    failures += port_selftest_display(); /* port_selftest_display.c */
    failures += port_selftest_framegen(); /* port_selftest_framegen.c */
    failures += port_selftest_flight(); /* port_selftest_flight.c */
    failures += port_selftest_crash();  /* port_selftest_crash.c */
    failures += port_selftest_startup(); /* port_selftest_startup.c */
    failures += port_selftest_card();    /* port_selftest_card.cpp */
    failures += port_selftest_gxcopy(); /* port_selftest_gxcopy.c */
    failures += port_selftest_pipeline_seed(); /* port_pipeline_seed.c */
    failures += port_selftest_shadermsg(); /* port_shadermsg.c */
    failures += port_selftest_cardjump(); /* port_cardjump.c */
    failures += port_selftest_input(); /* port_selftest_input.c */
    failures += port_selftest_mouse(); /* port_selftest_mouse.c */
    failures += port_selftest_menu();  /* port_selftest_menu.c */
    failures += port_selftest_fastfwd(); /* port_selftest_fastfwd.c */
    failures += port_selftest_cheats();  /* port_selftest_cheats.c */
    failures += port_selftest_cheats2(); /* port_selftest_cheats2.c */
    failures += port_selftest_missionsel(); /* port_selftest_missionsel.c */
    failures += port_selftest_versus_records(); /* port_selftest_versus.c */
    failures += port_selftest_manifest();   /* port_selftest_manifest.c: SHA-256, the versus manifest, the cheat lock */
    failures += port_net_selftest(); /* port_net_selftest.c: the network layer on 127.0.0.1 */
    failures += port_selftest_vs_online(); /* port_vs_online.c: the lobby's wire formats, the commit-reveal, the pick lists */
    failures += port_selftest_vs_replay(); /* port_vs_replay.c: the replay file's format (write, read, version, damage) */
    failures += port_upnp_selftest(); /* port_upnp_selftest.c: router port mapping against a mock router on 127.0.0.1 */
    failures += port_selftest_snd();   /* port_selftest_snd.cpp (last: it runs the sound driver forward in time) */
    printf("[selftest] %d failure(s)\n", failures);
    return failures;
}
