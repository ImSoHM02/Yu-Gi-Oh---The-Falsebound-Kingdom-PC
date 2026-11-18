/*
 * Self test of the mouse (--selftest, called from port_selftest.c; docs/mouse.md): the screen mapping at the three display
 * modes and several window sizes, the click state machine, injected events reaching the pad as buttons, triggers and C stick
 * values, what the settings menu captures, and the map pointer's placement and box. Events go through Aurora's input router
 * (synthetic mouse source, and a real SDL event through the pump), the same path a mouse takes.
 */
#include "port_loop.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_timer.h>
#include <SDL3/SDL_video.h>
#include <aurora/aurora.h>
#include <aurora/event.h>
#include <dolphin/pad.h>
#include <game/battle_types.h>
#include <game/game.h>
#include <game/map.h>
#include <game/card_data.h>
#include <game/hub.h>
#include <game/card_menu.h>

#include "port_display.h"
#include "port_display_gx.h"
#include "port_input.h"
#include "port_menu.h"
#include "port_mouse.h"
#include "port_mouse_game.h"
#include "port_settings.h"
#include "port_mods_fs.h"

u32 port_PADRead(PADStatus* status); /* port_input.c: HSD's pad read, the mouse added to port 0 */

static int failures;

static void check(int ok, const char* what)
{
    printf("[selftest] %s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) {
        failures++;
    }
}

/*
 * What the tests assume. A user's settings file may differ (a wide display, a rebound or disabled mouse...), so every setting they read is
 * put to its default for the run and restored at the end: the mouse's own (mouse.*), the key bindings (a button bound to Mouse1 changes who
 * presses A) and display.aspect (which decides how the pointer maps to the picture; the display module is told as well).
 */
typedef struct SavedSetting {
    char key[48];
    int kind;
    int i;
    float f;
    char s[260];
} SavedSetting;

static SavedSetting g_saved[200];
static int g_saved_n;
static PortAspect g_saved_aspect;

static int isolated_key(const char* key)
{
    return strncmp(key, "mouse.", 6) == 0 || strncmp(key, "input.key.", 10) == 0 || strcmp(key, "display.aspect") == 0;
}

static void isolate_settings(void)
{
    int i;

    g_saved_n = 0;
    for (i = 0; i < port_settings_count() && g_saved_n < (int)(sizeof(g_saved) / sizeof(g_saved[0])); i++) {
        const PortSettingDef* d = port_settings_def_at(i);
        SavedSetting* s;

        if (d == NULL || !isolated_key(d->key)) {
            continue;
        }
        s = &g_saved[g_saved_n++];
        snprintf(s->key, sizeof(s->key), "%s", d->key);
        s->kind = (int)d->kind;
        s->i = d->kind == PORT_SETTING_FLOAT || d->kind == PORT_SETTING_STRING ? 0 : port_settings_get_int(d->key);
        s->f = d->kind == PORT_SETTING_FLOAT ? port_settings_get_float(d->key) : 0.0f;
        snprintf(s->s, sizeof(s->s), "%s", d->kind == PORT_SETTING_STRING ? port_settings_get_string(d->key) : "");
        port_settings_reset(d->key);
    }
    port_settings_set_int("mouse.enabled", 1); /* off by default (experimental); the tests below use it on */
    g_saved_aspect = port_display_test_set_aspect(PORT_ASPECT_43);
}

static void restore_settings(void)
{
    int i;

    for (i = 0; i < g_saved_n; i++) {
        const SavedSetting* s = &g_saved[i];

        if (s->kind == PORT_SETTING_FLOAT) {
            port_settings_set_float(s->key, s->f);
        } else if (s->kind == PORT_SETTING_STRING) {
            port_settings_set_string(s->key, s->s);
        } else {
            port_settings_set_int(s->key, s->i);
        }
    }
    port_display_test_set_aspect(g_saved_aspect);
    g_saved_n = 0;
}

static int near(float a, float b, float eps)
{
    return fabsf(a - b) <= eps;
}

static void set(const char* key, const char* text)
{
    char err[160];

    if (!port_settings_set_text(key, text, PORT_SETTING_FROM_USER, err, (int)sizeof(err))) {
        printf("[selftest]   setting %s=%s refused: %s\n", key, text, err);
    }
}

/* One game tick of the mouse layer and a read of the pad, as the main loop does them. */
static PADStatus tick(int frame, int hold, int zoom, int rotate)
{
    PortMouseTickContext ctx = { hold, zoom, rotate };
    PADStatus st[PAD_CHANMAX];

    port_mouse_begin_frame(frame, &ctx);
    port_PADRead(st);
    return st[PAD_CHAN0];
}

/* ---- the mapping ---------------------------------------------------------------------------------------------------------- */

static void test_mapping(void)
{
    static const struct {
        int aspect;
        float w, h;
    } cases[] = {
        { PORT_ASPECT_43, 1280, 960 }, { PORT_ASPECT_43, 1600, 900 },  { PORT_ASPECT_43, 1000, 1000 }, { PORT_ASPECT_WIDE, 1600, 900 },
        { PORT_ASPECT_WIDE, 2560, 1080 }, { PORT_ASPECT_WIDE, 1000, 1000 }, { PORT_ASPECT_WIDE, 1280, 960 }, { PORT_ASPECT_STRETCH, 1600, 900 },
        { PORT_ASPECT_STRETCH, 800, 1000 }, { PORT_ASPECT_43, 640, 480 }, { PORT_ASPECT_WIDE, 1920, 1080 },
    };
    float vx, vy, a, wx, wy;
    int in, i, ok = 1, round_trips = 0;

    /* 4:3 in a 4:3 window: the window is the picture */
    in = port_mouse_map_to_view(640, 480, 1280, 960, PORT_ASPECT_43, &vx, &vy, &a);
    check(in && near(vx, 0, 1e-3f) && near(vy, 0, 1e-3f) && a == 1.0f, "4:3, 1280x960: the centre of the window is the centre of the picture");
    port_mouse_map_to_view(0, 0, 1280, 960, PORT_ASPECT_43, &vx, &vy, &a);
    check(near(vx, -320, 1e-3f) && near(vy, 240, 1e-3f), "4:3, 1280x960: the top left corner is (-320, 240), y up");
    port_mouse_map_to_view(1280, 960, 1280, 960, PORT_ASPECT_43, &vx, &vy, &a);
    check(near(vx, 320, 1e-3f) && near(vy, -240, 1e-3f), "4:3, 1280x960: the bottom right corner is (320, -240)");

    /* 4:3 picture in a 16:9 window: pillarbox of 200 pixels each side at 1600x900 */
    in = port_mouse_map_to_view(200, 0, 1600, 900, PORT_ASPECT_43, &vx, &vy, &a);
    check(in && near(vx, -320, 1e-3f) && near(vy, 240, 1e-3f) && a == 1.0f, "4:3, 1600x900: the picture starts after the 200 pixel bar");
    in = port_mouse_map_to_view(100, 450, 1600, 900, PORT_ASPECT_43, &vx, &vy, &a);
    check(!in && near(vx, -320, 1e-3f) && near(vy, 0, 1e-3f), "4:3, 1600x900: a point on the bar is off the picture and clamps to its edge");
    in = port_mouse_map_to_view(800, 450, 1600, 900, PORT_ASPECT_43, &vx, &vy, &a);
    check(in && near(vx, 0, 1e-3f) && near(vy, 0, 1e-3f), "4:3, 1600x900: the centre");
    /* taller than 4:3: letterbox, 125 pixels top and bottom at 1000x1000 */
    in = port_mouse_map_to_view(500, 125, 1000, 1000, PORT_ASPECT_43, &vx, &vy, &a);
    check(in && near(vx, 0, 1e-3f) && near(vy, 240, 1e-3f), "4:3, 1000x1000: the picture starts after the 125 pixel bar at the top");
    in = port_mouse_map_to_view(500, 50, 1000, 1000, PORT_ASPECT_43, &vx, &vy, &a);
    check(!in && near(vy, 240, 1e-3f), "4:3, 1000x1000: above the picture is off it");

    /* wide: 16:9 shows the picture 0.75 of the width: x spans +-320/0.75 */
    in = port_mouse_map_to_view(0, 0, 1600, 900, PORT_ASPECT_WIDE, &vx, &vy, &a);
    check(in && near(a, 0.75f, 1e-4f) && near(vx, -320.0f / 0.75f, 1e-2f) && near(vy, 240, 1e-3f), "wide, 1600x900: the window's left edge is x = -426.7 (Hor+), a = 0.75");
    port_mouse_map_to_view(1400, 450, 1600, 900, PORT_ASPECT_WIDE, &vx, &vy, &a);
    check(near(vx, 320, 1e-2f) && near(vy, 0, 1e-3f), "wide, 1600x900: x = 320 (the old picture's right edge) is at 1400 pixels");
    port_mouse_map_to_view(0, 0, 2560, 1080, PORT_ASPECT_WIDE, &vx, &vy, &a);
    check(near(a, (4.0f / 3.0f) * 1080.0f / 2560.0f, 1e-4f) && near(vx, -320.0f / a, 1e-2f), "wide, 2560x1080 (21:9): a = 0.5625");
    in = port_mouse_map_to_view(500, 125, 1000, 1000, PORT_ASPECT_WIDE, &vx, &vy, &a);
    check(in && a == 1.0f && near(vy, 240, 1e-3f), "wide in a window taller than 4:3 is the 4:3 picture (nothing to widen)");
    port_mouse_map_to_view(1280, 960, 1280, 960, PORT_ASPECT_WIDE, &vx, &vy, &a);
    check(a == 1.0f && near(vx, 320, 1e-3f), "wide in a 4:3 window: a = 1");

    /* stretch: the whole window is the picture */
    in = port_mouse_map_to_view(1600, 900, 1600, 900, PORT_ASPECT_STRETCH, &vx, &vy, &a);
    check(in && a == 1.0f && near(vx, 320, 1e-3f) && near(vy, -240, 1e-3f), "stretch, 1600x900: the window corner is the picture corner");
    port_mouse_map_to_view(400, 500, 800, 1000, PORT_ASPECT_STRETCH, &vx, &vy, &a);
    check(near(vx, 0, 1e-3f) && near(vy, 0, 1e-3f), "stretch, 800x1000: the centre");

    /* round trips on a grid inside the picture */
    for (i = 0; i < (int)(sizeof(cases) / sizeof(cases[0])); i++) {
        int gx, gy;

        for (gx = -4; gx <= 4; gx++) {
            for (gy = -4; gy <= 4; gy++) {
                float px = (float)gx * 70.0f, py = (float)gy * 55.0f;
                float x2, y2, a2;

                if (!port_mouse_view_to_window(px, py, cases[i].w, cases[i].h, cases[i].aspect, &wx, &wy)) {
                    continue; /* beyond the picture (a wide x in a 4:3 mode) */
                }
                port_mouse_map_to_view(wx, wy, cases[i].w, cases[i].h, cases[i].aspect, &x2, &y2, &a2);
                round_trips++;
                if (!near(x2, px, 0.02f) || !near(y2, py, 0.02f)) {
                    ok = 0;
                    printf("[selftest]   round trip failed: aspect %d %gx%g (%g, %g) -> window (%g, %g) -> (%g, %g)\n", cases[i].aspect,
                           cases[i].w, cases[i].h, px, py, wx, wy, x2, y2);
                }
            }
        }
    }
    check(ok && round_trips > 400, "view -> window -> view round trips on a grid, 11 modes and window sizes");

    /* The pad's and the mouse's boxes of the map pointer */
    {
        PortMapBox b;

        port_map_box_pad(1.0f, &b);
        check(b.x_max == 230.0f && b.y_max == 50.0f && b.y_min == -150.0f, "the pad's box on a 4:3 picture is the game's own (+-230, -150..50)");
        port_map_box_pad(0.75f, &b);
        check(near(b.x_max, 230.0f / 0.75f, 1e-3f) && b.y_max == 50.0f && b.y_min == -150.0f, "on a 16:9 picture the pad reaches the same share of the wider width (306.7)");
        port_map_box_mouse(1.0f, 1, 1.0e6f, &b);
        check(near(b.x_max, 320.0f * 0.94f, 1e-3f) && near(b.y_min, -240.0f * 0.94f, 1e-3f) && near(b.y_max, 240.0f * 0.94f, 1e-3f),
              "the mouse's box with edge scrolling is the screen less a 3 percent band");
        port_map_box_mouse(0.75f, 1, 1.0e6f, &b);
        check(near(b.x_max, 320.0f / 0.75f * 0.94f, 1e-2f), "and it widens with the picture");
        port_map_box_mouse(1.0f, 1, 100.0f, &b);
        check(near(b.y_max, 81.0f, 1e-3f), "a horizon at y = 100 keeps the pointer's top at 81");
        port_map_box_mouse(1.0f, 0, 1.0e6f, &b);
        check(b.x_max > 320.0f && b.y_min < -240.0f && b.y_max > 240.0f, "without edge scrolling the box is larger than the screen (nothing is beyond it)");
    }
}

