/*
 * The settings menu's sounds (port_menu_sound.h; docs/settings-menu.md, "Menu sounds").
 *
 * The ids are the ones the game's own menus play (group 0, the common bank 0xBC of the disc's sd_intr/grp.pac): the title menu
 * (title.c) plays 0x9006 when its cursor moves, 0x9002 on A and 0x9001 on B, and 0x9000 when START opens it; the debug menu
 * (unit_8009C110.c) plays 0x9006 when a value changes; the card menu (card_menu.c) 0x9004 when the stick pages the grid; the map's
 * shops (map.c) 0x9003 when X marks or unmarks an entry and 0x900A when it cannot be afforded. Nothing is embedded: the sound
 * comes from the bank the game loaded from the player's disc, through the game's snd_play.
 *
 * Game state stays as it was. A 0x9nbb id starts a one-shot voice (sd_play_a) and draws no random number (only the timed
 * sequences, 0xFnnn, call sd_rand, and the driver's seed is not part of any hash); nothing of the game logic reads the voices
 * (snd_is_done looks only at streams), and the versus hash covers the battle state and the HSD and C random seeds, not the
 * driver. A sound starts only where it stops or steals no voice of the game's own sounds (port_snd_menu_check walks what the
 * driver and AXAcquireVoice would do); the menu's own earlier voices may be cut. It runs on the main thread, once per tick, right
 * after scene_update (where the game calls snd_play); never in the lockstep wait, the pause or the disc error screen.
 */
#include "port_menu_sound.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <game/sound_if.h>

#include "port_audio.h"
#include "port_settings.h"
#include "port_time.h"

#define MS 1000000ull

static const int k_ids[PORT_MENU_SOUND_KINDS] = {
    0x9006, /* move */
    0x9006, /* change */
    0x9004, /* page */
    0x9003, /* toggle */
    0x9002, /* decide */
    0x900A, /* error */
    0x9001, /* back */
    0x9000, /* open */
    0x9001, /* close */
};
static const char* const k_names[PORT_MENU_SOUND_KINDS] = { "move", "change", "page", "toggle", "decide", "error", "back", "open", "close" };

enum { OWN_MAX = 8 };

static struct {
    int pending; /* a request waits */
    PortMenuSound kind;
    uint64_t at;
    uint64_t last_ns[PORT_MENU_SOUND_KINDS];
    uint64_t last_focus_ns; /* move or change */
    uint32_t own[OWN_MAX];  /* AX handles of the voices the menu started */
    int own_next;
    int trace;
    unsigned played, refused, dropped;
} g;

static uint64_t (*g_clock)(void) = port_clock_ns;
static int (*g_play)(int id) = NULL; /* the self test's stand-in for the real start */

static const PortSettingDef k_settings[] = {
    { "audio.menu_sounds", PORT_SETTING_BOOL, "Audio", "Menu sounds", 1, 0, NULL, 0, 0, 0, 0, NULL,
      "the settings menu plays the game's own interface sounds (cursor, confirm, back) when it is used" },
};

void port_menu_sound_define_settings(void)
{
    size_t i;

    for (i = 0; i < sizeof(k_settings) / sizeof(k_settings[0]); i++) {
        port_settings_define(&k_settings[i]);
    }
    g.trace = getenv("PORT_TRACE_MENU_SOUND") != NULL ? atoi(getenv("PORT_TRACE_MENU_SOUND")) : 0; /* 1 played and not played, 2 also each request */
}

void port_menu_sound(PortMenuSound kind)
{
    const uint64_t now = g_clock();

    if (kind < 0 || kind >= PORT_MENU_SOUND_KINDS) {
        return;
    }
    if (g.trace >= 2) {
        printf("[menu] sound asked: %s\n", k_names[kind]);
    }
    if (!g.pending || kind >= g.kind || now - g.at > 150 * MS) {
        g.pending = 1;
        g.kind = kind;
        g.at = now;
    }
}

/* The real start: the game's sound path, where it cuts nothing of the game's own sounds. */
static int play_real(int id)
{
    const int slot = id & 0xFF;
    int r;
    int i;

    if (!snd_group_loaded(0)) {
        return -1;
    }
    for (i = 0; i < OWN_MAX; i++) {
        if (g.own[i] != 0 && !port_snd_voice_live(g.own[i])) {
            g.own[i] = 0; /* it ended: the handle may go to a sound of the game next */
        }
    }
    r = port_snd_menu_check(0, slot, g.own, OWN_MAX);
    if (r != 0) {
        return r;
    }
    snd_play(id);
    g.own[g.own_next] = port_snd_menu_started(0, slot);
    g.own_next = (g.own_next + 1) % OWN_MAX;
    return 0;
}

