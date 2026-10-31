/*
 * Card menu jumps (port/docs/input.md, "Card menu jumps"): fast ways through a long monster grid (card menu mode 4, Team Make Up and
 * the challenge), as a layer that sets the game's own grid state (CardMenu.grid_top, grid_row, grid_col) between ticks and plays the
 * game's own sounds. No pad input is faked and no decomp code changes.
 *
 *   keyboard   Page Up / Page Down    a screen of rows (4); at the first or last screen the cursor goes to the top or bottom row
 *              Home / End             the first / the last entry
 *              digits                 "Go to: 52_": the first entry whose value of the active sort key reaches the number (in the
 *                                     list's own order); Enter or 1.5 s without a key confirms, Backspace deletes, Esc cancels
 *   gamepad    Z + main stick up/down     the game's own page step, ten times as far (40 rows a repeat)
 *              Z + main stick left/right  the first / the last entry
 *
 * Setting input.card_jumps (on by default). Keys bound to a game input, the menu key, the fast-forward key or the flight recorder's
 * key keep their own job and do not jump.
 */
#ifndef PORT_CARDJUMP_H
#define PORT_CARDJUMP_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct AuroraEvent;

/* Registers input.card_jumps. */
void port_cardjump_define_settings(void);

/* For every event the pump returns (port_loop_pump_events): the keys. */
void port_cardjump_handle_event(const struct AuroraEvent* event);

/* Once per game tick right before scene_update (the pad of this tick is read): applies the keys waiting since the last tick. */
void port_cardjump_before_update(int game_frame);
/* Right after scene_update: the gamepad combinations (Z held), on top of what the game did with the same pad this tick. */
void port_cardjump_after_update(void);

/* What the settings menu's overlay draws over the grid (port_menu.cpp, draw_cardjump). */
typedef struct PortCardJumpOverlay {
    int prompt;         /* the number prompt is up */
    char text[48];      /* "Go to Level: 12_" */
    int indicator;      /* the position line under the scroll bar (a list longer than the retail one) */
    int entry, count;   /* 1-based entry under the cursor (clamped to the list) and the list's length */
} PortCardJumpOverlay;
void port_cardjump_overlay(PortCardJumpOverlay* out);

/* Autoplay's state line: prompt up (0/1) and the digits typed (-1 none). */
void port_cardjump_state(int* prompt, int* value);

/* ---- self test (port_selftest_cardjump.c) ---- */
/* The list index the number prompt jumps to for `value` under the current sort key, or -1 when no entry has a value. */
int port_cardjump_find(int value);
/* The actions on g_cmenu as the layer applies them (no gate check). */
void port_cardjump_test_page(int screens);
void port_cardjump_test_ends(int end);
int port_cardjump_test_goto(int value);
/* The gamepad step with a given pad (held, trigger and repeat bits, main stick x and y) and the first grid row before the game's update. */
void port_cardjump_test_pad(uint32_t held, uint32_t trig, uint32_t rep, int sx, int sy, int old_top);
/* The time base of the prompt's pause (0 = the real clock). */
void port_cardjump_test_set_clock(uint64_t now_ns);
void port_cardjump_test_reset(void);
int port_selftest_cardjump(void);

#ifdef __cplusplus
}
#endif

#endif
