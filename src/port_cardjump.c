/*
 * Card menu jumps (port_cardjump.h; docs/input.md, "Card menu jumps").
 *
 * The monster grid (card menu mode 4, card_menu.c cmenu_update) lists CardMenu.list[0 .. list_count) three to a row, four rows
 * visible from CardMenu.grid_top (0 .. card_grid_last()); the cursor is grid_col 0..2, grid_row 0..3. The game's own D-pad reaches
 * every cell of those rows (also the empty cells after the last entry) and its main stick pages grid_top by 4 (sound 0x9004); a
 * D-pad step plays 0x9006. This layer writes the same three fields within the same bounds and plays the same sounds, so it never puts
 * the cursor where the game's own input could not; whether the entry may be picked stays the game's decision (cmenu_build_text_page).
 *
 * Keys arrive as events between ticks and wait in a small queue; they are applied before the scene's update when the game itself
 * would take input in the grid (page fully in, the selection box at rest) and dropped when the menu is not on the grid. The gamepad
 * combinations are read after the update from the same pad the game just used: Z held with a stick page the game made goes 9 times as
 * far again (40 rows), Z with the stick sideways (which the grid does not use) goes to the first or last entry.
 */
#include "port_cardjump.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_scancode.h>
#include <aurora/event.h>

#include <dolphin/types.h>
#include <game/battle_types.h>
#include <game/card_data.h>
#include <game/game.h>
#include <game/marshal.h>
#include <game/pad.h>
#include <game/sound_if.h>
#include <game/ui.h>
#include <game/card_menu.h>

#include "port_input.h"
#include "port_menu.h"
#include "port_net.h"
#include "port_settings.h"
#include "port_vs_online.h"
#include "port_vs_replay.h"
#include "port_time.h"

#define SND_PAGE 0x9004   /* the grid's page step (the main stick) */
#define SND_CURSOR 0x9006 /* a D-pad step */
#define SND_REFUSE 0x900A /* a row that is not enabled */

#define PAD_Z 0x0010
#define STICK_UP 0x10000
#define STICK_DOWN 0x20000
#define STICK_LEFT 0x40000
#define STICK_RIGHT 0x80000

#define SCREEN_ROWS CARD_MENU_ROWS /* 4 rows visible */
#define FAST_ROWS 40               /* Z + stick: the game's 4 and 36 more */
#define CONFIRM_PAUSE_NS 1500000000ull
#define MAX_DIGITS 6
#define QUEUE 32

enum { ACT_PAGE, ACT_ENDS, ACT_GOTO };

typedef struct Action {
    int kind;
    int arg;
} Action;

static struct {
    int open;           /* the number prompt is up */
    int value, ndigits; /* what was typed */
    uint64_t last_ns;   /* the last digit or Backspace */
    Action queue[QUEUE];
    int queued;
    int pre_ok;         /* before_update: the grid took input this tick */
    int pre_top;        /* ... and grid_top before the update */
    uint64_t test_clock;
} g;

static const PortSettingDef k_settings[] = {
    { "input.card_jumps", PORT_SETTING_BOOL, "Controls", "Card menu jumps", 1, 0, NULL, 0, 0, 0, 0, NULL,
      "the monster grid of Team Make Up and the challenge: Page Up / Page Down a screen, Home / End the first and last entry, typing a "
      "number goes to it (in the active sort), Z with the main stick pages ten times as far (up, down) or goes to the first or last "
      "entry (left, right)" },
};

void port_cardjump_define_settings(void)
{
    port_settings_define(&k_settings[0]);
}

static int enabled(void)
{
    /* never on a screen that runs in lockstep, nor in an online versus session (the keys move the grid without the pad, so the other PC
     * would not see them: docs/multiplayer-plan.md section 4) */
    return port_settings_get_int("input.card_jumps") != 0 && !port_net_lockstep_active() && !port_vso_active() && !port_vs_replay_active();
}

static uint64_t now_ns(void)
{
    return g.test_clock != 0 ? g.test_clock : port_clock_ns();
}

/* ---- the grid --------------------------------------------------------------------------------------------------------------- */

static int list_count(void)
{
    return (int)g_cmenu.list_count;
}

static int grid_rows(void)
{
    return (list_count() + 2) / 3;
}

/* The menu is on the monster grid. */
static int on_grid(void)
{
    const CardMenu* m = &g_cmenu;

    if (g_sys.cur_scene != SCENE_CARD_MENU_A && g_sys.cur_scene != SCENE_CARD_MENU_B) {
        return 0;
    }
    if (m->rank_mode && m->setup_pending) {
        return 0; /* entered for the ranking only: no state */
    }
    return m->mode[0] == 4 && list_count() > 0;
}