void port_menu_sound_tick(void)
{
    const uint64_t now = g_clock();
    const PortMenuSound kind = g.kind;
    const int focus = kind == PORT_MENU_SOUND_MOVE || kind == PORT_MENU_SOUND_CHANGE;
    int r;

    if (!g.pending) {
        return;
    }
    g.pending = 0;
    if (now - g.at > 150 * MS || port_settings_get_int("audio.menu_sounds") == 0 || port_audio_master_gain() <= 0.0f ||
        port_audio_sfx_gain() <= 0.0f) {
        g.dropped++;
        if (g.trace) {
            printf("[menu] sound 0x%04X (%s) dropped: %s\n", (unsigned)k_ids[kind], k_names[kind],
                   now - g.at > 150 * MS ? "it waited too long" : "the menu sounds or the volume are off");
        }
        return;
    }
    if ((focus && now - g.last_focus_ns < 80 * MS) || now - g.last_ns[kind] < 60 * MS) {
        g.dropped++; /* paced: a held key's repeats tick at most every 80 ms */
        if (g.trace) {
            printf("[menu] sound 0x%04X (%s) dropped: paced\n", (unsigned)k_ids[kind], k_names[kind]);
        }
        return;
    }
    r = g_play != NULL ? g_play(k_ids[kind]) : play_real(k_ids[kind]);
    if (r != 0) {
        g.refused++;
        if (g.trace) {
            printf("[menu] sound 0x%04X (%s) not played: %s\n", (unsigned)k_ids[kind], k_names[kind],
                   r < 0   ? "the common bank is not loaded"
                   : r == 1 ? "no such sound"
                   : r == 2 ? "a sound of the game of the same class plays"
                   : r == 3 ? "the voices are all in use"
                            : "it would take the voice of a sound of the game");
        }
        return;
    }
    g.played++;
    g.last_ns[kind] = now;
    if (focus) {
        g.last_focus_ns = now;
    }
    if (g.trace) {
        printf("[menu] sound 0x%04X (%s)\n", (unsigned)k_ids[kind], k_names[kind]);
    }
}

/* ---- self test ---------------------------------------------------------------------------------------------------------------- */

static uint64_t g_test_now;
static int g_test_ids[16];
static int g_test_n;

static uint64_t test_clock(void)
{
    return g_test_now;
}

static int test_play(int id)
{
    if (g_test_n < 16) {
        g_test_ids[g_test_n++] = id;
    }
    return 0;
}

static int g_fail;

static void check(int ok, const char* what)
{
    printf("[selftest] %s: %s\n", ok ? "PASS" : "FAIL", what);
    g_fail += ok ? 0 : 1;
}

int port_menu_sound_selftest(void)
{
    const int was_on = port_settings_get_int("audio.menu_sounds");
    int i;

    g_fail = 0;
    port_settings_set_int("audio.menu_sounds", 1);
    g_clock = test_clock;
    g_play = test_play;
    memset(&g.last_ns, 0, sizeof(g.last_ns));
    g.last_focus_ns = 0;
    g.pending = 0;
    g_test_now = 1000 * MS;
    g_test_n = 0;

    /* one tick, three requests: only the most important plays */
    port_menu_sound(PORT_MENU_SOUND_MOVE);
    port_menu_sound(PORT_MENU_SOUND_BACK);
    port_menu_sound(PORT_MENU_SOUND_DECIDE);
    port_menu_sound_tick();
    check(g_test_n == 1 && g_test_ids[0] == 0x9001, "menu sounds: one sound per tick, the most important request (back over decide and move)");

    /* a held direction repeating every 33 ms (each tick): the focus sound at most every 80 ms */
    g_test_n = 0;
    for (i = 0; i < 12; i++) {
        g_test_now += 33 * MS;
        port_menu_sound(PORT_MENU_SOUND_MOVE);
        port_menu_sound_tick();
    }
    check(g_test_n == 4, "menu sounds: 12 moves in 400 ms make 4 sounds (paced at 80 ms)");

    /* a request that waited past 150 ms (the lockstep wait, a stalled tick) is dropped */
    g_test_n = 0;
    g_test_now += 500 * MS;
    port_menu_sound(PORT_MENU_SOUND_DECIDE);
    g_test_now += 200 * MS;
    port_menu_sound_tick();
    check(g_test_n == 0, "menu sounds: a request older than 150 ms is dropped");

    /* the setting off: nothing */
    port_settings_set_int("audio.menu_sounds", 0);
    g_test_now += 500 * MS;
    port_menu_sound(PORT_MENU_SOUND_OPEN);
    port_menu_sound_tick();
    check(g_test_n == 0, "menu sounds: none with the setting off");
    port_settings_set_int("audio.menu_sounds", 1);

    g_clock = port_clock_ns;
    g_play = NULL;
    g.pending = 0;
    memset(&g.last_ns, 0, sizeof(g.last_ns));
    g.last_focus_ns = 0;
    port_settings_set_int("audio.menu_sounds", was_on);
    return g_fail;
}

/* The self test of the real path (port_selftest_snd.cpp): a request played now, the AX handle of the voice it got (0 if none). */
unsigned int port_menu_sound_test_play_now(PortMenuSound kind)
{
    const int was_on = port_settings_get_int("audio.menu_sounds");
    const unsigned played = g.played;

    port_settings_set_int("audio.menu_sounds", 1);
    memset(&g.last_ns, 0, sizeof(g.last_ns));
    g.last_focus_ns = 0;
    port_menu_sound(kind);
    port_menu_sound_tick();
    port_settings_set_int("audio.menu_sounds", was_on);
    return g.played != played ? g.own[(g.own_next + OWN_MAX - 1) % OWN_MAX] : 0;
}
