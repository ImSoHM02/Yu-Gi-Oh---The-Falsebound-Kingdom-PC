/*
 * Self test of the display layer (--selftest, called from port_selftest.c): the settings store (types, ranges, sources, the
 * file) and the HUD anchoring rule (clusters, fills, pictures, composed scenes). The rule is pure: it sees prim boxes, so the
 * tests need no window.
 */
#include "port_loop.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <dolphin/gx.h>

#include "port_display_gx.h"
#include "port_settings.h"

static int failures;

static void check(int ok, const char* what)
{
    printf("[selftest] %s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) {
        failures++;
    }
}

/* ---- the settings store ----------------------------------------------------------------------------------- */

static const char* const test_names[] = { "red", "green", "blue", NULL };

static const PortSettingDef k_test_defs[] = {
    { "selftest.flag", PORT_SETTING_BOOL, "Test", "Flag", 1, 0, NULL, 0, 0, 0, 0, NULL, NULL },
    { "selftest.count", PORT_SETTING_INT, "Test", "Count", 5, 0, NULL, 1, 10, 0, 0, NULL, NULL },
    { "selftest.ratio", PORT_SETTING_FLOAT, "Test", "Ratio", 0, 0.5f, NULL, 0, 0, 0.0f, 1.0f, NULL, NULL },
    { "selftest.colour", PORT_SETTING_ENUM, "Test", "Colour", 1, 0, NULL, 0, 0, 0, 0, test_names, NULL },
    { "selftest.name", PORT_SETTING_STRING, "Test", "Name", 0, 0, "default", 0, 0, 0, 0, NULL, NULL },
    { "selftest.late", PORT_SETTING_INT, "Test", "Late", 0, 0, NULL, 0, 100, 0, 0, NULL, NULL },
};

static void test_settings(void)
{
    char saved_path[512];
    char err[160];
    const char* path = "selftest_settings.tmp";
    unsigned gen;
    FILE* f;
    char text[65536]; /* the whole file: every registered setting is in it (the menu's settings made it longer than 4 KB) */
    size_t n;
    size_t i;

    snprintf(saved_path, sizeof(saved_path), "%s", port_settings_path());
    port_settings_set_path(path);
    remove(path);

    /* a file with a key nobody has registered yet: it waits and is applied at the definition */
    f = fopen(path, "w");
    fputs("# comment\nselftest.late = 42\nselftest.count = 7\nbogus line\n", f);
    fclose(f);
    port_settings_load();
    for (i = 0; i < sizeof(k_test_defs) / sizeof(k_test_defs[0]); i++) {
        port_settings_define(&k_test_defs[i]);
    }
    check(port_settings_get_int("selftest.late") == 42, "a value waiting in the file is applied when its setting is defined");
    check(port_settings_get_int("selftest.count") == 7 && port_settings_source("selftest.count") == PORT_SETTING_FROM_FILE,
          "a value from the file replaces the default and says so");
    check(port_settings_get_int("selftest.flag") == 1 && port_settings_source("selftest.flag") == PORT_SETTING_FROM_DEFAULT,
          "an untouched setting has its default");
    check(port_settings_get_float("selftest.ratio") == 0.5f && strcmp(port_settings_get_string("selftest.name"), "default") == 0,
          "float and string defaults");
    check(strcmp(port_settings_get_enum_name("selftest.colour"), "green") == 0, "an enum default is an index into its names");

    gen = port_settings_generation();
    check(port_settings_set_int("selftest.count", 99) == 1 && port_settings_get_int("selftest.count") == 10, "an int is clamped to its range");
    check(port_settings_generation() != gen, "a change moves the generation counter");
    gen = port_settings_generation();
    check(port_settings_set_int("selftest.count", 10) == 0 && port_settings_generation() == gen, "setting the same value changes nothing");
    check(port_settings_set_text("selftest.colour", "blue", PORT_SETTING_FROM_USER, err, sizeof(err)) == 1 &&
              port_settings_get_int("selftest.colour") == 2,
          "an enum is set by name");
    check(port_settings_set_text("selftest.colour", "0", PORT_SETTING_FROM_USER, err, sizeof(err)) == 1 &&
              port_settings_get_int("selftest.colour") == 0,
          "an enum is set by index");
    check(port_settings_set_text("selftest.colour", "purple", PORT_SETTING_FROM_USER, err, sizeof(err)) == 0 && strstr(err, "red") != NULL,
          "an unknown enum name is refused and the message lists the names");
    check(port_settings_set_text("selftest.flag", "off", PORT_SETTING_FROM_USER, err, sizeof(err)) == 1 && port_settings_get_int("selftest.flag") == 0,
          "a bool accepts off");
    check(port_settings_set_text("selftest.count", "ten", PORT_SETTING_FROM_USER, err, sizeof(err)) == 0, "text that is not a number is refused");
    check(port_settings_set_float("selftest.ratio", 3.0f) == 1 && port_settings_get_float("selftest.ratio") == 1.0f, "a float is clamped");

    /* a command-line value is used for the run but is not what the file keeps */
    port_settings_set_int("selftest.late", 11);
    port_settings_set_text("selftest.late", "77", PORT_SETTING_FROM_CLI, err, sizeof(err));
    check(port_settings_get_int("selftest.late") == 77 && port_settings_source("selftest.late") == PORT_SETTING_FROM_CLI,
          "a command-line value overrides the saved one");
    check(port_settings_dirty() == 1, "changes that the file does not have yet are reported");
    check(port_settings_save() == 1, "the file is written");
    check(port_settings_dirty() == 0, "after a save there is nothing left to write");
    f = fopen(path, "r");
    n = f != NULL ? fread(text, 1, sizeof(text) - 1, f) : 0;
    text[n] = '\0';
    if (f != NULL) {
        fclose(f);
    }
    check(strstr(text, "selftest.late = 11") != NULL && strstr(text, "selftest.late = 77") == NULL,
          "the file keeps the saved value, not the override");
    check(strstr(text, "selftest.colour = red") != NULL, "an enum is written by name");

    port_settings_set_text("selftest.late", "5", PORT_SETTING_FROM_USER, err, sizeof(err));
    port_settings_reset("selftest.count");
    check(port_settings_get_int("selftest.count") == 5, "reset goes back to the default");
    port_settings_load(); /* the file as saved above */
    check(port_settings_get_int("selftest.late") == 11 && port_settings_get_int("selftest.colour") == 0,
          "loading the file again restores what was saved");

    remove(path);
    port_settings_set_path(saved_path);
}