/* ---- the click state machine ----------------------------------------------------------------------------------------------- */

static void test_state_machine(void)
{
    PortMouseButtonState b = { 0, 0, 0 };
    int seq[8];
    int i;

    /* a click that went down and up between two ticks */
    b.down = 1;
    b.pending = 1;
    b.down = 0;
    for (i = 0; i < 4; i++) {
        seq[i] = port_mouse_button_tick(&b, 0);
    }
    check(seq[0] == 1 && seq[1] == 0 && seq[2] == 0 && seq[3] == 0, "a click shorter than a tick is one whole tick of press");
    /* held */
    memset(&b, 0, sizeof(b));
    b.down = 1;
    b.pending = 1;
    for (i = 0; i < 3; i++) {
        seq[i] = port_mouse_button_tick(&b, 0);
    }
    b.down = 0;
    seq[3] = port_mouse_button_tick(&b, 0);
    check(seq[0] == 1 && seq[1] == 1 && seq[2] == 1 && seq[3] == 0, "a held button stays down for as long as it is held");
    /* two quick clicks in one tick */
    memset(&b, 0, sizeof(b));
    b.pending = 2;
    for (i = 0; i < 5; i++) {
        seq[i] = port_mouse_button_tick(&b, 0);
    }
    check(seq[0] == 1 && seq[1] == 0 && seq[2] == 1 && seq[3] == 0 && seq[4] == 0, "two clicks in one tick are two presses with a release between");
    /* the hold */
    memset(&b, 0, sizeof(b));
    b.down = 1;
    b.pending = 1;
    seq[0] = port_mouse_button_tick(&b, 1);
    seq[1] = port_mouse_button_tick(&b, 1);
    seq[2] = port_mouse_button_tick(&b, 0);
    check(seq[0] == 0 && seq[1] == 0 && seq[2] == 1 && b.pending == 0, "a press is held back while the gate is on and shown at once after it");
    /* a press that was already shown is not taken back by the gate */
    memset(&b, 0, sizeof(b));
    b.down = 1;
    b.pending = 1;
    port_mouse_button_tick(&b, 0);
    seq[0] = port_mouse_button_tick(&b, 1);
    check(seq[0] == 1, "the gate does not release a button the game already sees");
}

/* ---- injected events -> the pad ---------------------------------------------------------------------------------------------- */

static void test_pad(void)
{
    PADStatus st;
    unsigned before;
    unsigned short b;
    signed char cx, cy;
    unsigned char tl, tr;
    int f = 100;

    port_mouse_test_reset();
    port_mouse_inject_move_permille(500, 500);
    port_mouse_inject_button(1, 1);
    st = tick(f++, 0, 0, 0);
    check((st.button & PAD_BUTTON_A) != 0, "a left click is A at the PAD source");
    port_mouse_inject_button(1, 0);
    st = tick(f++, 0, 0, 0);
    check((st.button & (PAD_BUTTON_A | PAD_BUTTON_B)) == 0, "and it is released with the button");

    port_mouse_inject_button(1, 1);
    port_mouse_inject_button(1, 0);
    st = tick(f++, 0, 0, 0);
    check((st.button & PAD_BUTTON_A) != 0, "a click that came and went between two ticks is still a press");
    st = tick(f++, 0, 0, 0);
    check((st.button & PAD_BUTTON_A) == 0, "for one tick");

    port_mouse_inject_button(3, 1);
    st = tick(f++, 0, 0, 0);
    check((st.button & PAD_BUTTON_B) != 0 && (st.button & PAD_BUTTON_A) == 0, "a right click is B");
    port_mouse_inject_button(3, 0);
    tick(f++, 0, 0, 0);

    port_mouse_inject_button(2, 1);
    st = tick(f++, 0, 0, 0);
    check((st.button & PAD_BUTTON_Y) != 0 && (st.button & (PAD_BUTTON_A | PAD_BUTTON_B | PAD_BUTTON_X)) == 0, "the middle button is Y by default (in a menu: at once)");
    port_mouse_inject_button(2, 0);
    tick(f++, 0, 0, 0);
    set("mouse.middle", "none");
    port_mouse_inject_button(2, 1);
    st = tick(f++, 0, 0, 0);
    check((st.button & (PAD_BUTTON_A | PAD_BUTTON_B | PAD_BUTTON_X | PAD_BUTTON_Y)) == 0, "mouse.middle = none: it presses nothing");
    port_mouse_inject_button(2, 0);
    tick(f++, 0, 0, 0);
    port_settings_reset("mouse.middle");
    /* on the map, where holding it turns the camera, a click without a drag is the press (at the release) and a drag is not */
    port_mouse_inject_move(300.0f, 300.0f);
    port_mouse_inject_button(2, 1);
    st = tick(f++, 0, 1, 1);
    check((st.button & PAD_BUTTON_Y) == 0, "on the map the middle button is not Y while it is held down");
    port_mouse_inject_button(2, 0);
    st = tick(f++, 0, 1, 1);
    check((st.button & PAD_BUTTON_Y) != 0, "but a click that did not move presses Y when it is released");
    st = tick(f++, 0, 1, 1);
    check((st.button & PAD_BUTTON_Y) == 0, "for one tick");
    port_mouse_inject_button(2, 1);
    port_mouse_inject_move(340.0f, 310.0f);
    tick(f++, 0, 1, 1);
    port_mouse_inject_button(2, 0);
    st = tick(f++, 0, 1, 1);
    check((st.button & PAD_BUTTON_Y) == 0, "a press that moved was a drag: releasing it presses nothing");

    set("mouse.left", "x");
    port_mouse_inject_button(1, 1);
    st = tick(f++, 0, 0, 0);
    check((st.button & PAD_BUTTON_X) != 0 && (st.button & PAD_BUTTON_A) == 0, "mouse.left = x: the left click presses X");
    port_mouse_inject_button(1, 0);
    tick(f++, 0, 0, 0);
    port_settings_reset("mouse.left");

    port_mouse_inject_button(1, 1);
    st = tick(f++, 1, 0, 0);
    check((st.button & PAD_BUTTON_A) == 0, "a press is held back while the map pointer is being placed");
    st = tick(f++, 0, 0, 0);
    check((st.button & PAD_BUTTON_A) != 0, "and arrives on the next tick");
    port_mouse_inject_button(1, 0);
    tick(f++, 0, 0, 0);

    /* the title's PUSH START prompt and the opening movie wait for START only: a left click is START there (and A) */
    {
        PortMouseTickContext c = { 0, 0, 0, 1 };
        PADStatus pads[PAD_CHANMAX];

        port_mouse_inject_button(1, 1);
        port_mouse_begin_frame(f++, &c);
        port_PADRead(pads);
        check((pads[PAD_CHAN0].button & PAD_BUTTON_START) != 0 && (pads[PAD_CHAN0].button & PAD_BUTTON_A) != 0,
              "on the title's PUSH START prompt a left click is START as well as A");
        port_mouse_inject_button(1, 0);
        port_mouse_begin_frame(f++, &c);
        port_mouse_inject_button(3, 1);
        port_mouse_begin_frame(f++, &c);
        port_PADRead(pads);
        check((pads[PAD_CHAN0].button & PAD_BUTTON_START) == 0 && (pads[PAD_CHAN0].button & PAD_BUTTON_B) != 0, "a right click is not START");
        port_mouse_inject_button(3, 0);
        tick(f++, 0, 0, 0);
        st = tick(f++, 0, 0, 0);
        check((st.button & PAD_BUTTON_START) == 0, "and elsewhere no click is START");
    }

    /* disabled */
    set("mouse.enabled", "false");
    port_mouse_inject_button(1, 1);
    st = tick(f++, 0, 0, 0);
    check((st.button & PAD_BUTTON_A) == 0, "mouse.enabled = false: no click reaches the game");
    port_mouse_inject_button(1, 0);
    tick(f++, 0, 0, 0);
    port_settings_set_int("mouse.enabled", 1);

    /* a mouse button bound in the Controls table is the PAD layer's: this layer must not press a second button */
    before = port_settings_generation();
    port_input_assign(2, 0, "Mouse1"); /* slot 2 = X */
    check(port_settings_generation() != before, "(Mouse 1 is bound to X in the Controls table)");
    port_mouse_inject_button(1, 1);
    tick(f++, 0, 0, 0);
    port_mouse_test_peek(&b, &cx, &cy, &tl, &tr);
    check((b & PAD_BUTTON_A) == 0, "a button that is bound in the Controls table is not also A");
    port_mouse_inject_button(1, 0);
    tick(f++, 0, 0, 0);
    port_input_reset_defaults();

    /* the wheel: camera distance through the triggers. The game takes 30 off a trigger (PADClamp) and moves the camera by 0.1 per
       unit: a trigger of 180 is 15 distance units a tick, the most. One notch is zoom_step = 40 distance units. */
    port_mouse_inject_wheel(1.0f);
    st = tick(f++, 0, 1, 0);
    check(st.triggerLeft == 180 && st.triggerRight == 0 && (st.button & PAD_TRIGGER_L) == 0, "wheel up zooms in: the left trigger (15 units a tick at most), no L button");
    st = tick(f++, 0, 1, 0);
    check(st.triggerLeft == 180, "the rest of the notch comes on the next ticks (40 = 15 + 15 + 10)");
    st = tick(f++, 0, 1, 0);
    check(st.triggerLeft == 130 && st.triggerRight == 0, "the last 10 units are a trigger of 130");
    st = tick(f++, 0, 1, 0);
    check(st.triggerLeft == 0 && st.triggerRight == 0, "and then nothing");
    port_mouse_inject_wheel(-1.0f);
    st = tick(f++, 0, 1, 0);
    check(st.triggerRight == 180 && st.triggerLeft == 0, "wheel down zooms out: the right trigger");
    tick(f++, 0, 1, 0);
    tick(f++, 0, 1, 0);
    port_mouse_inject_wheel(2.0f);
    st = tick(f++, 0, 0, 0);
    check(st.triggerLeft == 0 && st.triggerRight == 0, "outside the map the wheel does nothing");
    st = tick(f++, 0, 1, 0);
    check(st.triggerLeft == 0, "and it is not saved up for later");
    set("mouse.wheel_zoom", "false");
    port_mouse_inject_wheel(1.0f);
    st = tick(f++, 0, 1, 0);
    check(st.triggerLeft == 0, "mouse.wheel_zoom = false");
    port_settings_reset("mouse.wheel_zoom");

    /* the drag: middle button held and moving turns the camera through the C stick */
    port_mouse_inject_move(300.0f, 300.0f);
    port_mouse_inject_button(2, 1);
    tick(f++, 0, 0, 1);
    port_mouse_inject_move(310.0f, 305.0f);
    st = tick(f++, 0, 0, 1);
    /* The game reads a C stick axis after Aurora's PADClamp (15 off, 0..112 mapped linearly onto 0..59, rounded down): the raw value that comes
       out as e is 15 + ceil(e * 112 / 59). A pixel is e = 2 for the yaw and 1.6 for the pitch (0.004 radians). */
    check(st.substickX == 53 && st.substickY == -31, "a drag of (10, 5) pixels is C stick (53, -31): yaw 20, pitch -8 as the game reads it");
    st = tick(f++, 0, 0, 1);
    check(st.substickX == 0 && st.substickY == 0, "the drag is spent when the mouse stops");
    port_mouse_inject_move(110.0f, 300.0f);
    st = tick(f++, 0, 0, 1);
    check(st.substickX == -127, "a fast drag is limited to full travel of the stick");
    port_mouse_inject_button(2, 0);
    port_mouse_inject_move(400.0f, 300.0f);
    st = tick(f++, 0, 0, 1);
    check(st.substickX == 0, "without the middle button a move turns nothing");
    port_mouse_inject_button(2, 1);
    port_mouse_inject_move(420.0f, 300.0f);
    st = tick(f++, 0, 0, 0);
    check(st.substickX == 0, "outside the map the drag does nothing");
    port_mouse_inject_button(2, 0);
    tick(f++, 0, 0, 0);
    port_mouse_test_reset();
}

