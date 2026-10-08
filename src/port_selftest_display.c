/*
 * Self test of the display layer (--selftest, called from port_selftest.c): the settings store (types, ranges, sources, the
 * file) and the HUD anchoring rule (clusters, fills, pictures, composed scenes). The rule is pure: it sees prim boxes, so the
 * tests need no window.
 */
#include "port_loop.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

int port_selftest_display(void)
{
    failures = 0;
    test_settings();
    test_hud_rule();
    return failures;
}