/* ---- the HUD rule ----------------------------------------------------------------------------------------- */

static PortHudPrim prim(float x0, float y0, float x1, float y1, int tex_w, int tex_h, int tex_kind)
{
    PortHudPrim p;

    memset(&p, 0, sizeof(p));
    p.x0 = x0, p.y0 = y0, p.x1 = x1, p.y1 = y1;
    p.type = 7;
    p.count = 2;
    p.textured = tex_kind != 0;
    p.tex_w = tex_w, p.tex_h = tex_h, p.tex_kind = tex_kind;
    return p;
}

static void test_hud_rule(void)
{
    PortHudPrim p[16];
    PortAnchor a[16];
    int n = 0;

    /* the battle HUD of the first fight, as the trace of the real game shows it: a panel at the left edge (frame pieces and text
     * inside), one in the middle, one at the right edge, the enemy's at the top, and the fade over everything */
    p[n++] = prim(-304, 136, -296, 144, 24, 24, 1);   /* 0: left panel corner */
    p[n++] = prim(-296, 144, -112, 208, 24, 24, 1);   /* 1: left panel body */
    p[n++] = prim(-198, 142, -180, 164, 240, 552, 1); /* 2: a digit of its text */
    p[n++] = prim(-96, 136, -88, 144, 24, 24, 1);     /* 3: middle panel corner */
    p[n++] = prim(-88, 144, 88, 208, 24, 24, 1);      /* 4: middle panel body */
    p[n++] = prim(112, 136, 120, 144, 24, 24, 1);     /* 5: right panel corner */
    p[n++] = prim(120, 144, 296, 208, 24, 24, 1);     /* 6: right panel body */
    p[n++] = prim(-96, -216, 96, -140, 24, 24, 1);    /* 7: enemy panel at the top */
    p[n++] = prim(-320, -240, 320, 240, 0, 0, 0);     /* 8: a fade: solid, screen sized */
    p[n++] = prim(-320, -240, 320, 240, 256, 192, 1); /* 9: a vignette: low resolution, screen sized */
    p[n++] = prim(-320, -240, 320, 240, 640, 480, 2); /* 10: a screen capture */

    port_display_gx_frame(0, 1, 1);
    port_display_set_scene(3);
    port_display_hud_assign(p, n, a);
    check(a[1] == PORT_ANCHOR_LEFT && a[2] == PORT_ANCHOR_LEFT, "a panel with its text and a window frame piece sticks to the left edge");
    check(a[0] == a[1], "a corner piece that only touches the panel body gets the panel's anchor");
    check(a[3] == PORT_ANCHOR_CENTER && a[4] == PORT_ANCHOR_CENTER, "the panel in the middle stays in the middle");
    check(a[5] == PORT_ANCHOR_RIGHT && a[6] == PORT_ANCHOR_RIGHT, "a panel at the right sticks to the right edge");
    check(a[7] == PORT_ANCHOR_CENTER, "the enemy's panel at the top centre stays centred");
    check(a[3] != a[1] && a[3] != a[5], "neighbouring panels 16 units apart are separate groups");
    check(a[8] == PORT_ANCHOR_STRETCH, "a solid screen-sized fill covers the screen");
    check(a[9] == PORT_ANCHOR_STRETCH, "a low-resolution full-screen texture covers the screen");
    check(a[10] == PORT_ANCHOR_STRETCH, "a screen capture covers the screen");

    /* a window almost as wide as the screen is not a left or right window */
    n = 0;
    p[n++] = prim(-296, -224, -288, -216, 24, 24, 1);
    p[n++] = prim(-288, -224, 288, -216, 24, 24, 1);
    p[n++] = prim(288, -224, 296, -216, 24, 24, 1);
    port_display_hud_assign(p, n, a);
    check(a[0] == PORT_ANCHOR_CENTER && a[1] == PORT_ANCHOR_CENTER && a[2] == PORT_ANCHOR_CENTER, "a 592 units wide window stays centred");

    /* a full-screen picture composes the screen: everything stays in the middle, fills still cover */
    n = 0;
    p[n++] = prim(-320, -240, 320, 240, 640, 480, 1); /* the picture */
    p[n++] = prim(-304, 128, -176, 224, 24, 24, 1);   /* a left panel */
    p[n++] = prim(180, 128, 300, 224, 24, 24, 1);     /* a right panel */
    p[n++] = prim(-320, -240, 320, 240, 0, 0, 0);     /* a fade */
    port_display_hud_assign(p, n, a);
    check(a[0] == PORT_ANCHOR_CENTER && a[1] == PORT_ANCHOR_CENTER && a[2] == PORT_ANCHOR_CENTER,
          "a 640x480 picture and everything on its screen stay in the middle");
    check(a[3] == PORT_ANCHOR_STRETCH, "a fade over a composed screen still covers the whole screen");

    /* scenes laid out as one 4:3 composition keep everything in the middle without a picture */
    n = 0;
    p[n++] = prim(-304, 128, -176, 224, 24, 24, 1);
    port_display_set_scene(5);
    port_display_hud_assign(p, n, a);
    check(a[0] == PORT_ANCHOR_CENTER, "the story scene's portrait frame stays in the middle");
    port_display_set_scene(1);
    port_display_hud_assign(p, n, a);
    check(a[0] == PORT_ANCHOR_CENTER, "the card menu's panels stay in the middle");

    /* the centred HUD setting */
    port_display_set_scene(3);
    port_display_gx_frame(0, 1, 0);
    n = 0;
    p[n++] = prim(-304, 128, -176, 224, 24, 24, 1);
    port_display_hud_assign(p, n, a);
    check(a[0] == PORT_ANCHOR_CENTER, "with hud_anchor = center a left panel stays in the middle");

    port_display_set_scene(0);
    port_display_gx_frame(0, 0, 1);
}

