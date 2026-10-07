/*
 * Boot-time self test of the port's replacements of game units (--selftest): the host DVD loader and the
 * effect module stub, driven through the game's own entry points after game_init. Prints PASS/FAIL lines;
 * returns the number of failures.
 */
#include "port_loop.h"

#include <stdio.h>
#include <string.h>

#include <game/dvd_file.h>
#include <game/effect_module.h>
#include <game/sys_init.h>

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

    check(fn_80091BF4("sd_intr/SECTL.MRG") == 1, "fn_80091BF4: a file that is on the disc");
    check(fn_80091BF4("nothing/here.bin") == 0, "fn_80091BF4: a file that is not");

    r_good = fn_80092884(0x40000000, "sd_intr/SECTL.MRG", NULL, -1, dvd_probe_cb, &good);
    r_bad = fn_80092884(0x40000001, "nothing/here.bin", NULL, -1, dvd_probe_cb, &bad);
    buf = game_alloc(0x40);
    memset(buf, 0xEE, 0x40);
    r_ranged = fn_80092740(0x40000002, 0, "sd_intr/SECTL.MRG", buf, 0x10, 0x20, dvd_probe_cb, &ranged);
    check(r_good != NULL && r_bad != NULL && r_ranged != NULL, "requests are accepted");
    check(good.calls == 0 && bad.calls == 0 && ranged.calls == 0, "no callback runs inside the queueing call");
    check(fn_80092488(4, 1) != NULL && fn_80092554() == 1, "category 4 request is pending (fn_80092488, fn_80092554)");

    check(port_dvd_pump() == 3, "pump serves the three requests");
    check(good.calls == 1 && good.ok == 1 && good.size > 0 && good.dest != NULL, "whole file: callback once, ok, size, allocated dest");
    check(bad.calls == 1 && bad.ok == 0, "missing file: callback once with ok = 0");
    check(ranged.calls == 1 && ranged.ok == 1 && ranged.size == 0x10 && ranged.dest == buf, "range read: caller's buffer, size 0x10");
    /* The loader reads whole 32-byte units into the caller's buffer, so bytes 0x10..0x1F hold file data too. */
    check(buf[0x20] == 0xEE && buf[0x3F] == 0xEE, "range read: nothing past the 32-byte unit is touched");
    check(game_dvd.head == NULL && fn_80092554() == 0, "queue empty after the pump");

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

    check(fn_800A90AC(0, 5, 1, 0) == 1, "effect module load request is accepted");
    check(fn_800A9700(0, 5, EFFECT_MODULE_LOADING) == NULL, "module is never in the LOADING state");
    check(fn_800A9504(0, 5) != NULL, "module (0, 5) is available at once");
    slot = fn_800A8BA8(0, 5, 0, 1, 2, on_end_cb, (void*)(intptr_t)1);
    check(slot == -1, "effect finishes inside the start call (slot -1)");
    check(on_end_calls == 1, "on_end callback ran once");
    check(fn_800A87E4(-1, -1) == 0, "no slot is running afterwards");
    check(fn_800A8BA8(1, 9, 0, 0, 0, NULL, NULL) == -1, "starting a module that was never loaded returns -1");
    check(fn_800A93E0(-1, -1) >= 0 && fn_800A9700(0, 5, EFFECT_MODULE_IDLE) != NULL, "unused module goes IDLE (fn_800A93E0)");
    fn_800A8D9C(-1, -1);
    check(fn_800A95EC(0, 5) == 1 && fn_800A9504(0, 5) == NULL, "module can be unloaded");
}

int port_selftest(void)
{
    failures = 0;
    test_dvd();
    test_effects();
    printf("[selftest] %d failure(s)\n", failures);
    return failures;
}