/* The game reads the grid's input this tick (cmenu_update: page in, the selection box at rest). */
static int grid_takes_input(void)
{
    return on_grid() && g_cmenu.page_fade >= 0x80 && ui_box_moving(-1) == 0;
}

static int clampi(int v, int lo, int hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

/* Sets the three fields and plays the game's sound for what changed: the page sound when the grid scrolled, the D-pad's when only
 * the cursor moved. */
static void set_cursor(int top, int row, int col)
{
    CardMenu* m = &g_cmenu;
    int scrolled, moved;

    top = clampi(top, 0, card_grid_last());
    row = clampi(row, 0, SCREEN_ROWS - 1);
    col = clampi(col, 0, 2);
    scrolled = top != (int)m->grid_top;
    moved = row != (int)m->grid_row || col != (int)m->grid_col;
    m->grid_top = (u16)top;
    m->grid_row = (u8)row;
    m->grid_col = (u8)col;
    if (scrolled) {
        snd_play(SND_PAGE);
    } else if (moved) {
        snd_play(SND_CURSOR);
    }
}

/* The cursor onto list entry idx: the grid scrolls only when the entry's row is not on the screen, then so that the row is the top
 * one (or as far as the last first row allows). */
static void jump_to_index(int idx)
{
    const CardMenu* m = &g_cmenu;
    const int row = idx / 3;
    int top = (int)m->grid_top;

    if (row < top || row >= top + SCREEN_ROWS) {
        top = row < card_grid_last() ? row : card_grid_last();
    }
    set_cursor(top, row - top, idx % 3);
}

/* A screen up (-1) or down (+1); at the first or last screen the cursor goes to the top or bottom row instead. */
static void page(int dir)
{
    const CardMenu* m = &g_cmenu;
    const int last = card_grid_last();
    const int top = clampi((int)m->grid_top + dir * SCREEN_ROWS, 0, last);
    int row = (int)m->grid_row;

    if (top == (int)m->grid_top) {
        const int visible = grid_rows() - top < SCREEN_ROWS ? grid_rows() - top : SCREEN_ROWS;

        row = dir < 0 ? 0 : (visible > 0 ? visible - 1 : 0);
    }
    set_cursor(top, row, (int)m->grid_col);
}

static void ends(int end)
{
    jump_to_index(end ? list_count() - 1 : 0);
}

/* ---- the number: the active sort key ------------------------------------------------------------------------------------------ */

/* How the sort key orders (the comparators of card_menu.c): ascending keys find the first value at or above the number, descending
 * ones (HP, ATK, DEF, energy: highest first) the first at or below it, so the jump lands where the number sits in the list. The two
 * keys the grid shows as icons (class, affinity) have no number: the number is the entry's place in the list (1 = the first). */
enum { KEY_ASC, KEY_DESC, KEY_PLACE };

static int key_kind(int key)
{
    switch (key) {
    case 0: case 1: case 3: return KEY_ASC;
    case 4: case 5: case 6: case 7: return KEY_DESC;
    default: return KEY_PLACE;
    }
}

static const char* key_name(int key)
{
    static const char* const names[9] = { "No.", "Name No.", "entry", "Level", "HP", "ATK", "DEF", "Energy", "entry" };

    return key >= 0 && key < 9 ? names[key] : "entry";
}

/* The value an entry has under the key, as its comparator reads it; 0 when it has none (the comparators' sentinel: not seen). */
static int entry_value(int key, int id, int* value)
{
    CardMenu* m = &g_cmenu;
    const MonsterDef* def;

    if (id == MONSTER_NONE) {
        return 0;
    }
    switch (key) {
    case 0:
        def = monster_def_get(id);
        if (def == NULL) {
            return 0;
        }
        *value = def->book_order;
        return 1;
    case 1:
        def = monster_def_get(id);
        if (def == NULL || monster_is_seen(m->side, id) == 0) {
            return 0;
        }
        *value = def->alpha_order;
        return 1;
    default:
        break;
    }
    if (monster_is_seen(m->side, id) == 0) {
        return 0;
    }
    switch (key) {
    case 3: *value = m->stats[id].level; return 1;
    case 4: *value = m->stats[id].hp_max; return 1;
    case 5: *value = m->stats[id].atk; return 1;
    case 6: *value = m->stats[id].def; return 1;
    case 7: *value = m->stats[id].energy_max; return 1;
    default: return 0;
    }
}

int port_cardjump_find(int value)
{
    const CardMenu* m = &g_cmenu;
    const int key = m->sort_key[0];
    const int kind = key_kind(key);
    const int n = list_count();
    int last_valued = -1;
    int i;

    if (n <= 0) {
        return -1;
    }
    if (kind == KEY_PLACE) {
        return clampi(value - 1, 0, n - 1);
    }
    for (i = 0; i < n; i++) {
        int v;

        if (!entry_value(key, (int)m->list[i], &v)) {
            continue;
        }
        if (kind == KEY_ASC ? v >= value : v <= value) {
            return i;
        }
        last_valued = i;
    }
    return last_valued; /* past every value: the last entry that has one */
}

static int goto_value(int value)
{
    const int idx = port_cardjump_find(value);

    if (idx < 0) {
        snd_play(SND_REFUSE);
        return -1;
    }
    jump_to_index(idx);
    return idx;
}

/* ---- keys ------------------------------------------------------------------------------------------------------------------ */

static int scancode_of(const char* name)
{
    return name != NULL && name[0] != '\0' ? (int)SDL_GetScancodeFromName(name) : 0;
}

/* The key already has a job: a game input, the menu key, the fast-forward key or the flight recorder's key. */
static int key_taken(int sc)
{
    static const char* const others[] = { "menu.toggle_key", "ff.key", "dev.flight_key" };
    int i;

    for (i = 0; i < PORT_INPUT_SLOT_COUNT; i++) {
        const PortInputSlot* s = port_input_slot(i);

        if (s != NULL && scancode_of(port_settings_get_string(s->key_setting)) == sc) {
            return 1;
        }
    }
    for (i = 0; i < (int)(sizeof(others) / sizeof(others[0])); i++) {
        if (scancode_of(port_settings_get_string(others[i])) == sc) {
            return 1;
        }
    }
    return 0;
}

static void push(int kind, int arg)
{
    if (g.queued < QUEUE) {
        g.queue[g.queued].kind = kind;
        g.queue[g.queued].arg = arg;
        g.queued++;
    }
}

static void close_prompt(void)
{
    g.open = 0;
    g.value = 0;
    g.ndigits = 0;
}

static void confirm_prompt(void)
{
    if (g.open && g.ndigits > 0) {
        push(ACT_GOTO, g.value);
    }
    close_prompt();
}

static int digit_of(int sc)
{
    if (sc >= SDL_SCANCODE_1 && sc <= SDL_SCANCODE_9) {
        return sc - SDL_SCANCODE_1 + 1;
    }
    if (sc == SDL_SCANCODE_0) {
        return 0;
    }
    if (sc >= SDL_SCANCODE_KP_1 && sc <= SDL_SCANCODE_KP_9) {
        return sc - SDL_SCANCODE_KP_1 + 1;
    }
    if (sc == SDL_SCANCODE_KP_0) {
        return 0;
    }
    return -1;
}

static void key_down(int sc, int repeat, SDL_Keymod mod)
{
    const int d = digit_of(sc);

    if (mod & (SDL_KMOD_ALT | SDL_KMOD_CTRL | SDL_KMOD_GUI)) {
        return; /* Alt+Enter is fullscreen; leave combinations alone */
    }
    if (g.open) {
        /* the prompt's own keys, whatever else they are bound to (Enter is START, which the grid does not use) */
        if (sc == SDL_SCANCODE_RETURN || sc == SDL_SCANCODE_KP_ENTER) {
            if (!repeat) {
                confirm_prompt();
            }
            return;
        }
        if (sc == SDL_SCANCODE_ESCAPE) {
            close_prompt();
            return;
        }
        if (sc == SDL_SCANCODE_BACKSPACE) {
            if (g.ndigits > 0) {
                g.value /= 10;
                g.ndigits--;
            }
            g.last_ns = now_ns();
            return;
        }
    }
    if (key_taken(sc)) {
        return;
    }
    if (d >= 0) {
        if (repeat) {
            return;
        }
        if (!g.open) {
            g.open = 1;
            g.value = 0;
            g.ndigits = 0;
        }
        if (g.ndigits < MAX_DIGITS) {
            g.value = g.value * 10 + d;
            g.ndigits++;
        }
        g.last_ns = now_ns();
        return;
    }
    switch (sc) {
    case SDL_SCANCODE_PAGEUP:
        push(ACT_PAGE, -1);
        break;
    case SDL_SCANCODE_PAGEDOWN:
        push(ACT_PAGE, 1);
        break;
    case SDL_SCANCODE_HOME:
        if (!repeat) {
            push(ACT_ENDS, 0);
        }
        break;
    case SDL_SCANCODE_END:
        if (!repeat) {
            push(ACT_ENDS, 1);
        }
        break;
    default:
        break;
    }
}

void port_cardjump_handle_event(const struct AuroraEvent* event)
{
    if (event->type != AURORA_SDL_EVENT || event->sdl.type != SDL_EVENT_KEY_DOWN) {
        return;
    }
    if (!enabled() || !on_grid() || port_menu_is_open() || port_menu_capturing() || port_menu_text_input_wanted()) {
        return; /* the menu, a rebind and a text field own the keyboard */
    }
    key_down((int)event->sdl.key.scancode, event->sdl.key.repeat ? 1 : 0, event->sdl.key.mod);
}

/* ---- ticks ----------------------------------------------------------------------------------------------------------------- */

static void apply(const Action* a)
{
    switch (a->kind) {
    case ACT_PAGE: page(a->arg); break;
    case ACT_ENDS: ends(a->arg); break;
    default: goto_value(a->arg); break;
    }
}

void port_cardjump_before_update(int game_frame)
{
    int i;

    (void)game_frame;
    g.pre_ok = 0;
    if (!enabled() || !on_grid()) {
        g.queued = 0; /* keys meant for the grid do not wait for another screen */
        close_prompt();
        return;
    }
    if (port_menu_is_open()) {
        g.last_ns = now_ns(); /* the settings menu took the keyboard: the prompt waits (its pause starts again when it closes) */
        return;
    }
    if (g.open && now_ns() - g.last_ns >= CONFIRM_PAUSE_NS) {
        confirm_prompt(); /* a pause after the digits confirms them (none typed: closes) */
    }
    if (!grid_takes_input()) {
        return; /* the keys wait while the page slides in or the selection box travels */
    }
    for (i = 0; i < g.queued; i++) {
        apply(&g.queue[i]);
    }
    g.queued = 0;
    g.pre_ok = 1;
    g.pre_top = (int)g_cmenu.grid_top;
}

static void pad_step(uint32_t held, uint32_t trig, uint32_t rep, int sx, int sy, int old_top)
{
    CardMenu* m = &g_cmenu;
    const int top = (int)m->grid_top;

    if (!(held & PAD_Z)) {
        return;
    }
    if ((trig & (STICK_LEFT | STICK_RIGHT)) && abs(sx) > abs(sy)) {
        ends((trig & STICK_RIGHT) != 0); /* the grid does not use the stick sideways */
        return;
    }
    if ((rep & (STICK_UP | STICK_DOWN)) && top != old_top) {
        /* the game paged this tick (its 4 rows and its sound): 36 more the same way */
        const int dir = top < old_top ? -1 : 1;

        if (((rep & STICK_UP) != 0) == (dir < 0)) {
            m->grid_top = (u16)clampi(top + dir * (FAST_ROWS - SCREEN_ROWS), 0, card_grid_last());
        }
    }
}

void port_cardjump_after_update(void)
{
    if (!g.pre_ok) {
        return;
    }
    g.pre_ok = 0;
    if (!enabled() || !on_grid()) {
        return; /* the update left the grid (A picked, B went back) */
    }
    pad_step(game_pad_query(0, PAD_Q_HELD, (u32)-1), game_pad_query(0, PAD_Q_TRIGGER, (u32)-1), game_pad_query(0, PAD_Q_REPEAT, (u32)-1),
             game_pad_get_stick(0, 0), game_pad_get_stick(0, 1), g.pre_top);
}

/* ---- drawing and state ------------------------------------------------------------------------------------------------------ */

void port_cardjump_overlay(PortCardJumpOverlay* out)
{
    const CardMenu* m = &g_cmenu;

    memset(out, 0, sizeof(*out));
    if (!on_grid()) {
        return;
    }
    if (g.open && enabled()) {
        out->prompt = 1;
        if (g.ndigits > 0) {
            snprintf(out->text, sizeof(out->text), "Go to %s: %d_", key_name(m->sort_key[0]), g.value);
        } else {
            snprintf(out->text, sizeof(out->text), "Go to %s: _", key_name(m->sort_key[0]));
        }
    }
    if (list_count() > ROSTER_COUNT && m->page_fade >= 0x80) {
        const int idx = (int)m->grid_col + ((int)m->grid_top + (int)m->grid_row) * 3;

        out->indicator = 1;
        out->count = list_count();
        out->entry = clampi(idx, 0, list_count() - 1) + 1;
    }
}

void port_cardjump_state(int* prompt, int* value)
{
    *prompt = g.open;
    *value = g.open && g.ndigits > 0 ? g.value : -1;
}

/* ---- self test hooks -------------------------------------------------------------------------------------------------------- */

void port_cardjump_test_page(int screens)
{
    page(screens < 0 ? -1 : 1);
}

void port_cardjump_test_ends(int end)
{
    ends(end);
}

int port_cardjump_test_goto(int value)
{
    return goto_value(value);
}

void port_cardjump_test_pad(uint32_t held, uint32_t trig, uint32_t rep, int sx, int sy, int old_top)
{
    pad_step(held, trig, rep, sx, sy, old_top);
}

void port_cardjump_test_set_clock(uint64_t ns)
{
    g.test_clock = ns;
}

void port_cardjump_test_reset(void)
{
    memset(&g, 0, sizeof(g));
}