/* ---- who gets the mouse ------------------------------------------------------------------------------------------------------ */

static void test_capture(void)
{
    unsigned n0;
    unsigned short b;
    signed char cx, cy;
    unsigned char tl, tr;
    PADStatus st;
    SDL_Event e;
    int f = 300;

    port_mouse_test_reset();
    n0 = port_mouse_test_event_count();
    port_mouse_inject_button(1, 1);
    st = tick(f++, 0, 0, 0);
    check(port_mouse_test_event_count() == n0 + 1 && (st.button & PAD_BUTTON_A) != 0, "an injected click reaches the layer through the router");

    /* the settings menu gets the mouse: Dear ImGui wants it (the pointer is over a menu window) */
    port_menu_test_force_capture_mouse(1);
    port_mouse_test_reconcile();
    st = tick(f++, 0, 0, 0);
    check((st.button & PAD_BUTTON_A) == 0, "when ImGui captures the mouse the held click is cancelled (nothing stays pressed)");
    n0 = port_mouse_test_event_count();
    port_mouse_inject_button(1, 0);
    port_mouse_inject_button(1, 1);
    st = tick(f++, 0, 0, 0);
    check(port_mouse_test_event_count() == n0 && (st.button & PAD_BUTTON_A) == 0, "and a click on the menu never reaches the game");
    port_mouse_inject_wheel(1.0f);
    port_mouse_inject_move(100.0f, 100.0f);
    check(port_mouse_test_event_count() == n0, "nor does the wheel or a move over the menu");
    port_mouse_inject_button(1, 0);
    port_menu_test_force_capture_mouse(0);
    port_mouse_test_reconcile();
    port_mouse_inject_button(1, 1);
    st = tick(f++, 0, 0, 0);
    check((st.button & PAD_BUTTON_A) != 0, "when the pointer leaves the menu the game has the mouse again");
    port_mouse_inject_button(1, 0);
    tick(f++, 0, 0, 0);

    /* a menu that is open with the pad paused */
    port_mouse_set_blocked(1);
    n0 = port_mouse_test_event_count();
    port_mouse_inject_button(1, 1);
    st = tick(f++, 0, 0, 0);
    check(port_mouse_test_event_count() == n0 && (st.button & PAD_BUTTON_A) == 0, "with the menu open (pad paused) the game ignores the mouse");
    port_mouse_inject_button(1, 0);
    port_mouse_set_blocked(0);
    tick(f++, 0, 0, 0);

    /* a scripted run takes only injected events; a real SDL event (a person at the window) is ignored */
    port_mouse_test_reset();
    port_mouse_set_hermetic(1);
    memset(&e, 0, sizeof(e));
    e.type = SDL_EVENT_MOUSE_MOTION;
    e.motion.timestamp = SDL_GetTicksNS();
    e.motion.windowID = SDL_GetWindowID(aurora_get_window());
    e.motion.x = 321.0f;
    e.motion.y = 123.0f;
    n0 = port_mouse_test_event_count();
    SDL_PushEvent(&e);
    aurora_update();
    check(port_mouse_test_event_count() == n0, "hermetic: a real mouse event is ignored");
    port_mouse_inject_move(10.0f, 20.0f);
    check(port_mouse_test_event_count() == n0 + 1, "hermetic: an injected one counts");
    check(port_mouse_test_pointer_mode() == 1, "hermetic: the system pointer stays visible");
    port_mouse_set_hermetic(0);
    e.motion.timestamp = SDL_GetTicksNS();
    e.motion.x = 400.0f;
    SDL_PushEvent(&e);
    aurora_update();
    {
        PortMouseView v;

        port_mouse_view(&v);
        check(port_mouse_test_event_count() == n0 + 2 && v.present && v.moved, "not hermetic: a real SDL mouse event goes through Aurora's router into the layer");
    }
    port_mouse_test_peek(&b, &cx, &cy, &tl, &tr);

    /* the system pointer */
    set("mouse.cursor", "hide");
    check(port_mouse_test_pointer_mode() == 3, "mouse.cursor = hide asks Aurora to hide the pointer");
    set("mouse.cursor", "auto");
    check(port_mouse_test_pointer_mode() == 2, "mouse.cursor = auto: hidden after two idle seconds");
    set("mouse.cursor", "show");
    check(port_mouse_test_pointer_mode() == 1, "mouse.cursor = show");
    set("mouse.enabled", "false");
    set("mouse.cursor", "hide");
    check(port_mouse_test_pointer_mode() == 1, "with the mouse off the pointer is never hidden");
    port_settings_set_int("mouse.enabled", 1);
    port_settings_reset("mouse.cursor");
    port_mouse_test_reset();
}

/* ---- mouse buttons in the Controls tab ----------------------------------------------------------------------------------------- */

static void sdl_mouse_button(int button, bool down)
{
    SDL_Event e;

    memset(&e, 0, sizeof(e));
    e.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
    e.button.timestamp = SDL_GetTicksNS();
    e.button.windowID = SDL_GetWindowID(aurora_get_window());
    e.button.button = (Uint8)button;
    e.button.down = down;
    e.button.x = 200.0f;
    e.button.y = 200.0f;
    SDL_PushEvent(&e);
    aurora_update();
}

static void test_bindings(void)
{
    PADStatus st;
    unsigned n0;

    port_mouse_test_reset();
    port_input_reset_defaults();
    port_input_begin_frame(0);

    /* rebinding: the next mouse button goes to the cell that waits, not to the game */
    n0 = port_mouse_test_event_count();
    port_menu_test_begin_capture(1, 1); /* slot 1 = B, keyboard cell */
    sdl_mouse_button(3, true);
    sdl_mouse_button(3, false);
    check(port_mouse_test_event_count() == n0, "while a rebind waits, a mouse button goes to the rebind and not to the mouse layer");
    port_menu_test_pump();
    check(port_menu_test_capturing() == 0 && strcmp(port_settings_get_string("input.key.b"), "Mouse3") == 0,
          "a mouse button can be captured in the Controls table (the right button: Mouse3)");

    /* bound: the PAD layer presses B for it, and the mouse layer's own right = B mapping stays out of the way */
    port_input_begin_frame(0);
    sdl_mouse_button(3, true);
    st = tick(950, 0, 0, 0);
    check((st.button & PAD_BUTTON_B) != 0, "the bound button presses B through the PAD layer");
    {
        unsigned short b;
        signed char cx, cy;
        unsigned char tl, tr;

        port_mouse_test_peek(&b, &cx, &cy, &tl, &tr);
        check(b == 0, "and the mouse layer adds nothing of its own for it");
    }
    sdl_mouse_button(3, false);
    st = tick(951, 0, 0, 0);
    check((st.button & PAD_BUTTON_B) == 0, "released with it");

    /* the unbound left button still is A through the mouse layer */
    sdl_mouse_button(1, true);
    st = tick(952, 0, 0, 0);
    check((st.button & PAD_BUTTON_A) != 0, "the left button, not bound there, is still A (a real SDL event through Aurora's router)");
    sdl_mouse_button(1, false);
    tick(953, 0, 0, 0);

    port_input_reset_defaults();
    port_input_begin_frame(0);
    port_mouse_test_reset();
}

/* ---- the map pointer --------------------------------------------------------------------------------------------------------- */

static void test_map_pointer(void)
{
    f32 sx = 0, sy = 0, px = 0, py = 0;
    PortMouseView v;
    int owns;
    float horizon;
    int r;

    port_mouse_test_reset();
    port_mouse_game_test_reset(1.0e6f);
    g_map_pad.stick_x = g_map_pad.stick_y = 0;

    /* the mouse has not moved: the pad's box (the game's own) */
    port_mouse_set_blocked(0);
    port_map_pointer_begin();
    check(g_port_map_x_max == 230.0f && g_port_map_x_min == -230.0f && g_port_map_y_max == 50.0f && g_port_map_y_min == -150.0f,
          "before the mouse moves the pointer's box is the game's own");
    check(port_map_mouse_pointer(&sx, &sy, &px, &py) == 0, "and the mouse does not place the pointer");

    /* the mouse moves to view (100, -50) */
    port_mouse_inject_move_view(100.0f, -50.0f);
    port_mouse_view(&v);
    check(v.present && v.moved && near(v.x, 100, 0.05f) && near(v.y, -50, 0.05f), "an injected move to the view point (100, -50) reads back as that point");
    port_map_pointer_begin();
    port_mouse_game_test_state(&owns, &horizon);
    check(owns == 1, "the mouse owns the pointer after it moved");
    check(near(g_port_map_x_max, 320.0f * 0.94f, 1e-2f) && near(g_port_map_x_min, -320.0f * 0.94f, 1e-2f) && near(g_port_map_y_min, -240.0f * 0.94f, 1e-2f),
          "and the box is the screen less the edge band");
    r = port_map_mouse_pointer(&sx, &sy, &px, &py);
    check(r == 1 && near(sx, 100, 0.05f) && near(sy, -50, 0.05f) && near(px, sx, 1e-3f) && near(py, sy, 1e-3f),
          "the pointer is put at the mouse; prev is the same point (no scroll)");
    check(port_map_mouse_pointer(&sx, &sy, &px, &py) == 0, "an idle mouse inside the box does not move the pointer again");

    /* the mouse in the edge band: the pointer is pinned by the game's clamp, prev keeps the overshoot (twice, edge_pan_speed 1) */
    port_mouse_inject_move_view(319.0f, 0.0f);
    port_map_pointer_begin();
    r = port_map_mouse_pointer(&sx, &sy, &px, &py);
    check(r == 1 && near(sx, 319, 0.05f) && near(px, 320.0f * 0.94f + (319.0f - 320.0f * 0.94f) * 2.0f, 0.1f), "at the screen's right edge prev lies beyond the box by twice the overshoot: the camera scrolls");
    port_map_pointer_begin();
    check(port_map_mouse_pointer(&sx, &sy, &px, &py) == 1, "and it keeps scrolling while the mouse rests there");
    set("mouse.edge_pan_speed", "2");
    port_map_pointer_begin();
    port_map_mouse_pointer(&sx, &sy, &px, &py);
    check(near(px, 320.0f * 0.94f + (319.0f - 320.0f * 0.94f) * 4.0f, 0.1f), "mouse.edge_pan_speed = 2 doubles it");
    port_settings_reset("mouse.edge_pan_speed");
    set("mouse.edge_pan", "false");
    port_map_pointer_begin();
    check(port_map_mouse_pointer(&sx, &sy, &px, &py) == 0 && g_port_map_x_max > 320.0f, "mouse.edge_pan = false: resting at the edge scrolls nothing");
    port_settings_reset("mouse.edge_pan");

    /* the horizon: the pointer cannot go above it (the ground would be behind the camera) */
    port_mouse_game_test_reset(100.0f);
    port_mouse_inject_move_view(0.0f, 10.0f);
    port_map_pointer_begin();
    check(near(g_port_map_y_max, 81.0f, 1e-3f), "with the horizon at y = 100 the pointer's top is 81");
    port_map_mouse_pointer(&sx, &sy, &px, &py);
    port_mouse_inject_move_view(0.0f, 200.0f);
    port_map_pointer_begin();
    r = port_map_mouse_pointer(&sx, &sy, &px, &py);
    check(r == 1 && near(sy, 200, 0.05f) && near(py, 81.0f + (200.0f - 81.0f) * 2.0f, 0.1f), "a mouse above it asks to scroll forward");

    /* the stick takes the pointer back */
    g_map.pointer.screen_x = 280.0f;
    g_map.pointer.screen_y = 0.0f;
    g_map_pad.stick_x = 40;
    port_map_pointer_begin();
    port_mouse_game_test_state(&owns, &horizon);
    check(owns == 0 && g_port_map_x_max == 280.0f && g_port_map_x_min == -230.0f, "a stick push takes the pointer back; a pointer the mouse left outside the pad's box stays where it is");
    check(port_map_mouse_pointer(&sx, &sy, &px, &py) == 0, "and the mouse does not move it until the mouse moves");
    g_map_pad.stick_x = 0;
    g_map.pointer.screen_x = g_map.pointer.screen_y = 0.0f;
    port_mouse_inject_move_view(-50.0f, -50.0f);
    port_map_pointer_begin();
    port_mouse_game_test_state(&owns, &horizon);
    check(owns == 1 && port_map_mouse_pointer(&sx, &sy, &px, &py) == 1, "a mouse move gives it to the mouse again");

    port_mouse_game_test_reset(-1.0e9f);
    port_mouse_test_reset();
}

