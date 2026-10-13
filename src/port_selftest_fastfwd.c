/*
 * Self test of hold-to-fast-forward (--selftest, called from port_selftest.c): the settings, the key and gamepad state, the
 * group logic (which ticks are silent, which one is shown, what ends a group), the retrace period, the audio switch and the
 * frame generation layer's part (a silent tick is held and thrown away, the shown tick is live whatever the frame rate is).
 * The loop's own behaviour (ticks per presented frame, normal speed after release) is measured on a real run: port/docs/fast-forward.md.
 */
#include "port_fastfwd.h"

#include <stdio.h>
#include <string.h>

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_joystick.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_timer.h>
#include <aurora/aurora.h>
#include <aurora/event.h>
#include <dolphin/gx.h>
#include <dolphin/mtx.h>

#include "port_audio.h"
#include "port_framegen.h"
#include "port_menu.h"
#include "port_settings.h"
#include "port_vi.h"

uint32_t port_fifo_size(void); /* port_fifo_tap.cpp */

static int failures;

static void check(int ok, const char* what)
{
    printf("[selftest] %s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) {
        failures++;
    }
}

static void send_key(SDL_Scancode sc, int down, int repeat)
{
    struct AuroraEvent e;

    memset(&e, 0, sizeof(e));
    e.type = AURORA_SDL_EVENT;
    e.sdl.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    e.sdl.key.scancode = sc;
    e.sdl.key.down = down != 0;
    e.sdl.key.repeat = repeat != 0;
    port_ff_handle_event(&e);
}

/* One tick of the loop as far as this module is concerned. Returns the mode. */
static PortFfMode tick(int blocked, int shown_after_all)
{
    PortFfMode m = port_ff_tick_begin(blocked);

    port_ff_tick_end(m, m == PORT_FF_SILENT ? shown_after_all : 1);
    return m;
}

static void test_settings(void)
{
    const PortSettingDef* d;

    port_settings_reset("ff.speed"); /* a settings file of the user's may hold other values: the test looks at the defaults */
    port_settings_reset("ff.key");
    port_settings_reset("ff.pad");
    port_settings_reset("ff.indicator");
    check(port_settings_get_int("ff.speed") == 4, "ff.speed defaults to 4");
    d = port_settings_find("ff.speed");
    check(d != NULL && d->min == PORT_FF_SPEED_MIN && d->max == PORT_FF_SPEED_MAX && d->min == 2 && d->max == 8, "ff.speed is 2 to 8");
    check(strcmp(port_settings_get_string("ff.key"), "`") == 0 && port_ff_test_scancode() == (int)SDL_SCANCODE_GRAVE,
          "the default key is the backtick (Tab is the Z button by default) and resolves to its scancode");
    check(port_settings_get_string("ff.pad")[0] == '\0', "no gamepad button by default");
    check(port_settings_get_int("ff.indicator") == 1, "the indicator is on by default");
    port_settings_set_int("ff.speed", 100);
    check(port_settings_get_int("ff.speed") == 8, "a speed above 8 is clamped");
    port_settings_set_int("ff.speed", 1);
    check(port_settings_get_int("ff.speed") == 2, "a speed below 2 is clamped");
    port_settings_reset("ff.speed");
}