/*
 * Stability of the anchors from one frame to the next (port/docs/display.md, "Anchor changes"): an item drawn over a 3D object moves
 * with the camera and must neither take an anchor of its own nor change the panels' anchors; an item that blinks next to a window must
 * not flip the window between two anchors. Each loop step is one frame (a HUD pass).
 */
static void test_hud_stability(void)
{
    PortHudPrim p[8];
    PortAnchor a[8];
    unsigned passes, groups, changes0, changes1, holds;
    int n, f, ok_marker = 1, ok_panels = 1, ok_blink = 1;

    port_display_gx_frame(0, 1, 1);
    port_display_set_scene(3);

    /* a target marker that touches the left panel: it follows the 3D view, the panel keeps its anchor */
    n = 0;
    p[n++] = prim(-296, 144, -112, 208, 24, 24, 1); /* left panel */
    p[n++] = prim(-140, 120, -76, 184, 192, 64, 1); /* a target marker over a monster, overlapping the panel's corner */
    p[1].track = 1;
    port_display_hud_assign(p, n, a);
    check(a[0] == PORT_ANCHOR_LEFT, "a left panel touched by a target marker still sticks to the left edge");
    check(a[1] == PORT_ANCHOR_TRACK, "a target marker drawn over a 3D object follows the 3D view (TRACK), it is not anchored");

    /* the marker sweeps across the screen as the camera turns: 60 frames from x -250 to +250 */
    port_display_set_pass(PORT_PASS_HUD);
    port_display_hud_stats(&passes, &groups, &changes0, &holds);
    for (f = 0; f < 60; f++) {
        float x = -250.0f + (float)f * 500.0f / 59.0f;

        port_display_set_pass(PORT_PASS_HUD);
        n = 0;
        p[n++] = prim(-296, 144, -112, 208, 24, 24, 1); /* left panel */
        p[n++] = prim(-88, 144, 88, 208, 24, 24, 1);    /* middle panel */
        p[n++] = prim(120, 144, 296, 208, 24, 24, 1);   /* right panel */
        p[n++] = prim(x - 32, 110, x + 32, 174, 192, 64, 1);
        p[3].track = 1;
        port_display_hud_assign(p, n, a);
        ok_marker &= a[3] == PORT_ANCHOR_TRACK;
        ok_panels &= a[0] == PORT_ANCHOR_LEFT && a[1] == PORT_ANCHOR_CENTER && a[2] == PORT_ANCHOR_RIGHT;
    }
    port_display_hud_stats(&passes, &groups, &changes1, &holds);
    check(ok_marker, "a target marker sweeping across all three thirds is TRACK in every frame");
    check(ok_panels, "the three panels keep left, centre and right while the marker passes over and between them");
    check(changes1 == changes0, "no group changed its anchor from one frame to the next during the sweep");

    /* a window whose centre is between the thresholds (-100) with an icon that blinks at its left edge (centre -115 while shown) */
    for (f = 0; f < 20; f++) {
        port_display_set_pass(PORT_PASS_HUD);
        n = 0;
        p[n++] = prim(-180, -40, -20, 20, 24, 24, 1);
        if (f % 2 == 0) {
            p[n++] = prim(-210, -30, -180, 0, 32, 32, 1); /* the blinking icon, touching the window */
        }
        port_display_hud_assign(p, n, a);
        ok_blink &= a[0] == PORT_ANCHOR_LEFT;
    }
    check(ok_blink, "an icon blinking at a window's edge does not flip the window between left and centre");

    /* the map's menus: a left window and a right window; for one frame a third window, opening, grows into both and the three make one
     * group wider than 540 units (the rule says centre); then it is back to its size. Nobody may jump for that one frame. */
    {
        int ok_hold = 1, ok_after = 1;

        port_display_hud_stats(&passes, &groups, &changes0, &holds);
        for (f = 0; f < 6; f++) {
            port_display_set_pass(PORT_PASS_HUD);
            n = 0;
            p[n++] = prim(-304, -224, 70, 224, 24, 24, 1); /* the big left window */
            p[n++] = prim(106, 68, 234, 100, 24, 24, 1);   /* a small right window */
            if (f == 3) {
                p[n++] = prim(47, -152, 240, 80, 24, 24, 1); /* the opening window touching both */
            } else {
                p[n++] = prim(80, -152, 221, 20, 24, 24, 1); /* its normal size: right */
            }
            port_display_hud_assign(p, n, a);
            if (f == 3) {
                ok_hold &= a[0] == PORT_ANCHOR_LEFT && a[1] == PORT_ANCHOR_RIGHT && a[2] == PORT_ANCHOR_RIGHT;
            } else if (f > 0) {
                ok_after &= a[0] == PORT_ANCHOR_LEFT && a[1] == PORT_ANCHOR_RIGHT && a[2] == PORT_ANCHOR_RIGHT;
            }
        }
        port_display_hud_stats(&passes, &groups, &changes1, &holds);
        check(ok_hold, "windows that touch for one frame (one group, rule: centre) stay where they were in that frame");
        check(ok_after && changes1 == changes0, "and no window changed its anchor from one frame to the next");
    }

    /* a real change: a window moves from the left third to the middle and stays: it follows one frame later */
    {
        PortAnchor seen[4];

        for (f = 0; f < 4; f++) {
            float x = f == 0 ? -250.0f : -40.0f;

            port_display_set_pass(PORT_PASS_HUD);
            p[0] = prim(x - 60, -20, x + 60, 20, 24, 24, 1);
            port_display_hud_assign(p, 1, a);
            seen[f] = a[0];
        }
        /* the window jumped (the box does not overlap its old place): it is a new prim on the screen and takes the rule at once */
        check(seen[0] == PORT_ANCHOR_LEFT && seen[1] == PORT_ANCHOR_CENTER && seen[3] == PORT_ANCHOR_CENTER,
              "a window that moves to another place takes its new anchor at once");
        for (f = 0; f < 4; f++) {
            port_display_set_pass(PORT_PASS_HUD);
            if (f == 0) {
                p[0] = prim(-250, -20, -50, 20, 24, 24, 1); /* centre -150: left */
            } else {
                p[0] = prim(-135, -20, 15, 20, 24, 24, 1); /* slid right, overlapping its old place: centre -60 is the middle */
            }
            port_display_hud_assign(p, 1, a);
            seen[f] = a[0];
        }
        check(seen[0] == PORT_ANCHOR_LEFT && seen[1] == PORT_ANCHOR_LEFT && seen[2] == PORT_ANCHOR_CENTER && seen[3] == PORT_ANCHOR_CENTER,
              "a window that slides into the middle and stays there is centred one frame later");
    }

    /* frame generation leaves the HUD's projections alone (port_framegen.c make_interp): the display layer knows them by value */
    if (port_display_wide_factor() < 0.999f) {
        float as = port_display_wide_factor();
        f32 m[4][4];
        float hud_left[6], hud_center[6], other[6];

        memset(m, 0, sizeof(m));
        m[0][0] = 2.0f / 640.0f, m[1][1] = 2.0f / 480.0f, m[2][2] = -1.0f / 16384.0f, m[2][3] = -1.0f, m[3][3] = 1.0f;
        port_display_set_pass(PORT_PASS_HUD);
        port_GXSetViewport(0.0f, 0.0f, 640.0f, 480.0f, 0.0f, 1.0f); /* the HUD camera's full-screen viewport */
        port_GXSetProjection(m, GX_ORTHOGRAPHIC);
        port_display_hud_apply(PORT_ANCHOR_LEFT);
        port_display_hud_apply(PORT_ANCHOR_RIGHT);
        port_display_hud_apply(PORT_ANCHOR_CENTER);
        port_display_set_pass(PORT_PASS_NONE);
        hud_left[0] = m[0][0] * as, hud_left[1] = 0.0f * as - (1.0f - as), hud_left[2] = m[1][1], hud_left[3] = 0.0f;
        hud_left[4] = m[2][2], hud_left[5] = m[2][3];
        memcpy(hud_center, hud_left, sizeof(hud_left));
        hud_center[1] = 0.0f;
        memcpy(other, hud_left, sizeof(hud_left));
        other[0] = 0.0082262f, other[1] = 0.0020214f, other[2] = 0.010962f; /* a shadow camera's projection (battle, flight recording) */
        check(port_display_hud_projection(hud_left) && port_display_hud_projection(hud_center),
              "the HUD's left and centre projections are known to frame generation as HUD projections");
        check(!port_display_hud_projection(other), "another orthographic camera (a shadow map's) is not taken for the HUD's");
    } else {
        printf("[selftest] (the HUD projection checks need a window wider than 4:3: skipped)\n");
    }
    port_display_set_pass(PORT_PASS_NONE);
    port_display_set_scene(0);
    port_display_gx_frame(0, 0, 1);
}