/* ---- the input script ---------------------------------------------------------------------------------------------------------- */

static void test_script(void)
{
    char err[160];
    PortMouseView v;
    PADStatus st;
    int f;
    int a_frames[10] = { 0 };

    check(port_input_set_script("2:MX=500+MY=500+M1/2,6:MW=2", err, sizeof(err)) == 0 && port_input_script_events() == 2,
          "a script with mouse items parses (MX MY in thousandths of the window, M1 M2 M3, MW notches)");
    check(port_input_set_script("5:MX=300", err, sizeof(err)) == -1, "MX without MY is refused");
    check(port_input_set_script("5:M6", err, sizeof(err)) == -1, "an unknown mouse button is refused");
    check(port_input_set_script("5:M4+M5", err, sizeof(err)) == 0, "M4 and M5 are the side buttons");

    port_mouse_test_reset();
    port_input_set_script("2:MX=250+MY=750+M1/2,6:MW=1", err, sizeof(err));
    for (f = 0; f < 10; f++) {
        port_input_begin_frame(f);
        st = tick(f, 0, 1, 0);
        a_frames[f] = (st.button & PAD_BUTTON_A) != 0;
        if (f == 2) {
            port_mouse_view(&v);
            check(v.present && v.moved, "script: the move at frame 2 reached the layer");
        }
        if (f == 6) {
            check(st.triggerLeft == 180, "script: the wheel item at frame 6 zooms in");
        }
    }
    check(!a_frames[1] && a_frames[2] && a_frames[3] && !a_frames[4] && !a_frames[5], "script: M1/2 presses A for the hold of two frames");
    {
        float wx, wy, ww, wh;

        port_mouse_window_size(&ww, &wh);
        port_mouse_view(&v);
        port_mouse_view_to_window(v.x, v.y, ww, wh, (int)port_display_aspect(), &wx, &wy);
        check(near(wx, ww * 0.25f, 1.0f) && near(wy, wh * 0.75f, 1.0f), "script: MX=250 MY=750 is a quarter across and three quarters down the window");
    }
    port_input_set_script("", err, sizeof(err));
    port_input_begin_frame(11);
    port_mouse_test_reset();
}

/* ---- settings -------------------------------------------------------------------------------------------------------------------- */

/* ---- the menus' layouts (port_mouse_ui.c) ----------------------------------------------------------------------------------------- */

extern BattleState g_battle; /* battle.c */

/* A pointer at a point of the 640x480 screen (y down), as the game side sees it. Every call counts as a move (and `press` as a click). */
static PortMouseView ui_view(float sx, float sy, int press)
{
    static unsigned serial = 100, presses = 100;
    PortMouseView v;

    memset(&v, 0, sizeof(v));
    v.enabled = v.present = v.on_picture = 1;
    v.x = sx - 320.0f;
    v.y = 240.0f - sy;
    v.a = 1.0f;
    v.win_w = 640.0f;
    v.win_h = 480.0f;
    v.serial = ++serial;
    if (press) {
        v.presses = ++presses;
        v.left = 1;
        v.serial = ++serial;
    } else {
        v.presses = presses;
    }
    return v;
}

static void test_menus(void)
{
    CardMenu* m = &g_cmenu;
    BattleState* b = &g_battle;
    const int saved_scene = g_sys.cur_scene;
    PortUiResult r;
    PortMouseView v;
    float x, y, w, h;
    int i;

    /* the screen-units to prim-units shift of an anchored window in widescreen (x -320/a..320/a) */
    check(near(port_ui_anchor_shift(PORT_ANCHOR_LEFT, 0.75f), -(320.0f / 0.75f - 320.0f), 1e-3f) &&
              near(port_ui_anchor_shift(PORT_ANCHOR_RIGHT, 0.75f), 320.0f / 0.75f - 320.0f, 1e-3f) &&
              port_ui_anchor_shift(PORT_ANCHOR_CENTER, 0.75f) == 0.0f && port_ui_anchor_shift(PORT_ANCHOR_LEFT, 1.0f) == 0.0f,
          "menu layouts: a left or right anchored window moves 106.7 units at 16:9 and none in the middle or at 4:3");
    check(port_display_hud_anchor_at(-300.0f, -200.0f, -200.0f, -100.0f) == PORT_ANCHOR_CENTER, "with nothing anchored every window is in the middle");

    /* the card menu's rectangles are the ones its draw code uses (card_menu.c: cmenu_draw_formations, cmenu_draw_monster_grid, cmenu_draw_unit_view, cmenu_draw_skill_cursor...) */
    port_mouse_ui_test_card_rect(0, 0, &x, &y, &w, &h);
    check(x == 304 && y == 184 && w == 72 && h == 56, "card menu: marshal tile 0 is (304, 184) 72 by 56");
    port_mouse_ui_test_card_rect(0, 9, &x, &y, &w, &h);
    check(x == 376 && y == 408, "card menu: marshal tile 9 is the second column's fifth row (376, 408)");
    port_mouse_ui_test_card_rect(1, 2, &x, &y, &w, &h);
    check(x == 203 && y == 346 && w == 80 && h == 80, "card menu: slot tile 2 is (203, 346) 80 by 80");
    port_mouse_ui_test_card_rect(5, 4, &x, &y, &w, &h);
    check(x == 116 && y == 200 && w == 80 && h == 80, "card menu: grid cell 4 (column 1, row 1) is (116, 200)");
    port_mouse_ui_test_card_rect(2, 2, &x, &y, &w, &h);
    check(x == 22 && y == 310 && w == 268 && h == 32, "card menu: trait row 2 is (22, 310) 268 by 32");
    port_mouse_ui_test_card_rect(3, 1, &x, &y, &w, &h);
    check(x == 317 && y == 168 && w == 254, "card menu: skill slot 1 of the right panel is (317, 168)");
    port_mouse_ui_test_card_rect(4, 14, &x, &y, &w, &h);
    check(x == 29 && y == 407 && w == 254, "card menu: skill list row 14 is (29, 407)");

    /* mode 3, the formation: hover selects a slot, a click is A, the rest of the screen takes no click */
    memset(m, 0, sizeof(*m));
    m->mode[0] = 3;
    m->page_fade = 0x80;
    g_sys.cur_scene = SCENE_CARD_MENU_B;
    port_mouse_ui_begin_tick(1);
    v = ui_view(243.0f, 386.0f, 0);
    port_mouse_ui_resolve(&v, &r);
    check(m->sel == 2 && r.known && !r.suppress && r.click_bits == 0 && !r.hold, "card menu, formation: the pointer over slot 2 selects it and a click is A");
    v = ui_view(320.0f, 200.0f, 1);
    port_mouse_ui_resolve(&v, &r);
    check(m->sel == 2 && r.known && r.suppress, "card menu, formation: a click on no item does nothing and keeps the selection");
    v = ui_view(30.0f + 4.0f, 350.0f, 0);
    port_mouse_ui_resolve(&v, &r);
    check(m->sel == 0, "card menu, formation: and slot 0 is selected from its corner");
    m->page_fade = 0x40;
    v = ui_view(100.0f, 400.0f, 1);
    port_mouse_ui_resolve(&v, &r);
    check(r.hold, "card menu: while a page is sliding in a click waits");
    m->page_fade = 0x80;
    v = ui_view(100.0f, 400.0f, 1);
    v.on_picture = 0;
    port_mouse_ui_resolve(&v, &r);
    check(r.known && r.suppress, "card menu: a pointer on the bars of a 4:3 picture is on nothing");

    /* mode 4, the monster grid: hover, the wheel, the scroll bar (the retail list of 0xB1 monsters: 59 rows, the last first row 0x37) */
    m->mode[0] = 4;
    m->list_count = ROSTER_COUNT;
    m->grid_top = 5;
    v = ui_view(243.0f, 400.0f, 0);
    port_mouse_ui_resolve(&v, &r);
    check(m->grid_col == 2 && m->grid_row == 3 && r.known && !r.suppress, "card menu, grid: column 2, row 3 is selected");
    port_mouse_inject_wheel(-2.0f);
    v = ui_view(243.0f, 400.0f, 0);
    port_mouse_ui_resolve(&v, &r);
    check(m->grid_top == 7, "card menu, grid: the wheel turned down two notches scrolls two rows (first row 7)");
    port_mouse_inject_wheel(100.0f);
    v = ui_view(243.0f, 400.0f, 0);
    port_mouse_ui_resolve(&v, &r);
    check(m->grid_top == 0, "card menu, grid: and stops at the first row");
    port_mouse_inject_wheel(-64.0f);
    v = ui_view(243.0f, 400.0f, 0);
    port_mouse_ui_resolve(&v, &r);
    port_mouse_inject_wheel(-64.0f);
    v = ui_view(243.0f, 400.0f, 0);
    port_mouse_ui_resolve(&v, &r);
    check(m->grid_top == 0x37, "card menu, grid: and at the last (0x37)");
    v = ui_view(29.0f + 12.0f + 111.0f, 446.0f, 1);
    port_mouse_ui_resolve(&v, &r);
    check(r.known && r.suppress && m->grid_top >= 26 && m->grid_top <= 29, "card menu, grid: a press in the middle of the scroll bar scrolls to the middle and is not A");
    v = ui_view(29.0f + 12.0f, 446.0f, 1);
    port_mouse_ui_resolve(&v, &r);
    check(m->grid_top == 0, "card menu, grid: and at its left end to the first row");
    v = ui_view(100.0f, 446.0f, 0);
    v.left = 0;
    port_mouse_ui_resolve(&v, &r);
    v = ui_view(116.0f + 40.0f, 120.0f + 40.0f, 1);
    port_mouse_ui_resolve(&v, &r);
    check(m->grid_col == 1 && m->grid_row == 0 && !r.suppress, "card menu, grid: a click on a cell selects it and is A");

    /* the button prompts: a click is the button the row shows */
    port_text_prompt_note(NULL, 0, 1, 464, 368, 100, 10, 1, 0x80);
    port_text_prompt_note(NULL, 0, 0, 464, 336, 100, 0, 1, 0x80);
    port_text_prompt_note(NULL, 0, 3, 464, 432, 100, 1, 1, 0x20);
    port_mouse_ui_begin_tick(2);
    v = ui_view(500.0f, 380.0f, 0);
    port_mouse_ui_resolve(&v, &r);
    check(r.prompt && r.click_bits == 0x1000, "button prompts: a click on the row with the START icon presses START");
    v = ui_view(500.0f, 350.0f, 0);
    port_mouse_ui_resolve(&v, &r);
    check(r.prompt && r.click_bits == 0x0100, "button prompts: the row with the A icon presses A");
    v = ui_view(500.0f, 444.0f, 0);
    port_mouse_ui_resolve(&v, &r);
    check(!r.prompt && r.click_bits == 0, "button prompts: a row that is fading (alpha 0x20) is not clickable");
    port_mouse_ui_begin_tick(3); /* the rows are the ones noted while the last frame was drawn: none now */
    v = ui_view(500.0f, 380.0f, 0);
    port_mouse_ui_resolve(&v, &r);
    check(!r.prompt, "button prompts: only the last drawn frame's rows count");

    /* the battle: prompts and target markers */
    g_sys.cur_scene = SCENE_BATTLE;
    b->phase = 0x15;
    port_battle_marker_note(0, 1, 100, -20); /* monster 1: prim units -> screen (420, 220) */
    port_battle_marker_note(0, 2, -150, 40);
    port_mouse_ui_begin_tick(4);
    v = ui_view(425.0f, 230.0f, 0);
    port_mouse_ui_resolve(&v, &r);
    check(r.known && r.prompt && r.click_bits == 0x0800, "battle, target selection: a click on monster 1's marker presses Y");
    v = ui_view(170.0f + 20.0f, 280.0f + 10.0f, 0);
    port_mouse_ui_resolve(&v, &r);
    check(r.prompt && r.click_bits == 0x0400, "battle, target selection: monster 2's marker presses X");
    v = ui_view(320.0f, 60.0f, 0);
    port_mouse_ui_resolve(&v, &r);
    check(r.known && r.suppress && r.click_bits == 0, "battle, target selection: a click away from every marker does nothing (it would pick slot 0)");
    b->phase = 5;
    port_text_prompt_note(NULL, 0, 0, 464, 128, 100, 4, 1, 0x80);
    port_mouse_ui_begin_tick(5);
    v = ui_view(500.0f, 140.0f, 0);
    port_mouse_ui_resolve(&v, &r);
    check(r.known && r.click_bits == 0x0010, "battle, command menu: the row with the Z icon presses Z");
    v = ui_view(100.0f, 100.0f, 1);
    port_mouse_ui_resolve(&v, &r);
    check(r.known && r.suppress, "battle, command menu: a click elsewhere does nothing (it would be Attack)");
    b->phase = 0x30;
    v = ui_view(100.0f, 100.0f, 1);
    port_mouse_ui_resolve(&v, &r);
    check(!r.known && !r.suppress, "battle, while an attack plays: a click is A as before");

    /* a scene without a layout: a click is A anywhere */
    g_sys.cur_scene = SCENE_HUB;
    v = ui_view(100.0f, 100.0f, 1);
    port_mouse_ui_resolve(&v, &r);
    check(!r.known && !r.suppress && r.click_bits == 0, "a scene without a layout takes a click as A");
    port_mouse_ui_begin_tick(6);
    g_sys.cur_scene = saved_scene;
    (void)i;
    memset(m, 0, sizeof(*m));
}