static void test_groups(void)
{
    int i;
    PortFfMode seq[10];
    PortFfStats st;

    port_ff_test_reset();
    check(!port_ff_active() && port_ff_speed() == 1, "nothing is held: not active, speed 1");
    check(tick(0, 0) == PORT_FF_OFF && tick(0, 0) == PORT_FF_OFF, "ticks are ordinary while the key is up");

    port_ff_test_force(1);
    for (i = 0; i < 9; i++) {
        seq[i] = tick(0, 0);
    }
    check(seq[0] == PORT_FF_SILENT && seq[1] == PORT_FF_SILENT && seq[2] == PORT_FF_SILENT && seq[3] == PORT_FF_PRESENT &&
              seq[4] == PORT_FF_SILENT && seq[5] == PORT_FF_SILENT && seq[6] == PORT_FF_SILENT && seq[7] == PORT_FF_PRESENT && seq[8] == PORT_FF_SILENT,
          "speed 4: three silent ticks, then one shown, over and over");
    check(port_ff_active() && port_ff_speed() == 4, "active at speed 4");
    port_ff_stats(&st);
    check(st.activations == 1 && st.ticks_silent == 7 && st.ticks_presented == 2 && st.groups == 2, "statistics: 7 silent, 2 shown, 2 groups, 1 activation");

    /* The key goes up in the middle of a group: the very next tick is ordinary, and a new press starts a new group. */
    port_ff_test_force(0);
    check(tick(0, 0) == PORT_FF_OFF && !port_ff_active() && port_ff_speed() == 1, "releasing the key: the next tick is ordinary, speed back to 1");
    port_ff_test_force(1);
    check(tick(0, 0) == PORT_FF_SILENT, "pressing it again starts a new group with a silent tick");
    port_ff_test_force(-1);

    /* Speeds: the group length follows ff.speed, latched when a group starts. */
    port_ff_test_reset();
    port_settings_set_int("ff.speed", 2);
    port_ff_test_force(1);
    check(tick(0, 0) == PORT_FF_SILENT && tick(0, 0) == PORT_FF_PRESENT && tick(0, 0) == PORT_FF_SILENT && tick(0, 0) == PORT_FF_PRESENT,
          "speed 2: one silent, one shown");
    check(tick(0, 0) == PORT_FF_SILENT, "a group of 2 begins");
    port_settings_set_int("ff.speed", 8);
    check(port_ff_speed() == 2 && tick(0, 0) == PORT_FF_PRESENT, "a speed changed in the middle of a group applies to the next group (this one stays at 2)");
    for (i = 0; i < 7; i++) {
        if (tick(0, 0) != PORT_FF_SILENT) {
            break;
        }
    }
    check(i == 7 && port_ff_speed() == 8, "speed 8 in the next group: seven silent ticks");
    check(tick(0, 0) == PORT_FF_PRESENT, "... then the shown one");
    port_settings_reset("ff.speed");

    /* Blocked: a movie, the pause screen. */
    port_ff_test_reset();
    port_ff_test_force(1);
    check(tick(0, 0) == PORT_FF_SILENT, "held: a silent tick");
    check(tick(1, 0) == PORT_FF_OFF && !port_ff_active(), "blocked: an ordinary tick, not active");
    port_ff_stats(&st);
    check(st.blocked_ticks == 1, "the blocked tick is counted");
    check(tick(0, 0) == PORT_FF_SILENT, "no longer blocked, key still held: a new group starts");

    /* A silent tick that had to be shown after all (a snapshot was asked for) ends the group. */
    check(tick(0, 0) == PORT_FF_SILENT, "second tick of the group");
    check(tick(0, 1) == PORT_FF_SILENT, "third tick (speed 4: still silent) is shown after all");
    port_ff_stats(&st);
    check(st.forced_shown == 1, "counted as shown after all");
    check(tick(0, 0) == PORT_FF_SILENT, "a new group starts after it");
    port_ff_test_reset();
}

