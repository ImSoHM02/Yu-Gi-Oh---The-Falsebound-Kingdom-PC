/*
 * Hold-to-fast-forward: the key and gamepad state, the group logic that says which ticks are silent, and the settings
 * (docs/fast-forward.md). The pieces that act are elsewhere: port_loop.c asks port_ff_tick_begin once per tick and runs the
 * silent ones without presenting them (port_framegen.c throws their GX commands away), sdk_vi.c divides the virtual retrace
 * period by port_ff_speed(), and audio_out.cpp stops mixing while port_audio_set_fastforward(1).
 */
#include "port_fastfwd.h"

#include <stdio.h>
#include <string.h>

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_scancode.h>
#include <aurora/event.h>

#include "port_audio.h"
#include "port_menu.h"
#include "port_settings.h"

static const PortSettingDef k_ff_settings[] = {
    { "ff.speed", PORT_SETTING_INT, "Fast forward", "Fast-forward speed", 4, 0, NULL, PORT_FF_SPEED_MIN, PORT_FF_SPEED_MAX, 0, 0, NULL,
      "game ticks run for every frame shown while the fast-forward key is held (2 = twice as fast, 8 = eight times); the game's own "
      "logic is unchanged, the sound is off while it runs" },
    { "ff.key", PORT_SETTING_STRING, "Fast forward", "Fast-forward key", 0, 0, "`", 0, 0, 0, 0, NULL,
      "hold this key to fast forward (an SDL key name, such as ` or F2; empty = none). It is a key of its own: Tab is the Z button "
      "by default" },
    { "ff.pad", PORT_SETTING_STRING, "Fast forward", "Fast-forward gamepad button", 0, 0, "", 0, 0, 0, 0, NULL,
      "hold this gamepad button to fast forward (an SDL gamepad button name, such as rightstick or back; empty = none)" },
    { "ff.indicator", PORT_SETTING_BOOL, "Fast forward", "Show an indicator", 1, 0, NULL, 0, 0, 0, 0, NULL,
      "shows \"Fast forward\" and the speed in a corner of the picture while it is on" },
};

static struct {
    unsigned gen;       /* settings generation the cached values below were read at */
    int scancode;       /* ff.key as an SDL scancode, 0 = none */
    int pad_button;     /* ff.pad as an SDL_GamepadButton, -1 = none */
    int speed;          /* ff.speed */
    int key_held;       /* the key is down (from events) */
    int forced;         /* test: -1 follows the real key, 0 / 1 forces */
    int active;         /* fast forward is in force (as of the last tick_begin) */
    int group_pos;      /* ticks of the group in progress that are done */
    int group_len;      /* its length (ff.speed when it started) */
    int ready;
    PortFfStats st;
} g = { 0, 0, -1, 4, 0, -1, 0, 0, 2, 0, { 0 } };

void port_ff_define_settings(void)
{
    size_t i;

    for (i = 0; i < sizeof(k_ff_settings) / sizeof(k_ff_settings[0]); i++) {
        port_settings_define(&k_ff_settings[i]);
    }
}

static void refresh(void)
{
    unsigned gen = port_settings_generation();
    int sc;
    int btn;
    const char* s;

    if (g.ready && gen == g.gen) {
        return;
    }
    g.ready = 1;
    g.gen = gen;
    s = port_settings_get_string("ff.key");
    sc = s != NULL && s[0] != '\0' ? (int)SDL_GetScancodeFromName(s) : 0;
    if (sc != g.scancode) {
        g.key_held = 0; /* rebound while held: the old key's release is no longer ours to see */
    }
    g.scancode = sc;
    s = port_settings_get_string("ff.pad");
    btn = s != NULL && s[0] != '\0' ? (int)SDL_GetGamepadButtonFromString(s) : -1;
    g.pad_button = btn == (int)SDL_GAMEPAD_BUTTON_INVALID ? -1 : btn;
    g.speed = port_settings_get_int("ff.speed");
    if (g.speed < PORT_FF_SPEED_MIN) {
        g.speed = PORT_FF_SPEED_MIN;
    } else if (g.speed > PORT_FF_SPEED_MAX) {
        g.speed = PORT_FF_SPEED_MAX;
    }
}