/* ---- the hub, the map's menus and the click's latch (port_mouse_ui.c, port_mouse_game.c) --------------------------------------------- */

extern HubScene g_hub;      /* hub.c */
extern HudPanel map_menu_panels[2];   /* map.c */
extern u32 map_menu_panel_cur;

static void test_menus2(void)
{
    HubScene* h = &g_hub;
    MapScene* g = &g_map;
    const int saved_scene = g_sys.cur_scene;
    static MapNode node;
    MapNode* saved_node = (MapNode*)g_map_units[2][0].data;
    HubScene saved_hub = *h;
    MapScene saved_map = *g;
    HudPanel saved_panel = map_menu_panels[0];
    PortUiResult r;
    PortMouseView v;
    int i;

    /* the hub's options window: four rows, two plates */
    g_sys.cur_scene = SCENE_HUB;
    h->mode = 2;
    h->opt_x = 0x6E;
    h->opt_y = 0x4E;
    h->opt_w = 0x12C;
    h->opt_row = 0;
    port_mouse_ui_begin_tick(10);
    v = ui_view(300.0f, 78.0f + 0xA6 + 10.0f, 0);
    port_mouse_ui_resolve(&v, &r);
    check(h->opt_row == 2 && r.known && r.suppress && r.click_bits == 0, "hub options: the pointer over the SE VOLUME row selects it and a click there is not A");
    v = ui_view(300.0f, 78.0f + 0x13C - 10.0f, 0);
    port_mouse_ui_resolve(&v, &r);
    check(h->opt_row == 3, "hub options: and the last row is the subtitles");
    v = ui_view(470.0f, 275.0f, 0);
    port_mouse_ui_resolve(&v, &r);
    check(r.prompt && r.click_bits == 0x0100, "hub options: the plate on the right at 275 is A (ENTER)");
    v = ui_view(470.0f, 340.0f, 0);
    port_mouse_ui_resolve(&v, &r);
    check(r.prompt && r.click_bits == 0x0200, "hub options: the plate at 340 is B (CANCEL)");
    h->mode = 0;
    game_set_flags(game_get_flags() | 2);
    v = ui_view(484.0f, 273.0f, 0);
    port_mouse_ui_resolve(&v, &r);
    check(r.known && r.prompt && r.click_bits == 0x0800, "hub world map: the CONFIG plate is Y");
    v = ui_view(500.0f, 372.0f, 0);
    port_mouse_ui_resolve(&v, &r);
    check(r.prompt && r.click_bits == 0x1000, "hub world map: the START BATTLE plate is START");
    v = ui_view(480.0f, 245.0f, 0);
    port_mouse_ui_resolve(&v, &r);
    check(r.prompt && r.click_bits == 0x0100, "hub world map: ASSEMBLE TEAM is A");
    v = ui_view(100.0f, 100.0f, 1);
    port_mouse_ui_resolve(&v, &r);
    check(r.known && r.suppress, "hub world map: a click on the map does nothing");
    game_set_flags(game_get_flags() & ~2);
    v = ui_view(100.0f, 100.0f, 1);
    port_mouse_ui_resolve(&v, &r);
    check(!r.known && !r.suppress, "hub: while the script runs (no menu) a click is A");
    *h = saved_hub;

    /* the map's base menu */
    g_sys.cur_scene = SCENE_MAP;
    memset(&node, 0, sizeof(node));
    node.owner = 0;
    node.garrison_count = 3;
    g_map_units[2][0].data = &node;
    g->mode = 2;
    g->phase = 0;
    g->menu_base = 0;
    g->menu_kind = 0;
    g->win_x = 304;
    g->win_y = 100;
    g->input_guard = 0;
    g->cursor.flags = 0;
    port_mouse_ui_begin_tick(11);
    v = ui_view(304.0f + 8.0f + 60.0f, 100.0f + 8.0f + 3 * 28 + 14.0f, 0);
    port_mouse_ui_resolve(&v, &r);
    check(g->menu_kind == 3 && g->input_guard == 1 && (g->cursor.flags & 2) && r.known && !r.suppress,
          "map base menu: the pointer over command 3 selects it, raises the input guard and starts the cursor's move");
    v = ui_view(304.0f + 8.0f + 60.0f, 100.0f + 8.0f + 1 * 28 + 14.0f, 1);
    port_mouse_ui_resolve(&v, &r);
    check(g->menu_kind == 3 && r.hold, "map base menu: while the cursor travels the choice waits (and a click is held)");
    g->input_guard = 0;
    v = ui_view(304.0f + 8.0f + 60.0f, 100.0f + 8.0f + 1 * 28 + 14.0f, 0);
    port_mouse_ui_resolve(&v, &r);
    check(g->menu_kind == 1, "map base menu: and then the pointer over command 1 selects it");
    v = ui_view(100.0f, 400.0f, 1);
    port_mouse_ui_resolve(&v, &r);
    check(r.known && r.suppress, "map base menu: a click on no command does nothing");
    g->input_guard = 0;
    g->phase = 0xA;
    g->list_x = 16;
    g->list_y = 16;
    g->menu_slot = 0;
    v = ui_view(16.0f + 1 * 0x40 + 0xF + 20.0f, 16.0f + 0x62 + 10.0f, 0);
    port_mouse_ui_resolve(&v, &r);
    check(g->menu_slot == 1, "map team list: the pointer over unit 1 selects it");
    g->input_guard = 0;
    v = ui_view(16.0f + 2 * 0x40 + 0xF + 20.0f, 16.0f + 0x30 + 0x62 + 10.0f, 0);
    port_mouse_ui_resolve(&v, &r);
    check(g->menu_slot == 1, "map team list: a unit that is not there (the garrison has three) is not selectable");
    g->input_guard = 0;
    v = ui_view(16.0f + 2 * 0x40 + 0xF + 20.0f, 16.0f + 0x62 + 10.0f, 0);
    port_mouse_ui_resolve(&v, &r);
    check(g->menu_slot == 2, "map team list: unit 2 is");
    /* the unit info window */
    g->input_guard = 0;
    g->mode = 0;
    g->phase = 0xB;
    g->info_x = 16;
    g->info_y = 16;
    g->tip_mon = 0;
    v = ui_view(16.0f + 2 * 0x57 + 0xF + 38.0f, 16.0f + 0x14E + 38.0f, 0);
    port_mouse_ui_resolve(&v, &r);
    check(g->tip_mon == 2, "unit info: the pointer over monster tile 2 selects it");
    g->input_guard = 0;
    g->phase = 0xC;
    v = ui_view(16.0f + 8.0f + 50.0f, 16.0f + 1 * 0x1C + 0xF2 + 10.0f, 0);
    port_mouse_ui_resolve(&v, &r);
    check(g->tip_skill == 1, "unit info: the pointer over skill row 1 selects it");
    /* the map's button plates: only where the mouse is not the map's pointer */
    memset(&map_menu_panels[0], 0, sizeof(map_menu_panels[0]));
    map_menu_panel_cur = 0;
    map_menu_panels[0].flags = 1;
    map_menu_panels[0].alpha = 0x80;
    map_menu_panels[0].x = 426;
    map_menu_panels[0].y = 244;
    map_menu_panels[0].len[2] = 6;
    map_menu_panels[0].icon[2] = 0;
    map_menu_panels[0].len[4] = 6;
    map_menu_panels[0].icon[4] = 1;
    map_menu_panels[0].len[3] = 6;
    map_menu_panels[0].icon[3] = 4;
    g->input_guard = 0;
    g->mode = 0;
    g->phase = 0xA;
    v = ui_view(470.0f, 244.0f + 2 * 32 + 10.0f, 0);
    port_mouse_ui_resolve(&v, &r);
    check(r.prompt && r.click_bits == 0x0100, "map plates: a click on the A plate (row 2) is A");
    v = ui_view(470.0f, 244.0f + 4 * 32 + 10.0f, 0);
    port_mouse_ui_resolve(&v, &r);
    check(r.prompt && r.click_bits == 0x0200, "map plates: the B plate (row 4) is B");
    g->phase = 0;
    v = ui_view(470.0f, 244.0f + 2 * 32 + 10.0f, 0);
    port_mouse_ui_resolve(&v, &r);
    check(!r.prompt && !r.known, "map plates: the A plate is not a click in the free cursor, where the mouse places the pointer (a click is A at the pointer)");
    v = ui_view(470.0f, 244.0f + 3 * 32 + 10.0f, 0);
    port_mouse_ui_resolve(&v, &r);
    check(r.prompt && r.click_bits == 0x0010, "map plates: but the Z plate (ICON MODE) is, there as well");
    g->mode = 2;
    g->phase = 0xB;
    v = ui_view(470.0f, 244.0f + 2 * 32 + 10.0f, 0);
    port_mouse_ui_resolve(&v, &r);
    check(!r.prompt, "map plates: nor is it while a destination is chosen");
    /* a click keeps its meaning while the button is held: START from a plate, then the same screen without the plate */
    {
        PADStatus pads[PAD_CHANMAX];
        const float wide_a = 1.0f;

        (void)wide_a;
        g_sys.cur_scene = SCENE_BATTLE;
        g_battle.phase = 5;
        port_mouse_test_reset();
        port_mouse_game_test_reset(-1.0e9f);
        port_mouse_set_blocked(0);
        port_text_prompt_note(NULL, 0, 1, 464, 368, 100, 10, 1, 0x80);
        port_mouse_inject_move_view(500.0f - 320.0f, 240.0f - 380.0f);
        port_mouse_inject_button(1, 1);
        port_mouse_game_begin_tick(200);
        port_PADRead(pads);
        check((pads[PAD_CHAN0].button & PAD_BUTTON_START) != 0 && (pads[PAD_CHAN0].button & PAD_BUTTON_A) == 0,
              "latch: a click on the START prompt presses START and not A");
        port_mouse_game_begin_tick(201); /* the prompt is gone and the screen under the button says "no item" */
        port_PADRead(pads);
        check((pads[PAD_CHAN0].button & PAD_BUTTON_START) != 0 && (pads[PAD_CHAN0].button & PAD_BUTTON_A) == 0,
              "latch: the held button is still the same press (it does not turn into another button)");
        port_mouse_inject_button(1, 0);
        port_mouse_game_begin_tick(202);
        port_mouse_inject_move_view(0.0f, 0.0f);
        port_mouse_inject_button(1, 1);
        port_mouse_game_begin_tick(203);
        port_PADRead(pads);
        check((pads[PAD_CHAN0].button & (PAD_BUTTON_START | PAD_BUTTON_A)) == 0,
              "latch: a new click on no item presses nothing (the battle is waiting for a command)");
        port_mouse_inject_button(1, 0);
        port_mouse_game_begin_tick(204);
        port_mouse_test_reset();
        port_mouse_game_test_reset(-1.0e9f);
    }
    (void)i;
    *h = saved_hub;
    *g = saved_map;
    map_menu_panels[0] = saved_panel;
    g_map_units[2][0].data = saved_node;
    g_battle.phase = 0;
    g_sys.cur_scene = saved_scene;
    port_mouse_ui_begin_tick(12);
}

