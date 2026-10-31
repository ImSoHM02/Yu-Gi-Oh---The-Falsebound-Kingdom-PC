/*
 * Self test of the card menu jumps (port_cardjump.c; port/docs/input.md, "Card menu jumps"): the bounds of every jump on the retail
 * grid (177 entries, last first row 0x37) and on one of 9,986, the number prompt through real key events (typing, Backspace, Esc,
 * Enter, the pause, a key bound to a game input, another screen, the setting off, a page still sliding in), the search in each kind
 * of sort key (ascending, descending, the list place of the icon keys, the game's own book-order sort), and the gamepad combinations.
 * The card menu, GameData and the scene are saved and restored.
 */
#include <stdio.h>
#include <string.h>

#include <SDL3/SDL_events.h>
#include <aurora/aurora.h>
#include <aurora/event.h>

#include <dolphin/types.h>
#include <game/battle_types.h>
#include <game/card_data.h>
#include <game/game.h>
#include <game/marshal.h>
#include <game/save.h>
#include <game/card_menu.h>

#include "port_cardjump.h"
#include "port_settings.h"

static int failures;

static void check(int ok, const char* what)
{
    printf("[selftest] %s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) {
        failures++;
    }
}

static void key(SDL_Scancode sc)
{
    AuroraEvent ev;

    memset(&ev, 0, sizeof(ev));
    ev.type = AURORA_SDL_EVENT;
    ev.sdl.type = SDL_EVENT_KEY_DOWN;
    ev.sdl.key.scancode = sc;
    ev.sdl.key.down = true;
    port_cardjump_handle_event(&ev);
}

static int cell(void)
{
    const CardMenu* m = &g_cmenu;

    return (int)m->grid_col + ((int)m->grid_top + (int)m->grid_row) * 3;
}

static void at(int top, int row, int col)
{
    g_cmenu.grid_top = (u16)top;
    g_cmenu.grid_row = (u8)row;
    g_cmenu.grid_col = (u8)col;
}

static void grid(int count)
{
    CardMenu* m = &g_cmenu;
    int i;

    m->list_count = (u16)count;
    for (i = 0; i < CARD_LIST_ROOM; i++) {
        m->list[i] = i < count ? (MonId)(i % ROSTER_COUNT) : MONSTER_NONE;
    }
    at(0, 0, 0);
}

static void seen(int id, int on)
{
    g_game.player.roster[id].seen = on ? 1 : 0;
}