static void test_keys(void)
{
    struct AuroraEvent e;

    port_ff_test_reset();
    check(tick(0, 0) == PORT_FF_OFF, "no key: ordinary");
    send_key(SDL_SCANCODE_F5, 1, 0);
    check(tick(0, 0) == PORT_FF_OFF, "another key does nothing");
    send_key(SDL_SCANCODE_GRAVE, 1, 0);
    check(tick(0, 0) == PORT_FF_SILENT && port_ff_active(), "the backtick down: fast forward on");
    send_key(SDL_SCANCODE_GRAVE, 1, 1);
    check(tick(0, 0) == PORT_FF_SILENT, "key repeats change nothing");
    send_key(SDL_SCANCODE_GRAVE, 0, 0);
    check(tick(0, 0) == PORT_FF_OFF && !port_ff_active(), "the backtick up: off at the next tick");

    /* The window loses the focus while the key is held: the release would never arrive. */
    send_key(SDL_SCANCODE_GRAVE, 1, 0);
    check(tick(0, 0) == PORT_FF_SILENT, "held again");
    memset(&e, 0, sizeof(e));
    e.type = AURORA_SDL_EVENT;
    e.sdl.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    port_ff_handle_event(&e);
    check(tick(0, 0) == PORT_FF_OFF, "focus lost: off");
    send_key(SDL_SCANCODE_GRAVE, 1, 0);
    check(tick(0, 0) == PORT_FF_SILENT, "held again");
    memset(&e, 0, sizeof(e));
    e.type = AURORA_PAUSED;
    port_ff_handle_event(&e);
    check(tick(0, 0) == PORT_FF_OFF, "Aurora paused (minimised): off");
    send_key(SDL_SCANCODE_GRAVE, 0, 0);

    /* A text field that is being typed in keeps the key. */
    port_menu_test_force_text_input(1);
    send_key(SDL_SCANCODE_GRAVE, 1, 0);
    check(tick(0, 0) == PORT_FF_OFF, "typing in a menu field: the key does not start fast forward");
    port_menu_test_force_text_input(0);
    send_key(SDL_SCANCODE_GRAVE, 0, 0);

    /* A rebind that is waiting for a key owns it. */
    port_menu_test_begin_capture(0, 1);
    send_key(SDL_SCANCODE_GRAVE, 1, 0);
    check(tick(0, 0) == PORT_FF_OFF, "while a rebind waits for a key: not started");
    port_menu_test_cancel_capture();
    send_key(SDL_SCANCODE_GRAVE, 0, 0);

    /* Rebinding it. */
    port_settings_set_string("ff.key", "F7");
    check(port_ff_test_scancode() == (int)SDL_SCANCODE_F7, "ff.key = F7 resolves");
    send_key(SDL_SCANCODE_GRAVE, 1, 0);
    check(tick(0, 0) == PORT_FF_OFF, "the old key no longer acts");
    send_key(SDL_SCANCODE_GRAVE, 0, 0);
    send_key(SDL_SCANCODE_F7, 1, 0);
    check(tick(0, 0) == PORT_FF_SILENT, "the new key acts");
    port_settings_set_string("ff.key", "");
    check(port_ff_test_scancode() == 0 && tick(0, 0) == PORT_FF_OFF, "an empty ff.key: no key, and a key held when it was cleared is dropped");
    send_key(SDL_SCANCODE_F7, 0, 0);
    port_settings_reset("ff.key");
    check(port_ff_test_scancode() == (int)SDL_SCANCODE_GRAVE, "reset to default: the backtick again");
    port_ff_test_reset();
}

/* A real SDL key event through Aurora's input layers, as the main loop gets one (the capture of a rebind sits above every other layer). */
static void push_key(SDL_Scancode sc, int down)
{
    SDL_Event e;

    memset(&e, 0, sizeof(e));
    e.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    e.key.timestamp = SDL_GetTicksNS();
    e.key.scancode = sc;
    e.key.key = SDL_GetKeyFromScancode(sc, SDL_KMOD_NONE, false);
    e.key.down = down != 0;
    SDL_PushEvent(&e);
    aurora_update();
}