/* ---- stage 3: side buttons, the battle camera, the unit list, the pause screen, plates that fade ------------------------------------------ */

static PADStatus tick_ctx(int frame, const PortMouseTickContext* c)
{
    PADStatus st[PAD_CHANMAX];

    port_mouse_begin_frame(frame, c);
    port_PADRead(st);
    return st[PAD_CHAN0];
}

static void test_stage3_device(void)
{
    PADStatus st;
    PortMouseTickContext none = { 0 };
    PortMouseTickContext bz = { 0 };
    PortMouseTickContext bs = { 0 };
    PortMouseTickContext bh = { 0 };
    PortMouseTickContext rb = { 0 };
    unsigned short b;
    signed char cx, cy, sx, sy;
    unsigned char tl, tr;
    float ww = 0.0f, wh = 0.0f, step;
    int f = 1000;
    int i;
    int pattern[8];

    bz.battle_zoom_active = 1;
    bs.battle_steps_h = bs.battle_steps_v = 1;
    bh.battle_steps_h = 1;
    rb.right_bits = PAD_TRIGGER_Z;

    /* the side buttons: X and START by default, rebindable like the others, and not pressed when the Controls table binds them */
    port_mouse_test_reset();
    port_mouse_inject_move_permille(500, 500);
    port_mouse_inject_button(4, 1);
    st = tick_ctx(f++, &none);
    check((st.button & PAD_BUTTON_X) != 0 && (st.button & (PAD_BUTTON_A | PAD_BUTTON_B | PAD_BUTTON_START)) == 0, "side button 1 is X by default");
    port_mouse_inject_button(4, 0);
    tick_ctx(f++, &none);
    port_mouse_inject_button(5, 1);
    st = tick_ctx(f++, &none);
    check((st.button & PAD_BUTTON_START) != 0 && (st.button & (PAD_BUTTON_A | PAD_BUTTON_B | PAD_BUTTON_X)) == 0, "side button 2 is START by default (pause)");
    port_mouse_inject_button(5, 0);
    tick_ctx(f++, &none);
    set("mouse.x2", "none");
    port_mouse_inject_button(5, 1);
    st = tick_ctx(f++, &none);
    check((st.button & PAD_BUTTON_START) == 0, "mouse.x2 = none presses nothing");
    port_mouse_inject_button(5, 0);
    tick_ctx(f++, &none);
    port_settings_reset("mouse.x2");
    set("mouse.x1", "a");
    port_mouse_inject_button(4, 1);
    st = tick_ctx(f++, &none);
    check((st.button & PAD_BUTTON_A) != 0 && (st.button & PAD_BUTTON_X) == 0, "mouse.x1 = a: the first side button presses A");
    port_mouse_inject_button(4, 0);
    tick_ctx(f++, &none);
    port_settings_reset("mouse.x1");
    port_input_assign(2, 0, "Mouse4"); /* slot 2 = X */
    port_mouse_inject_button(4, 1);
    tick_ctx(f++, &none);
    port_mouse_test_peek(&b, &cx, &cy, &tl, &tr);
    check((b & PAD_BUTTON_X) == 0, "a side button that is bound in the Controls table is not also pressed by this layer");
    port_mouse_inject_button(4, 0);
    tick_ctx(f++, &none);
    port_input_reset_defaults();

    /* a right click presses what the screen says (the unit list: Z) instead of B */
    port_mouse_inject_button(3, 1);
    st = tick_ctx(f++, &rb);
    check((st.button & PAD_TRIGGER_Z) != 0 && (st.button & PAD_BUTTON_B) == 0, "right_bits: a right click presses Z instead of B");
    port_mouse_inject_button(3, 0);
    tick_ctx(f++, &rb);
    port_mouse_inject_button(3, 1);
    st = tick_ctx(f++, &none);
    check((st.button & PAD_BUTTON_B) != 0 && (st.button & PAD_TRIGGER_Z) == 0, "and elsewhere B as before");
    port_mouse_inject_button(3, 0);
    tick_ctx(f++, &none);

    /* the battle camera's zoom: the wheel is the main stick's Y. The game's pad library maps a raw 15..127 linearly onto 0..72 and rounds
       down (measured with the autoplay state line's stk=): a raw 127 is 72 = 4 depth units a tick; a notch is 24 units, six ticks. */
    port_mouse_test_reset();
    port_mouse_inject_wheel(1.0f);
    st = tick_ctx(f++, &bz);
    check(st.stickY == 127 && st.stickX == 0, "battle camera: a wheel notch up is the main stick up at full travel (raw 127)");
    for (i = 0; i < 5; i++) {
        st = tick_ctx(f++, &bz);
    }
    check(st.stickY == 127, "for six ticks (24 depth units at 4 a tick)");
    st = tick_ctx(f++, &bz);
    check(st.stickY == 0, "and then nothing");
    port_mouse_inject_wheel(-1.0f);
    st = tick_ctx(f++, &bz);
    check(st.stickY == -127, "a notch down is the stick down");
    for (i = 0; i < 6; i++) {
        tick_ctx(f++, &bz);
    }
    port_mouse_inject_wheel(0.25f); /* 6 units: 4, then 2 = stick 36 = a raw 15 + ceil(36 * 112 / 72) = 71 */
    st = tick_ctx(f++, &bz);
    check(st.stickY == 127, "a quarter of a notch: the first tick takes 4 units");
    st = tick_ctx(f++, &bz);
    check(st.stickY == 71, "and the second the remaining 2 (a raw 71 is a stick of 36)");
    port_mouse_inject_wheel(2.0f);
    st = tick_ctx(f++, &none);
    check(st.stickY == 0, "outside the command menu the wheel does not touch the stick");
    st = tick_ctx(f++, &bz);
    check(st.stickY == 0, "and it is not saved up for later");
    set("mouse.battle_camera", "false");
    port_mouse_inject_wheel(1.0f);
    st = tick_ctx(f++, &bz);
    check(st.stickY == 0, "mouse.battle_camera = false: no zoom");
    port_settings_reset("mouse.battle_camera");
    port_mouse_test_peek_stick(&sx, &sy);
    check(sx == 0 && sy == 0, "(the peek of the stick part is empty again)");

    /* the battle camera's steps: a middle drag of a twentieth of the window's width is one D-pad press in the direction of the drag, with a
       tick of release between two presses */
    port_mouse_test_reset();
    port_mouse_window_size(&ww, &wh);
    step = ww * 0.05f > 32.0f ? ww * 0.05f : 32.0f;
    port_mouse_inject_move(300.0f, 300.0f);
    port_mouse_inject_button(2, 1);
    tick_ctx(f++, &bs);
    port_mouse_inject_move(300.0f + step + 5.0f, 300.0f);
    st = tick_ctx(f++, &bs);
    check((st.button & PAD_BUTTON_RIGHT) != 0 && (st.button & (PAD_BUTTON_LEFT | PAD_BUTTON_UP | PAD_BUTTON_DOWN)) == 0, "battle camera: a drag to the right steps right (D-pad right)");
    st = tick_ctx(f++, &bs);
    check((st.button & (PAD_BUTTON_LEFT | PAD_BUTTON_RIGHT | PAD_BUTTON_UP | PAD_BUTTON_DOWN)) == 0, "once, and a tick of release");
    port_mouse_test_reset();
    port_mouse_inject_move(600.0f, 300.0f);
    port_mouse_inject_button(2, 1);
    tick_ctx(f++, &bs);
    port_mouse_inject_move(600.0f - step * 3.5f, 300.0f); /* a long drag to the left: three and a half steps (the tail is cut at two) */
    for (i = 0; i < 8; i++) {
        st = tick_ctx(f++, &bs);
        pattern[i] = (st.button & PAD_BUTTON_LEFT) != 0 ? 1 : ((st.button & (PAD_BUTTON_RIGHT | PAD_BUTTON_UP | PAD_BUTTON_DOWN)) != 0 ? 9 : 0);
    }
    check(pattern[0] == 1 && pattern[1] == 0 && pattern[2] == 1 && pattern[3] == 0 && pattern[4] == 1 && pattern[5] == 0 && pattern[6] == 0 &&
              pattern[7] == 0,
          "battle camera: a long drag to the left steps left again and again, a tick of release between (three steps)");
    port_mouse_test_reset();
    port_mouse_inject_move(300.0f, 300.0f);
    port_mouse_inject_button(2, 1);
    tick_ctx(f++, &bs);
    port_mouse_inject_move(300.0f, 300.0f + step + 5.0f);
    st = tick_ctx(f++, &bs);
    check((st.button & PAD_BUTTON_DOWN) != 0, "a drag down steps down");
    tick_ctx(f++, &bs);
    port_mouse_inject_move(300.0f, 300.0f);
    st = tick_ctx(f++, &bs);
    check((st.button & PAD_BUTTON_UP) != 0, "a drag up steps up");
    tick_ctx(f++, &bs);
    port_mouse_inject_move(300.0f + step * 2.0f, 300.0f + step * 1.2f);
    st = tick_ctx(f++, &bs);
    check((st.button & PAD_BUTTON_RIGHT) != 0 && (st.button & PAD_BUTTON_DOWN) == 0, "a diagonal drag takes the longer axis first");
    port_mouse_inject_button(2, 0);
    tick_ctx(f++, &bs);
    tick_ctx(f++, &bs);
    port_mouse_test_reset();
    port_mouse_inject_move(300.0f, 300.0f);
    port_mouse_inject_button(2, 1);
    tick_ctx(f++, &bh);
    port_mouse_inject_move(300.0f, 300.0f + step + 5.0f);
    st = tick_ctx(f++, &bh);
    check((st.button & (PAD_BUTTON_LEFT | PAD_BUTTON_RIGHT | PAD_BUTTON_UP | PAD_BUTTON_DOWN)) == 0, "while a target is chosen only the sideways drag steps (no vertical step)");
    port_mouse_inject_move(300.0f + step + 5.0f, 300.0f + step + 5.0f);
    st = tick_ctx(f++, &bh);
    check((st.button & PAD_BUTTON_RIGHT) != 0, "(and the sideways one does)");
    port_mouse_inject_button(2, 0);
    tick_ctx(f++, &bh);
    tick_ctx(f++, &bh);
    port_mouse_test_reset();
    port_mouse_inject_move(300.0f, 300.0f);
    port_mouse_inject_button(2, 1);
    st = tick_ctx(f++, &bs);
    check((st.button & PAD_BUTTON_Y) == 0, "in the command menu the middle button is not Y while it is held (it may be a drag)");
    port_mouse_inject_button(2, 0);
    st = tick_ctx(f++, &bs);
    check((st.button & PAD_BUTTON_Y) != 0, "but a click that did not move presses Y when it is released");
    tick_ctx(f++, &bs);
    set("mouse.battle_camera", "false");
    port_mouse_inject_button(2, 1);
    st = tick_ctx(f++, &bs);
    check((st.button & PAD_BUTTON_Y) != 0, "mouse.battle_camera = false: the middle button is Y at once");
    port_mouse_inject_button(2, 0);
    tick_ctx(f++, &bs);
    port_settings_reset("mouse.battle_camera");
    port_mouse_test_reset();
}