int port_selftest_cardjump(void)
{
    static CardMenu saved_card; /* 1.7 MB: not on the stack */
    static GameData saved_game;
    const s8 saved_scene = g_sys.cur_scene;
    const int saved_setting = port_settings_get_int("input.card_jumps");
    char saved_key_a[64];
    CardMenu* m = &g_cmenu;
    PortCardJumpOverlay o;
    int prompt, value, i;

    failures = 0;
    snprintf(saved_key_a, sizeof(saved_key_a), "%s", port_settings_get_string("input.key.a"));
    saved_card = *m;
    saved_game = g_game;
    port_settings_set_int("input.card_jumps", 1);
    port_settings_set_string("input.key.a", "Space");
    port_cardjump_test_reset();
    g_sys.cur_scene = SCENE_CARD_MENU_B;
    memset(m, 0, sizeof(*m));
    m->mode[0] = 4;
    m->page_fade = 0x80;
    m->side = 0;

    /* ---- the retail grid: 177 entries, 59 rows, the last first row 0x37 ---- */
    grid(ROSTER_COUNT);
    check(card_grid_last() == 0x37, "card jumps: the retail grid's last first row is 0x37");
    at(20, 2, 1);
    port_cardjump_test_ends(1);
    check(m->grid_top == 0x37 && m->grid_row == 3 && m->grid_col == 2 && cell() == ROSTER_COUNT - 1,
          "card jumps, retail: End puts the cursor on the last entry (first row 0x37, row 3, column 2)");
    port_cardjump_test_ends(0);
    check(m->grid_top == 0 && m->grid_row == 0 && m->grid_col == 0, "card jumps, retail: Home on the first (0, 0, 0)");
    at(0, 1, 2);
    port_cardjump_test_page(1);
    check(m->grid_top == 4 && m->grid_row == 1 && m->grid_col == 2, "card jumps, retail: Page Down scrolls a screen (4 rows) and keeps the cursor's place on it");
    port_cardjump_test_page(-1);
    port_cardjump_test_page(-1);
    check(m->grid_top == 0 && m->grid_row == 0 && m->grid_col == 2, "card jumps, retail: Page Up at the first screen takes the cursor to the top row");
    at(0x35, 1, 0);
    port_cardjump_test_page(1);
    check(m->grid_top == 0x37 && m->grid_row == 1, "card jumps, retail: Page Down stops at the last first row (0x37)");
    port_cardjump_test_page(1);
    check(m->grid_top == 0x37 && m->grid_row == 3, "card jumps, retail: and then takes the cursor to the bottom row");
    at(10, 0, 0);
    port_cardjump_test_pad(0x10, 0, 0x20000, 0, -100, 6); /* the game paged 6 -> 10 with Z held */
    check(m->grid_top == 46, "card jumps, retail: Z with the stick down pages 40 rows (the game's 4 and 36 more)");
    at(0x37, 0, 0);
    port_cardjump_test_pad(0x10, 0, 0x20000, 0, -100, 0x37); /* at the end the game did not move */
    check(m->grid_top == 0x37, "card jumps, retail: and nothing past the last first row");
    at(50, 0, 0);
    port_cardjump_test_pad(0x10, 0, 0x20000, 0, -100, 46);
    check(m->grid_top == 0x37, "card jumps, retail: a fast page near the end stops at the last first row");

    /* ---- 9,986 entries (the cap mod in the challenge): 3,329 rows, the last first row 3,325 ---- */
    grid(9986);
    check(card_grid_last() == 3325, "card jumps: a grid of 9,986 entries has the last first row 3,325");
    port_cardjump_test_ends(1);
    check(m->grid_top == 3325 && m->grid_row == 3 && m->grid_col == 1 && cell() == 9985,
          "card jumps, 9,986: End on the last entry (row 3,328, column 1: first row 3,325, row 3)");
    port_cardjump_test_page(1);
    check(m->grid_top == 3325 && m->grid_row == 3 && cell() == 9985, "card jumps, 9,986: Page Down at the end leaves the cursor on the last row");
    port_cardjump_test_page(-1);
    check(m->grid_top == 3321 && m->grid_row == 3, "card jumps, 9,986: Page Up a screen (first row 3,321)");
    port_cardjump_test_ends(0);
    check(m->grid_top == 0 && cell() == 0, "card jumps, 9,986: Home back to the first entry");
    at(1000, 2, 0);
    port_cardjump_test_pad(0x10, 0, 0x10000, 0, 100, 1004); /* the game paged up 1004 -> 1000 */
    check(m->grid_top == 964 && m->grid_row == 2, "card jumps, 9,986: Z with the stick up pages 40 rows up, the cursor's row kept");
    at(1000, 2, 0);
    port_cardjump_test_pad(0, 0, 0x10000, 0, 100, 1004);
    check(m->grid_top == 1000, "card jumps, 9,986: without Z the game's own page alone (4 rows)");
    at(1000, 2, 0);
    port_cardjump_test_pad(0x10, 0, 0x10000, 0, 100, 1000);
    check(m->grid_top == 1000, "card jumps, 9,986: Z held with no page made by the game adds nothing");
    port_cardjump_test_pad(0x10, 0x80000, 0x80000, 100, 10, 1000);
    check(cell() == 9985, "card jumps, 9,986: Z with the stick right goes to the last entry");
    port_cardjump_test_pad(0x10, 0x40000, 0x40000, -100, 10, (int)m->grid_top);
    check(cell() == 0 && m->grid_top == 0, "card jumps, 9,986: Z with the stick left to the first");
    at(500, 1, 1);
    port_cardjump_test_pad(0x10, 0x80000 | 0x20000, 0x80000, 60, -100, 500);
    check(m->grid_top == 500 && cell() == 1504, "card jumps, 9,986: a mostly vertical push does not count as sideways");
    port_cardjump_test_pad(0, 0x80000, 0x80000, 100, 0, 500);
    check(cell() == 1504, "card jumps, 9,986: the stick sideways without Z does nothing (the game's own grid ignores it)");
    port_cardjump_overlay(&o);
    check(o.indicator && o.count == 9986 && o.entry == 1505, "card jumps, 9,986: the position line says entry 1,505 of 9,986");
    grid(ROSTER_COUNT);
    port_cardjump_overlay(&o);
    check(!o.indicator && !o.prompt, "card jumps, retail: no position line (the picture stays the game's own)");

    /* ---- the number: each kind of sort key ---- */
    grid(ROSTER_COUNT);
    for (i = 0; i < ROSTER_COUNT; i++) {
        seen(i, i < 9);
        m->stats[i].level = (u8)(i * 2);
        m->stats[i].hp_max = (u16)(1000 - i * 100);
    }
    m->sort_key[0] = 3; /* level, lowest first; not seen last */
    check(port_cardjump_find(5) == 3, "card jumps, number: level 5 finds the first level at or above it (entry 3, level 6)");
    check(port_cardjump_find(0) == 0, "card jumps, number: level 0 the first entry");
    check(port_cardjump_find(100) == 8, "card jumps, number: past every level the last entry that shows one (8)");
    m->sort_key[0] = 4; /* HP, highest first */
    check(port_cardjump_find(450) == 6, "card jumps, number: HP 450 in the highest-first order finds the first at or below it (entry 6, HP 400)");
    check(port_cardjump_find(5000) == 0, "card jumps, number: HP above every value the first entry");
    check(port_cardjump_find(0) == 8, "card jumps, number: HP 0 the last entry that shows HP");
    m->sort_key[0] = 2; /* class: an icon, the number is the place in the list */
    check(port_cardjump_find(52) == 51 && port_cardjump_find(0) == 0 && port_cardjump_find(99999) == ROSTER_COUNT - 1,
          "card jumps, number: under an icon key the number is the entry's place (52 -> 51, 0 -> 0, past the end -> the last)");
    m->sort_key[0] = 3;
    for (i = 0; i < 9; i++) {
        seen(i, 0);
    }
    at(5, 1, 1);
    check(port_cardjump_find(5) == -1 && port_cardjump_test_goto(5) == -1 && m->grid_top == 5 && cell() == 19,
          "card jumps, number: with nothing seen a level number finds nothing and the cursor stays");
    {
        const MonsterDef* d0 = monster_def_get(0);

        if (d0 != NULL) {
            int idx, ok;

            m->sort_key[0] = 0;
            m->sort_key[1] = 4;
            m->sort_key[2] = 0;
            cmenu_sort_list(); /* the game's own sort */
            idx = port_cardjump_find(60);
            ok = idx >= 0 && monster_def_get(m->list[idx])->book_order >= 60 &&
                 (idx == 0 || monster_def_get(m->list[idx - 1])->book_order < 60);
            check(ok, "card jumps, number: in the game's book-order sort, 60 finds the first number at or above 60");
            at(0, 0, 0);
            port_cardjump_test_goto(60);
            check(cell() == idx && m->grid_row == 0, "card jumps, number: and the cursor lands on it, its row at the top of the grid");
            {
                const int t = idx / 3 > 0 ? idx / 3 - 1 : 0;

                at(t, 1, 0);
                port_cardjump_test_goto(60);
                ok = cell() == idx && m->grid_top == t;
            }
            check(ok, "card jumps, number: an entry already on the screen is reached without scrolling");
        } else {
            check(1, "card jumps, number: (no monster table loaded: the book-order check skipped)");
        }
    }

    /* ---- the prompt through key events ---- */
    grid(ROSTER_COUNT);
    for (i = 0; i < 9; i++) {
        seen(i, 1);
    }
    m->sort_key[0] = 3;
    port_cardjump_test_set_clock(1000000000ull);
    key(SDL_SCANCODE_5);
    key(SDL_SCANCODE_2);
    port_cardjump_state(&prompt, &value);
    port_cardjump_overlay(&o);
    check(prompt == 1 && value == 52 && o.prompt && strcmp(o.text, "Go to Level: 52_") == 0, "card jumps, prompt: typing 5 2 shows \"Go to Level: 52_\"");
    key(SDL_SCANCODE_BACKSPACE);
    port_cardjump_state(&prompt, &value);
    check(prompt == 1 && value == 5, "card jumps, prompt: Backspace takes the last digit away");
    key(SDL_SCANCODE_ESCAPE);
    port_cardjump_state(&prompt, &value);
    port_cardjump_before_update(1);
    check(prompt == 0 && cell() == 0, "card jumps, prompt: Esc closes it without a jump");
    key(SDL_SCANCODE_KP_7);
    key(SDL_SCANCODE_RETURN);
    port_cardjump_before_update(2);
    check(cell() == 4 && m->grid_top == 0 && m->grid_row == 1 && m->grid_col == 1, "card jumps, prompt: keypad 7 and Enter go to level 7 (entry 4, level 8)");
    key(SDL_SCANCODE_1);
    key(SDL_SCANCODE_2);
    port_cardjump_test_set_clock(1000000000ull + 1000000000ull);
    port_cardjump_before_update(3);
    port_cardjump_state(&prompt, &value);
    check(prompt == 1 && cell() == 4, "card jumps, prompt: 1 s after the last digit it is still open");
    port_cardjump_test_set_clock(1000000000ull + 1600000000ull);
    port_cardjump_before_update(4);
    port_cardjump_state(&prompt, &value);
    check(prompt == 0 && cell() == 6, "card jumps, prompt: a pause of 1.5 s confirms it (level 12: entry 6)");
    port_settings_set_string("input.key.a", "8");
    key(SDL_SCANCODE_8);
    port_cardjump_state(&prompt, &value);
    check(prompt == 0, "card jumps, prompt: a digit bound to a game input (A on 8) keeps its job");
    port_settings_set_string("input.key.a", "Space");
    key(SDL_SCANCODE_END);
    m->page_fade = 0x40;
    port_cardjump_before_update(5);
    check(cell() == 6, "card jumps: a key waits while the page slides in");
    m->page_fade = 0x80;
    port_cardjump_before_update(6);
    check(cell() == ROSTER_COUNT - 1, "card jumps: and is applied once the grid takes input (End)");
    key(SDL_SCANCODE_HOME);
    key(SDL_SCANCODE_PAGEDOWN);
    key(SDL_SCANCODE_PAGEDOWN);
    port_cardjump_before_update(7);
    check(m->grid_top == 8 && cell() == 24, "card jumps: keys between two ticks are applied in order (Home, Page Down twice)");
    m->mode[0] = 3;
    key(SDL_SCANCODE_END);
    key(SDL_SCANCODE_3);
    m->mode[0] = 4;
    port_cardjump_state(&prompt, &value);
    port_cardjump_before_update(8);
    check(prompt == 0 && m->grid_top == 8, "card jumps: keys in another mode of the menu (the formation) do nothing");
    key(SDL_SCANCODE_END);
    key(SDL_SCANCODE_4);
    m->mode[0] = 5;
    port_cardjump_before_update(9);
    m->mode[0] = 4;
    port_cardjump_state(&prompt, &value);
    port_cardjump_before_update(10);
    check(prompt == 0 && m->grid_top == 8, "card jumps: leaving the grid drops the waiting keys and the prompt");
    port_settings_set_int("input.card_jumps", 0);
    key(SDL_SCANCODE_END);
    key(SDL_SCANCODE_4);
    port_cardjump_state(&prompt, &value);
    port_cardjump_before_update(11);
    check(prompt == 0 && m->grid_top == 8, "card jumps: with the setting off the keys do nothing");
    port_settings_set_int("input.card_jumps", 1);
    g_sys.cur_scene = 6;
    key(SDL_SCANCODE_END);
    g_sys.cur_scene = SCENE_CARD_MENU_B;
    port_cardjump_before_update(12);
    check(m->grid_top == 8, "card jumps: outside the card menu the keys do nothing");

    port_cardjump_test_set_clock(0);
    port_cardjump_test_reset();
    *m = saved_card;
    g_game = saved_game;
    g_sys.cur_scene = saved_scene;
    port_settings_set_int("input.card_jumps", saved_setting);
    port_settings_set_string("input.key.a", saved_key_a);
    return failures;
}