/* The Controls tab's click-to-capture of the fast-forward key (the same capture as the other bindings). */
static void test_capture(void)
{
    port_settings_reset("ff.key");
    port_settings_reset("ff.pad");
    port_menu_test_begin_capture(-3, 1);
    check(port_menu_test_capturing() == 1, "the rebind of the fast-forward key starts");
    push_key(SDL_SCANCODE_F9, 1);
    push_key(SDL_SCANCODE_F9, 0);
    port_menu_test_pump();
    check(port_menu_test_capturing() == 0 && strcmp(port_settings_get_string("ff.key"), "F9") == 0 && port_ff_test_scancode() == (int)SDL_SCANCODE_F9,
          "the captured key is ff.key");

    port_menu_test_begin_capture(-3, 1);
    push_key(SDL_SCANCODE_ESCAPE, 1);
    push_key(SDL_SCANCODE_ESCAPE, 0);
    port_menu_test_pump();
    check(port_menu_test_capturing() == 0 && strcmp(port_settings_get_string("ff.key"), "F9") == 0, "Esc cancels it and keeps the old key");

    port_menu_test_begin_capture(-3, 0); /* the gamepad cell: a key is the wrong kind of input */
    push_key(SDL_SCANCODE_G, 1);
    push_key(SDL_SCANCODE_G, 0);
    port_menu_test_pump();
    check(port_menu_test_capturing() == 1 && port_settings_get_string("ff.pad")[0] == '\0', "a key does not satisfy the gamepad rebind: it keeps waiting");
    port_menu_test_cancel_capture();
    port_settings_reset("ff.key");
}

/* A virtual gamepad for the optional gamepad button (the same SDL polling as the menu's Back shortcut). */
static void test_gamepad(void)
{
    SDL_VirtualJoystickDesc desc;
    SDL_JoystickID id;
    SDL_Joystick* joy;

    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    desc.name = "Port selftest gamepad (fast forward)";
    aurora_set_background_input(true);
    id = SDL_AttachVirtualJoystick(&desc);
    joy = id != 0 ? SDL_OpenJoystick(id) : NULL;
    aurora_update();
    aurora_update();
    if (joy == NULL) {
        check(0, "a virtual gamepad could be attached");
        if (id != 0) {
            SDL_DetachVirtualJoystick(id);
        }
        aurora_set_background_input(false);
        return;
    }
    port_ff_test_reset();
    /* the click-to-capture of the button: the next gamepad button pressed is ff.pad */
    port_menu_test_begin_capture(-3, 0);
    SDL_SetJoystickVirtualButton(joy, (int)SDL_GAMEPAD_BUTTON_RIGHT_STICK, true);
    aurora_update();
    SDL_SetJoystickVirtualButton(joy, (int)SDL_GAMEPAD_BUTTON_RIGHT_STICK, false);
    aurora_update();
    port_menu_test_pump();
    check(port_menu_test_capturing() == 0 && strcmp(port_settings_get_string("ff.pad"), "rightstick") == 0, "the rebind captures the gamepad button: ff.pad = rightstick");
    port_settings_reset("ff.pad");
    SDL_SetJoystickVirtualButton(joy, (int)SDL_GAMEPAD_BUTTON_RIGHT_STICK, true);
    aurora_update();
    check(tick(0, 0) == PORT_FF_OFF, "no gamepad button bound: holding the right stick click does nothing");
    port_settings_set_string("ff.pad", "rightstick");
    check(tick(0, 0) == PORT_FF_SILENT && port_ff_active(), "ff.pad = rightstick: the held button starts fast forward");
    SDL_SetJoystickVirtualButton(joy, (int)SDL_GAMEPAD_BUTTON_RIGHT_STICK, false);
    aurora_update();
    check(tick(0, 0) == PORT_FF_OFF && !port_ff_active(), "released: off at the next tick");
    SDL_SetJoystickVirtualButton(joy, (int)SDL_GAMEPAD_BUTTON_BACK, true);
    aurora_update();
    check(tick(0, 0) == PORT_FF_OFF, "another button does nothing");
    SDL_SetJoystickVirtualButton(joy, (int)SDL_GAMEPAD_BUTTON_BACK, false);
    port_settings_set_string("ff.pad", "nonsense");
    check(tick(0, 0) == PORT_FF_OFF, "an unknown button name binds nothing");
    port_settings_reset("ff.pad");
    SDL_CloseJoystick(joy);
    SDL_DetachVirtualJoystick(id);
    aurora_update();
    aurora_update();
    aurora_set_background_input(false);
    port_ff_test_reset();
}