extern HudPanel map_menu_panels[2]; /* map.c */
extern u32 map_menu_panel_cur;

static void test_stage3_screens(void)
{
    MapScene* g = &g_map;
    const int saved_scene = g_sys.cur_scene;
    MapScene saved_map = *g;
    HudPanel saved_panel[2] = { map_menu_panels[0], map_menu_panels[1] };
    const u32 saved_panel_cur = map_menu_panel_cur;
    PortUiResult r;
    PortMouseView v;
    PADStatus pads[PAD_CHANMAX];
    int i;

    memset(&map_menu_panels[0], 0, sizeof(map_menu_panels[0]));
    memset(&map_menu_panels[1], 0, sizeof(map_menu_panels[1]));
    map_menu_panel_cur = 0;
    g_sys.cur_scene = SCENE_MAP;
    g->flags = 0;
    g->mode = 1;
    g->phase = 0;
    g->input_guard = 0;
    g->sel_step = 0x30;
    g->player_units = 2;
    g->enemy_units = 3;
    g->node_count = 4;
    g->sel_side = 0;
    g->sel_unit = 0;
    g->stat_mon = 1;
    g->stat_x = 16;
    g->stat_y = 16;
    g->stat_w = 280;
    g->stat_prog = 448;
    port_mouse_ui_begin_tick(20);

    /* the unit list (Z): tabs at (378 + 48 i, 72), rows at (302, 80 + 48 i) */
    v = ui_view(378.0f + 48.0f + 24.0f, 72.0f + 24.0f, 0);
    port_mouse_ui_resolve(&v, &r);
    check(g->sel_side == 1 && g->sel_unit == 0 && r.known && r.suppress, "unit list: the pointer over the E tab selects the enemy units");
    v = ui_view(378.0f + 96.0f + 24.0f, 72.0f + 24.0f, 1);
    port_mouse_ui_resolve(&v, &r);
    check(g->sel_side == 2 && r.known && r.suppress && r.click_bits == 0, "unit list: a click on the C tab selects it and presses nothing");
    v = ui_view(378.0f + 24.0f, 72.0f + 24.0f, 0);
    port_mouse_ui_resolve(&v, &r);
    check(g->sel_side == 0, "unit list: and the P tab");
    v = ui_view(302.0f + 30.0f, 80.0f + 48.0f + 20.0f, 0);
    port_mouse_ui_resolve(&v, &r);
    check(g->sel_unit == 1 && r.known && !r.suppress, "unit list: the pointer over row 1 selects the unit and a click there is A");
    v = ui_view(302.0f + 30.0f, 80.0f + 96.0f + 20.0f, 0);
    port_mouse_ui_resolve(&v, &r);
    check(g->sel_unit == 1 && r.suppress, "unit list: a row past the last unit (the player has two) is not selectable and takes no click");
    g->sel_side = 2;
    v = ui_view(302.0f + 30.0f, 80.0f + 3.0f * 48.0f + 20.0f, 0);
    port_mouse_ui_resolve(&v, &r);
    check(g->sel_unit == 3, "unit list: the bases' tab has four rows");
    v = ui_view(100.0f, 300.0f, 1);
    port_mouse_ui_resolve(&v, &r);
    check(r.known && r.suppress && g->sel_unit == 3, "unit list: a click on the map behind does nothing");
    check(r.right_bits == PAD_TRIGGER_Z, "unit list: a right click leaves the list with Z (B does nothing in the list)");
    g->phase = 1;
    port_mouse_ui_resolve(&v, &r);
    check(r.right_bits == PAD_TRIGGER_Z, "(also with a unit queued, phase 1)");
    g->phase = 2;
    port_mouse_ui_resolve(&v, &r);
    check(r.right_bits == 0, "but while a destination is chosen a right click is B (cancel)");
    g->phase = 2;
    g->sel_side = 0;
    v = ui_view(378.0f + 48.0f + 24.0f, 72.0f + 24.0f, 0);
    port_mouse_ui_resolve(&v, &r);
    check(g->sel_side == 1, "unit list, destination: the tabs follow the pointer too");
    g->phase = 0xA;
    g->sel_side = 0;
    g->sel_unit = 0;
    v = ui_view(302.0f + 30.0f, 80.0f + 48.0f + 20.0f, 1);
    port_mouse_ui_resolve(&v, &r);
    check(g->sel_unit == 1 && r.known && r.suppress && r.right_bits == 0, "unit list, status window: the list still follows the pointer, a click presses nothing, B closes the window");
    g->phase = 0xB;
    v = ui_view(16.0f + 2 * 87 + 15 + 38, 16.0f + 448 - 0x74 + 38, 0);
    port_mouse_ui_resolve(&v, &r);
    check(g->stat_mon == 2 && r.suppress, "unit list, monsters: the pointer over monster tile 2 selects it");
    v = ui_view(16.0f + 0 * 87 + 15 + 38, 16.0f + 448 - 0x74 + 38, 0);
    port_mouse_ui_resolve(&v, &r);
    check(g->stat_mon == 0, "unit list, monsters: and tile 0");
    v = ui_view(302.0f + 30.0f, 80.0f + 20.0f, 0);
    g->sel_unit = 1;
    port_mouse_ui_resolve(&v, &r);
    check(g->sel_unit == 1, "unit list, monsters: the list is frozen (up and down do nothing there)");
    g->phase = 0;
    g->input_guard = 1;
    v = ui_view(302.0f + 30.0f, 80.0f + 20.0f, 1);
    port_mouse_ui_resolve(&v, &r);
    check(r.hold && g->sel_unit == 1, "unit list: while its animation runs (the input guard) the selection waits and a click is held");
    g->input_guard = 0;
    g->sel_step = 0;
    port_mouse_ui_resolve(&v, &r);
    check(r.hold, "unit list: and while the rows slide in");
    g->sel_step = 0x30;
    g->phase = 0x1D;
    port_mouse_ui_resolve(&v, &r);
    check(r.known && r.suppress, "unit list: a phase it does not know takes no click");

    /* the HUD's anchors are those of the frame before: a pointer that moved while the cursor travelled is asked about again on the next ticks */
    g->mode = 1;
    g->phase = 0;
    g->sel_step = 0x30;
    g->sel_side = 0;
    g->sel_unit = 1;
    g->input_guard = 1;
    v = ui_view(302.0f + 30.0f, 80.0f + 20.0f, 0);
    port_mouse_ui_resolve(&v, &r);
    check(g->sel_unit == 1, "retry: while the cursor travels the pointer over row 0 selects nothing");
    g->input_guard = 0;
    port_mouse_ui_resolve(&v, &r);
    check(g->sel_unit == 0, "retry: and the same pointer, not moved, selects it on the next tick");
    for (i = 0; i < 2; i++) {
        port_mouse_ui_resolve(&v, &r); /* the rest of the three ticks */
    }
    g->sel_unit = 1;
    port_mouse_ui_resolve(&v, &r);
    check(g->sel_unit == 1, "retry: for three ticks only, so a D-pad step later is not taken back");

    /* the pause screen: a click anywhere is START */
    g->mode = 0;
    sys_paused_set(1);
    v = ui_view(100.0f, 100.0f, 1);
    port_mouse_ui_resolve(&v, &r);
    check(r.known && r.prompt && r.click_bits == 0x1000, "pause: a click anywhere on the pause screen is START");
    sys_paused_set(0);
    v = ui_view(100.0f, 100.0f, 1);
    port_mouse_ui_resolve(&v, &r);
    check(r.click_bits == 0, "(and not once the game runs again)");

    /* plates that fade: a row both panels agree on stays solid while the panel fades in; one that changed holds the click */
    g->mode = 0;
    g->phase = 0xA;
    map_menu_panels[0].flags = 1 | (1u << (2 + 20));
    map_menu_panels[0].alpha = 0x20;
    map_menu_panels[0].x = 426;
    map_menu_panels[0].y = 244;
    map_menu_panels[0].len[2] = 6;
    map_menu_panels[0].icon[2] = 4;
    map_menu_panels[0].len[3] = 6;
    map_menu_panels[0].icon[3] = 1;
    v = ui_view(470.0f, 244.0f + 2 * 32 + 10.0f, 1);
    port_mouse_ui_resolve(&v, &r);
    check(r.prompt && r.click_bits == 0x0010 && !r.hold, "map plates: a row that is flagged solid is clickable although the panel is fading in");
    v = ui_view(470.0f, 244.0f + 3 * 32 + 10.0f, 1);
    port_mouse_ui_resolve(&v, &r);
    check(!r.prompt && r.hold && r.suppress && r.click_bits == 0, "map plates: a row that is still fading in holds the click (it presses nothing yet and is not A)");
    map_menu_panels[0].alpha = 0x80;
    port_mouse_ui_resolve(&v, &r);
    check(r.prompt && r.click_bits == 0x0200 && !r.hold, "map plates: and it is clickable once it has faded in");
    /* the press that waited takes the meaning it has when the game sees it */
    map_menu_panels[0].alpha = 0x20;
    port_mouse_test_reset();
    port_mouse_game_test_reset(-1.0e9f);
    port_mouse_set_blocked(0);
    port_mouse_inject_move_view(470.0f - 320.0f, 240.0f - (244.0f + 3 * 32 + 10.0f));
    port_mouse_inject_button(1, 1);
    port_mouse_game_begin_tick(400);
    port_PADRead(pads);
    check((pads[PAD_CHAN0].button & (PAD_BUTTON_A | PAD_BUTTON_B)) == 0, "latch: a click on a plate that is fading in is held back");
    map_menu_panels[0].alpha = 0x80;
    {
        int ticks, pressed_b = 0, pressed_a = 0;

        /* the press then waits two more ticks (the HUD's anchors are those of the frame before) and is B when the game sees it */
        for (ticks = 0; ticks < 5 && !pressed_b; ticks++) {
            port_mouse_game_begin_tick(401 + ticks);
            port_PADRead(pads);
            pressed_b = (pads[PAD_CHAN0].button & PAD_BUTTON_B) != 0;
            pressed_a |= (pads[PAD_CHAN0].button & PAD_BUTTON_A) != 0;
        }
        check(pressed_b && !pressed_a && ticks == 3,
              "latch: and presses the plate's button (B), not A, two ticks after the plate is there (the HUD's anchors lag a frame)");
    }
    port_mouse_inject_button(1, 0);
    port_mouse_game_begin_tick(402);
    port_mouse_test_reset();
    port_mouse_game_test_reset(-1.0e9f);

    /* the build window ("What do you want to build?", the base menu's EQUIPMENT): the arrows above and below the picture are D-pad up and down, the
       wheel steps the facility (seven, wrapping) with the cursor's snap and the input guard, as the D-pad's step does */
    {
        static MapNode node;
        MapNode* saved_node = (MapNode*)g_map_units[2][0].data;

        memset(&node, 0, sizeof(node));
        g_map_units[2][0].data = &node;
        memset(&map_menu_panels[0], 0, sizeof(map_menu_panels[0]));
        g->mode = 2;
        g->phase = 0x14;
        g->menu_base = 0;
        g->win_x = 304;
        g->win_y = 88;
        g->list_x = 16;
        g->list_y = 16;
        g->list_h = 448;
        g->input_guard = 0;
        g->menu_slot = 3;
        g->menu_item = 0;
        g->cursor.flags = 0;
        port_mouse_ui_begin_tick(22);
        v = ui_view(304.0f + 56.0f, 88.0f + 41.0f, 0);
        port_mouse_ui_resolve(&v, &r);
        check(r.known && r.prompt && r.click_bits == 0x0008, "build window: the arrow above the picture presses D-pad up");
        v = ui_view(304.0f + 56.0f, 88.0f + 151.0f, 0);
        port_mouse_ui_resolve(&v, &r);
        check(r.prompt && r.click_bits == 0x0004, "build window: and the one below D-pad down");
        port_mouse_inject_wheel(-1.0f);
        v = ui_view(304.0f + 56.0f, 88.0f + 96.0f, 0);
        port_mouse_ui_resolve(&v, &r);
        check(g->menu_slot == 4 && g->input_guard == 1 && (g->cursor.flags & 2), "build window: a wheel notch down shows the next facility, snaps the cursor and raises the input guard");
        g->input_guard = 0;
        port_mouse_inject_wheel(2.0f);
        v = ui_view(304.0f + 56.0f, 88.0f + 96.0f, 0);
        port_mouse_ui_resolve(&v, &r);
        check(g->menu_slot == 2, "build window: two notches up go two back");
        g->input_guard = 0;
        g->menu_slot = 6;
        port_mouse_inject_wheel(-1.0f);
        v = ui_view(304.0f + 56.0f, 88.0f + 96.0f, 0);
        port_mouse_ui_resolve(&v, &r);
        check(g->menu_slot == 0, "build window: the facilities wrap round (6 to 0)");
        g->input_guard = 0;
        v = ui_view(16.0f + 87 + 15 + 38, 16.0f + 448 - 0x74 + 38, 0);
        port_mouse_ui_resolve(&v, &r);
        check(g->menu_item == 1 && r.known && !r.suppress, "build window: the pointer over the second slot tile selects it and a click there is A");
        g_map_units[2][0].data = saved_node;
    }

    /* the card menu's shoulder buttons: L and R icons of the grid's header, the sort keys' icons, the detail page's arrows; a middle drag turns the
       3D preview */
    {
        CardMenu* m = &g_cmenu;
        static CardMenu saved_card; /* 1.7 MB with 16-bit ids: not on the stack */
        float x, y, w, h;

        saved_card = *m;
        g_sys.cur_scene = SCENE_CARD_MENU_B;
        memset(m, 0, sizeof(*m));
        m->list_count = ROSTER_COUNT; /* the retail grid (card_menu.h CARD_GRID_LAST) */
        m->page_fade = 0x80;
        m->mode[0] = 4;
        m->sort_key[0] = 0;
        port_mouse_ui_begin_tick(23);
        port_mouse_ui_test_card_rect(6, 0, &x, &y, &w, &h);
        v = ui_view(x + 5.0f, y + 5.0f, 1);
        port_mouse_ui_resolve(&v, &r);
        check(r.known && r.prompt && r.click_bits == 0x0040, "card menu, grid: a click on the header's L icon presses L");
        port_mouse_ui_test_card_rect(7, 0, &x, &y, &w, &h);
        v = ui_view(x + 5.0f, y + 5.0f, 1);
        port_mouse_ui_resolve(&v, &r);
        check(r.prompt && r.click_bits == 0x0020, "card menu, grid: and the R icon R");
        port_mouse_ui_test_card_rect(8, 5, &x, &y, &w, &h);
        v = ui_view(x + 5.0f, y + 5.0f, 1);
        port_mouse_ui_resolve(&v, &r);
        check(m->sort_key[0] == 5 && r.known && r.suppress && r.click_bits == 0, "card menu, grid: a click on a sort key's icon selects the key (5) and presses nothing");
        port_mouse_inject_wheel(-2.0f);
        v = ui_view(x + 5.0f, y + 5.0f, 0);
        m->grid_top = 3;
        port_mouse_ui_resolve(&v, &r);
        check(m->grid_top == 5, "card menu, grid: the wheel scrolls the list over the header too");
        m->list_count = 9986; /* a grid of thousands of rows (new monsters): the wheel and the scroll bar keep the 16-bit first row */
        m->grid_top = 300;
        port_mouse_inject_wheel(-2.0f);
        port_mouse_ui_resolve(&v, &r);
        check(m->grid_top == 302, "card menu, grid of 9,986: the wheel scrolls from first row 300 to 302 (no 8-bit wrap)");
        m->list_count = ROSTER_COUNT;
        m->mode[0] = 3;
        port_mouse_ui_test_card_rect(9, 0, &x, &y, &w, &h);
        v = ui_view(x + 12.0f, y + 12.0f, 1);
        port_mouse_ui_resolve(&v, &r);
        check(r.prompt && r.click_bits == 0x0040, "card menu, formation: the left orange arrow is L (the detail page)");
        port_mouse_ui_test_card_rect(10, 0, &x, &y, &w, &h);
        v = ui_view(x + 12.0f, y + 12.0f, 1);
        port_mouse_ui_resolve(&v, &r);
        check(r.prompt && r.click_bits == 0x0020, "card menu, formation: and the right one R");
        m->mode[0] = 0;
        port_mouse_ui_test_card_rect(9, 0, &x, &y, &w, &h);
        v = ui_view(x + 12.0f, y + 12.0f, 1);
        port_mouse_ui_resolve(&v, &r);
        check(r.click_bits == 0, "card menu, marshal list: there are no arrows (L and R do nothing there)");
        /* the preview turns with a middle drag in the modes 3 to 7 (not in the marshal list), the middle click stays Y */
        {
            PADStatus pads[PAD_CHANMAX];

            port_mouse_test_reset();
            port_mouse_game_test_reset(-1.0e9f);
            port_mouse_set_blocked(0);
            m->mode[0] = 3;
            port_mouse_inject_move(300.0f, 300.0f);
            port_mouse_inject_button(2, 1);
            port_mouse_game_begin_tick(500);
            port_PADRead(pads);
            port_mouse_inject_move(310.0f, 300.0f);
            port_mouse_game_begin_tick(501);
            port_PADRead(pads);
            check(pads[PAD_CHAN0].substickX == 53 && (pads[PAD_CHAN0].button & PAD_BUTTON_Y) == 0, "card menu, formation: a middle drag of 10 pixels is the C stick (turns the 3D preview)");
            port_mouse_inject_button(2, 0);
            port_mouse_game_begin_tick(502);
            port_PADRead(pads);
            check((pads[PAD_CHAN0].button & PAD_BUTTON_Y) == 0, "(and a drag is not a Y press when the button is released)");
            port_mouse_game_begin_tick(503);
            m->mode[0] = 0;
            port_mouse_inject_button(2, 1);
            port_mouse_game_begin_tick(504);
            port_PADRead(pads);
            check((pads[PAD_CHAN0].button & PAD_BUTTON_Y) != 0, "in the marshal list the middle button is Y at once (no preview to turn)");
            port_mouse_inject_button(2, 0);
            port_mouse_game_begin_tick(505);
            port_mouse_test_reset();
            port_mouse_game_test_reset(-1.0e9f);
        }
        *m = saved_card;
    }

    *g = saved_map;
    map_menu_panels[0] = saved_panel[0];
    map_menu_panels[1] = saved_panel[1];
    map_menu_panel_cur = saved_panel_cur;
    g_sys.cur_scene = saved_scene;
    port_mouse_ui_begin_tick(21);
}