/*
 * The selection cursor (port/docs/display.md, "Anchor changes", cause 4). The base menu's REPLENISH and HEALING screens have a window at the
 * left edge (the garrison) and one at the right (the supply unit's message) 8 units apart. The cursor's pieces belong to the left window,
 * stick out of it, and pulse from 16 to 18 units for 7 frames of every 20 (unit_80026718.c hud_draw_tile_cursor: size 0x10, 0x12 when the frame
 * counter modulo 20 is above 12). At 18 the piece next to the right window came within the 2 units of the touch margin, so for those 7 frames
 * the two windows were one group (wider than 540 units: the middle) and everything on the screen jumped, every 20 frames.
 */
static PortHudPrim cursor_piece(float x0, float y0, float x1, float y1)
{
    PortHudPrim p = prim(x0, y0, x1, y1, 256, 256, 1);

    p.cursor = 1;
    return p;
}

static void test_hud_cursor(void)
{
    PortHudPrim p[4];
    PortAnchor a[4];
    unsigned passes, groups, changes0, changes1, holds;
    int n, f, pass, ok_anchor, ok_piece, flips_unmarked = 0;

    port_display_gx_frame(0, 1, 1);
    port_display_set_pass(PORT_PASS_NONE);

    /* the garrison screen: 100 frames, five pulses; then the same with the pieces not marked as the cursor's (what happened before) */
    for (pass = 0; pass < 2; pass++) {
        port_display_set_scene(pass == 0 ? 6 : 7); /* a new screen: nothing is remembered */
        port_display_set_pass(PORT_PASS_HUD);
        port_display_hud_stats(&passes, &groups, &changes0, &holds);
        ok_anchor = ok_piece = 1;
        for (f = 0; f < 100; f++) {
            int size = f % 20 > 12 ? 18 : 16;

            port_display_set_pass(PORT_PASS_HUD);
            n = 0;
            p[n++] = prim(-304, -224, -24, 224, 24, 24, 1); /* 0: the left window (centre -164: left) */
            p[n++] = prim(-16, -152, 304, 4, 24, 24, 1);    /* 1: the right window (centre 144: right) */
            p[n++] = cursor_piece(-35, -80 - size / 2, -35 + size, -80 + size / 2); /* 2: the cursor's right piece: -19 or -17 at its right edge */
            p[2].cursor = pass == 0;
            port_display_hud_assign(p, n, a);
            if (pass == 0) {
                ok_anchor &= a[0] == PORT_ANCHOR_LEFT && a[1] == PORT_ANCHOR_RIGHT;
                ok_piece &= a[2] == PORT_ANCHOR_LEFT;
            } else {
                flips_unmarked += a[0] != PORT_ANCHOR_LEFT || a[1] != PORT_ANCHOR_RIGHT;
            }
        }
        port_display_hud_stats(&passes, &groups, &changes1, &holds);
        if (pass == 0) {
            check(ok_anchor, "garrison screen: the left and right windows keep their edges while the cursor's piece pulses next to the right window");
            check(ok_piece && changes1 == changes0, "and the piece stays with its own window, no group changes its anchor in 100 frames");
        }
    }
    check(flips_unmarked > 0, "(the same piece not marked as the cursor's does join the windows for some frames: the test reproduces the flip)");

    /* the piece touches the right window and overlaps the left one: it goes with the left; touching only: with the one it touches */
    port_display_set_scene(6);
    port_display_set_pass(PORT_PASS_HUD);
    n = 0;
    p[n++] = prim(-304, -224, -24, 224, 24, 24, 1);
    p[n++] = prim(-16, -152, 304, 4, 24, 24, 1);
    p[n++] = cursor_piece(-35, -90, -17, -72);
    port_display_hud_assign(p, n, a);
    check(a[2] == a[0] && a[0] == PORT_ANCHOR_LEFT && a[1] == PORT_ANCHOR_RIGHT, "a cursor piece goes with the window it overlaps, not with the one it touches");
    port_display_set_pass(PORT_PASS_HUD);
    n = 0;
    p[n++] = prim(-16, -152, 304, 4, 24, 24, 1);
    p[n++] = cursor_piece(-35, -90, -17, -72);
    port_display_hud_assign(p, n, a);
    check(a[1] == a[0] && a[0] == PORT_ANCHOR_RIGHT, "and with the nearest one it touches when it overlaps none");

    /* the cursor does not move its window's box: a window just inside the middle third stays there when a piece sticks out on the left */
    for (pass = 0; pass < 2; pass++) {
        port_display_set_scene(pass == 0 ? 6 : 7);
        ok_anchor = 1;
        for (f = 0; f < 10; f++) {
            port_display_set_pass(PORT_PASS_HUD);
            n = 0;
            p[n++] = prim(-210, -40, -1, 40, 24, 24, 1);    /* centre -105.5: the middle (the left third starts at -110) */
            p[n++] = cursor_piece(-232, -10, -208, 14);     /* sticks out 22 units to the left; with it the box's centre is -116.5 */
            p[1].cursor = pass == 0;
            port_display_hud_assign(p, n, a);
            ok_anchor &= pass == 0 ? (a[0] == PORT_ANCHOR_CENTER && a[1] == PORT_ANCHOR_CENTER) : (a[0] == a[1]);
        }
        if (pass == 0) {
            check(ok_anchor, "a cursor piece sticking out of a window does not change the window's anchor");
        }
    }

    /* a piece that touches nothing is a group of its own */
    port_display_set_scene(6);
    port_display_set_pass(PORT_PASS_HUD);
    p[0] = cursor_piece(-300, -10, -282, 8);
    port_display_hud_assign(p, 1, a);
    check(a[0] == PORT_ANCHOR_LEFT, "a cursor piece with no window near it is anchored by its own place");

    port_display_set_pass(PORT_PASS_NONE);
    port_display_set_scene(0);
    port_display_gx_frame(0, 0, 1);
}