static void test_clock_and_audio(void)
{
    port_ff_test_reset();
    check(port_vi_period_ns() == 1000000000ull / 60ull, "the virtual retrace is 1/60 s normally");
    port_ff_test_force(1);
    tick(0, 0);
    check(port_vi_period_ns() == 1000000000ull / 60ull / 4ull, "at speed 4 a retrace takes a quarter of that");
    check(port_audio_fastforward() == 1, "the sound is switched to fast forward (nothing is mixed)");
    port_ff_test_force(0);
    tick(0, 0);
    check(port_vi_period_ns() == 1000000000ull / 60ull && port_audio_fastforward() == 0, "released: the normal period and the sound back at once");
    port_ff_test_reset();
}

/* The frame generation layer's part, without a window: a silent tick is held back at 30 fps and its commands are dropped, the shown
 * tick of a group is live at any frame rate. */
static void test_framegen(void)
{
    int held;
    uint32_t bytes;
    int saved_fps = port_settings_get_int("graphics.fps"); /* the user's own setting is put back at the end */

    port_settings_set_int("graphics.fps", 0); /* the entry "30" (port_framegen.c) */
    port_ff_test_reset();
    port_framegen_set_ff(PORT_FF_OFF);
    held = port_framegen_tick_begin(0, 8, 2);
    check(held == 0 && !port_framegen_holding(), "30 fps, an ordinary tick: live, as always");

    port_framegen_set_ff(PORT_FF_SILENT);
    held = port_framegen_tick_begin(1, 8, 2);
    check(held == 1 && port_framegen_holding(), "30 fps, a silent tick: held back (its commands can be taken out)");
    {
        Mtx m;

        MTXIdentity(m);
        GXLoadPosMtxImm(m, GX_PNMTX0); /* an XF write: 12 floats into the buffer */
    }
    bytes = port_fifo_size();
    check(bytes > 0, "its GX calls wrote commands into Aurora's buffer (and nothing was published)");
    port_framegen_tick_discard();
    check(!port_framegen_holding() && port_fifo_size() == 0, "the discard takes them out and the buffer is empty");

    port_framegen_set_ff(PORT_FF_PRESENT);
    held = port_framegen_tick_begin(2, 8, 2);
    check(held == 0 && !port_framegen_holding(), "the shown tick of a group is live");

    port_settings_set_int("graphics.fps", 1); /* the entry "60" (port_framegen.c) */
    port_framegen_set_ff(PORT_FF_OFF);
    held = port_framegen_tick_begin(3, 8, 2);
    check(held == 1, "frame generation above 30 fps: an ordinary tick is held back as before");
    port_framegen_tick_discard(); /* leave nothing behind */
    port_framegen_set_ff(PORT_FF_PRESENT);
    held = port_framegen_tick_begin(4, 8, 2);
    check(held == 0 && !port_framegen_holding(), "... but the shown tick of a fast-forward group is live and not interpolated");
    port_framegen_set_ff(PORT_FF_SILENT);
    held = port_framegen_tick_begin(5, 8, 2);
    check(held == 1, "... and a silent one is held for the discard");
    port_framegen_tick_discard();
    port_settings_set_int("graphics.fps", 0);
    port_framegen_set_ff(PORT_FF_OFF);
    held = port_framegen_tick_begin(6, 8, 2);
    check(held == 0, "back to 30 fps: live again");
    port_settings_set_int("graphics.fps", saved_fps);
}

int port_selftest_fastfwd(void)
{
    failures = 0;
    test_settings();
    test_groups();
    test_keys();
    test_capture();
    test_gamepad();
    test_clock_and_audio();
    test_framegen();
    port_ff_test_reset();
    return failures;
}