static int file_has_line(const char* path, const char* line)
{
    FILE* f = fopen(path, "r");
    char buf[1100];
    int found = 0;

    if (f == NULL) {
        return 0;
    }
    while (fgets(buf, sizeof(buf), f) != NULL) {
        size_t n = strlen(buf);

        while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r')) {
            buf[--n] = '\0';
        }
        if (strcmp(buf, line) == 0) {
            found = 1;
        }
    }
    fclose(f);
    return found;
}

static void test_settings(void)
{
    char tmp[600];
    char orig[600];
    char err[160];
    PortMouseView v;
    PortMouseOptions o;
    char temp[600];
    PADStatus st;

    if (!port_fs_temp_dir(temp, sizeof(temp))) { /* the temp folder (TEMP; TMPDIR or /tmp), never the current folder */
        snprintf(temp, sizeof(temp), ".");
    }
    snprintf(orig, sizeof(orig), "%s", port_settings_path());
    snprintf(tmp, sizeof(tmp), "%s/fbk_selftest_mouse.ini", temp);
    remove(tmp);
    port_settings_set_path(tmp);

    port_mouse_reset_defaults();
    check(port_settings_get_int("mouse.enabled") == 0 && strcmp(port_settings_get_enum_name("mouse.left"), "a") == 0 &&
              strcmp(port_settings_get_enum_name("mouse.right"), "b") == 0 && strcmp(port_settings_get_enum_name("mouse.middle"), "y") == 0 &&
              strcmp(port_settings_get_enum_name("mouse.cursor"), "show") == 0 && port_settings_get_int("mouse.hover_select") == 1 &&
              port_settings_get_int("mouse.edge_pan") == 1 && port_settings_get_int("mouse.wheel_zoom") == 1 &&
              port_settings_get_int("mouse.drag_rotate") == 1,
          "defaults: the mouse is off (experimental), left = A, right = B, middle = Y, edge scrolling, wheel zoom, drag turn, pointer shown");

    set("mouse.left", "start");
    set("mouse.cursor", "auto");
    port_settings_set_float("mouse.edge_pan_speed", 1.5f);
    port_settings_set_int("mouse.hover_select", 0);
    check(port_settings_save() && file_has_line(tmp, "mouse.left = start") && file_has_line(tmp, "mouse.cursor = auto") &&
              file_has_line(tmp, "mouse.edge_pan_speed = 1.5") && file_has_line(tmp, "mouse.hover_select = false"),
          "mouse settings are written to the settings file");
    port_mouse_reset_defaults();
    check(port_settings_load() && strcmp(port_settings_get_enum_name("mouse.left"), "start") == 0 &&
              near(port_settings_get_float("mouse.edge_pan_speed"), 1.5f, 1e-4f) && port_settings_get_int("mouse.hover_select") == 0,
          "and read back");
    port_mouse_options(&o);
    check(o.hover_select == 0 && near(o.edge_pan_speed, 1.5f, 1e-4f), "the game side sees the changed options (live, no restart)");

    /* --no-mouse / PORT_MOUSE=0 force it off for the run without touching the file */
    port_mouse_reset_defaults();
    port_settings_set_int("mouse.enabled", 1); /* the user turned it on */
    check(port_settings_save() && file_has_line(tmp, "mouse.enabled = true"), "(saved: enabled)");
    check(port_settings_set_text("mouse.enabled", "false", PORT_SETTING_FROM_CLI, err, sizeof(err)) && port_settings_overridden("mouse.enabled") == 1,
          "--no-mouse is a command-line override");
    port_mouse_test_reset();
    port_mouse_inject_move_permille(500, 500);
    port_mouse_inject_button(1, 1);
    st = tick(900, 0, 0, 0);
    port_mouse_view(&v);
    check(!v.enabled && (st.button & PAD_BUTTON_A) == 0, "with it the game ignores the mouse");
    port_mouse_inject_button(1, 0);
    check(port_settings_save() && file_has_line(tmp, "mouse.enabled = true") && !file_has_line(tmp, "mouse.enabled = false"),
          "and the file keeps the saved value");
    port_settings_set_int("mouse.enabled", 1);
    port_mouse_inject_button(1, 1);
    st = tick(901, 0, 0, 0);
    check((st.button & PAD_BUTTON_A) != 0, "the user turning it on in the menu takes the override away");
    port_mouse_inject_button(1, 0);
    tick(902, 0, 0, 0);

    port_mouse_reset_defaults();
    port_mouse_test_reset();
    port_settings_set_path(orig);
    remove(tmp);
}

int port_selftest_mouse(void)
{
    failures = 0;
    port_mouse_init(); /* already up in a real start; idempotent */
    isolate_settings();
    test_mapping();
    test_state_machine();
    test_pad();
    test_capture();
    test_bindings();
    test_map_pointer();
    test_menus();
    test_menus2();
    test_stage3_device();
    test_stage3_screens();
    test_script();
    test_settings();
    restore_settings();
    return failures;
}