void port_ff_handle_event(const struct AuroraEvent* event)
{
    refresh();
    if (event->type == AURORA_PAUSED) {
        g.key_held = 0;
        return;
    }
    if (event->type != AURORA_SDL_EVENT) {
        return;
    }
    switch (event->sdl.type) {
    case SDL_EVENT_KEY_DOWN:
        /* A rebind that waits for a key and a text field that is being typed in own the key. */
        if (!event->sdl.key.repeat && g.scancode != 0 && (int)event->sdl.key.scancode == g.scancode && !port_menu_capturing() &&
            !port_menu_text_input_wanted()) {
            g.key_held = 1;
        }
        break;
    case SDL_EVENT_KEY_UP:
        if (g.scancode != 0 && (int)event->sdl.key.scancode == g.scancode) {
            g.key_held = 0;
        }
        break;
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        g.key_held = 0; /* the release would never arrive */
        break;
    default:
        break;
    }
}

/* The gamepad button is down on any connected gamepad (SDL's state, polled like the menu's Back-button shortcut). */
static int pad_down(void)
{
    int n = 0;
    SDL_JoystickID* ids;
    int down = 0;
    int i;

    if (g.pad_button < 0) {
        return 0;
    }
    ids = SDL_GetGamepads(&n);
    for (i = 0; i < n && ids != NULL; i++) {
        SDL_Gamepad* pad = SDL_GetGamepadFromID(ids[i]);

        if (pad != NULL && SDL_GetGamepadButton(pad, (SDL_GamepadButton)g.pad_button)) {
            down = 1;
        }
    }
    SDL_free(ids);
    return down;
}

PortFfMode port_ff_tick_begin(int blocked)
{
    int want;

    refresh();
    want = g.forced >= 0 ? g.forced != 0 : (g.key_held || pad_down());
    if (want && blocked) {
        g.st.blocked_ticks++;
        want = 0;
    }
    if (want && !g.active) {
        g.active = 1;
        g.group_pos = 0;
        g.st.activations++;
        port_audio_set_fastforward(1);
    } else if (!want && g.active) {
        g.active = 0;
        g.group_pos = 0;
        port_audio_set_fastforward(0);
    }
    if (!g.active) {
        return PORT_FF_OFF;
    }
    if (g.group_pos == 0) {
        g.group_len = g.speed; /* the speed in force is latched for the group */
    }
    return g.group_pos < g.group_len - 1 ? PORT_FF_SILENT : PORT_FF_PRESENT;
}

void port_ff_tick_end(PortFfMode mode, int shown)
{
    switch (mode) {
    case PORT_FF_SILENT:
        if (shown) {
            g.st.forced_shown++; /* it had to be shown: this is where the group ends */
            g.group_pos = 0;
        } else {
            g.st.ticks_silent++;
            g.group_pos++;
        }
        break;
    case PORT_FF_PRESENT:
        g.st.ticks_presented++;
        g.st.groups++;
        g.group_pos = 0;
        break;
    default:
        break;
    }
}

int port_ff_active(void)
{
    return g.active;
}

int port_ff_speed(void)
{
    return g.active ? g.group_len : 1;
}

void port_ff_stats(PortFfStats* out)
{
    *out = g.st;
}

/* ---- test hooks ----------------------------------------------------------------------------------------------------- */

void port_ff_test_force(int held)
{
    g.forced = held < 0 ? -1 : (held != 0);
}

int port_ff_test_scancode(void)
{
    refresh();
    return g.scancode;
}

void port_ff_test_reset(void)
{
    g.key_held = 0;
    g.forced = -1;
    if (g.active) {
        port_audio_set_fastforward(0);
    }
    g.active = 0;
    g.group_pos = 0;
    memset(&g.st, 0, sizeof(g.st));
    g.ready = 0;
}