/* The sub-viewport snap (port_display_snap_viewport): the shadow map's 512x512 pass at framebuffer sizes where Aurora's scale is not exact. */
static void test_viewport_snap(void)
{
    static const int sizes[][2] = { { 853, 480 }, { 1366, 768 }, { 1706, 960 }, { 3413, 1920 }, { 1280, 720 }, { 1920, 1080 }, { 2560, 1920 }, { 640, 480 }, { 1000, 562 } };
    unsigned i;
    int exact_unchanged = 1, covers = 1, whole = 1, small = 1, changed = 0;

    for (i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        float sx = (float)sizes[i][0] / 640.0f, sy = (float)sizes[i][1] / 480.0f;
        float l = 0, t = 0, w = 512, h = 512;
        float r0 = (l + w) * sx, b0 = (t + h) * sy;
        float r, b;

        port_display_snap_viewport(sizes[i][0], sizes[i][1], &l, &t, &w, &h);
        r = (l + w) * sx;
        b = (t + h) * sy;
        covers &= l <= 0.001f && t <= 0.001f && r >= r0 - 0.01f && b >= b0 - 0.01f; /* never smaller than the game's viewport */
        whole &= fabsf(r - roundf(r)) < 0.01f && fabsf(b - roundf(b)) < 0.01f;       /* its edges lie on pixel borders */
        small &= r - r0 < 1.01f && b - b0 < 1.01f;                                   /* and it grew by less than a pixel */
        if (fabsf(r0 - roundf(r0)) < 0.001f && fabsf(b0 - roundf(b0)) < 0.001f) {
            exact_unchanged &= fabsf(w - 512.0f) < 0.0001f && fabsf(h - 512.0f) < 0.0001f; /* exact sizes pass through */
        } else {
            changed++;
        }
    }
    check(exact_unchanged, "viewport snap: a viewport that already lies on pixel borders (640x480, 1280x720, 1920x1080, 2560x1920) is unchanged");
    check(changed == 5 && covers, "viewport snap: at 853x480, 1000x562, 1366x768, 1706x960 and 3413x1920 it grows, and never gets smaller than the game's viewport");
    check(whole && small, "viewport snap: the snapped edges are whole pixels and it grew by less than one pixel");
}

int port_selftest_display(void)
{
    failures = 0;
    test_viewport_snap();
    test_settings();
    test_hud_rule();
    test_hud_stability();
    test_hud_cursor();
    return failures;
}
