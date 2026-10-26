/*
 * The game side of the mouse: the map pointer and menu hover (port/docs/mouse.md). port_mouse.h is the device side.
 */
#ifndef PORT_MOUSE_GAME_H
#define PORT_MOUSE_GAME_H

#include <dolphin/types.h>

/* Called by map_pointer_update (src/game/unit_800060C8.c) under TARGET_PC; the decomp file declares them itself. */
extern f32 g_port_map_x_max, g_port_map_x_min, g_port_map_y_max, g_port_map_y_min;
void port_map_pointer_begin(void);
int port_map_mouse_pointer(f32* screen_x, f32* screen_y, f32* prev_x, f32* prev_y);

/* Once per game tick after the scripted input, before the game reads the pad: builds the tick's context from the game's state and
 * takes the mouse snapshot (port_mouse_begin_frame). */
void port_mouse_game_begin_tick(int game_frame);

/* Once per game tick between the pad read and the scene update: menus that follow the pointer get their selection set. */
void port_mouse_game_hover(int game_frame);

/* ---- the menus' item layouts and button prompts (port_mouse_ui.c) ------------------------------------------------------------- */

/* What the pointer means this tick on a screen that has a layout (port_mouse_ui_resolve). */
typedef struct PortUiResult {
    int known;           /* the screen has a layout table: a click on no item and no prompt does nothing */
    int suppress;        /* the left click presses nothing */
    unsigned click_bits; /* the left click presses these buttons instead of A (a button prompt) */
    int prompt;          /* the pointer is on a button prompt */
    int hold;            /* the game is busy (a page is sliding, the cursor is moving): new presses wait */
    unsigned right_bits; /* the right click presses these buttons instead of B (the map's unit list is left with Z) */
} PortUiResult;

/* Called by the draw code under TARGET_PC (src/game/unit_800A9AB8.c ui_text_block_draw, src/game/effect.c battle_draw_hud); the decomp files declare them
   themselves. Row `slot` of page k of a dialog text block, laid out at (x, y) (screen units) w wide with this icon and alpha; the target marker
   of a battle monster at prim units (x, y). The mouse takes the ones noted while a frame is drawn at the next tick. */
struct TextBlock;
void port_text_prompt_note(const struct TextBlock* block, int page_k, int slot, int x, int y, int w, int style, int lit, int alpha);
void port_battle_marker_note(s32 side, s32 mon, s32 x, s32 y);

/* Once per tick, before port_mouse_game_begin_tick builds its context: takes the prompts of the frame that was just drawn. */
void port_mouse_ui_begin_tick(int game_frame);
/* The screen's layout under the pointer: selects the item under it (when the pointer moved or was clicked), scrolls with the wheel, and
 * says what a left click is. Zeroes `*r` when there is no layout. */
struct PortMouseView;
void port_mouse_ui_resolve(const struct PortMouseView* v, PortUiResult* r);

/* What the last drawn frame offered to click (for --autoplay's state line, the flows and the tests): the button prompts (icon style, the box in
 * screen units, alpha) and the battle's target markers (side, monster, centre in screen units). Each returns 0 past the last one. */
int port_mouse_ui_debug_prompt(int i, int* style, float* x, float* y, float* w, int* alpha, int* anchor);
int port_mouse_ui_debug_marker(int i, int* side, int* mon, float* cx, float* cy, int* anchor);

/* The visible row of the map's button panel (row 0..5): icon, box in screen units. 0 for an unused row. */
int port_mouse_ui_debug_map_panel(int row, int* icon, float* x, float* y, float* w, int* anchor, int* alpha);
/* The HUD anchor (0 centre, 1 left, 2 right) of the map's command window, garrison list and unit info window in the last frame drawn. */
void port_mouse_ui_debug_map_anchors(int* win, int* list, int* info, int* arrow_up, int* arrow_down, int* tile0);
/* The map's unit list (Z): the row spacing now (0 while it slides in, 48 open), the rows of the shown tab, and the anchors of the tabs, the first row and the
 * status window. */
void port_mouse_ui_debug_unit_list(int* sel_step, int* rows, int* tab_anchor, int* row_anchor, int* stat_anchor);

/* The HUD anchors of the battle's info window: its first tile, first row, and the two page arrows. */
void port_mouse_ui_debug_battle_info(int* tile, int* row, int* arrow_l, int* arrow_r);

/* The sideways shift of an anchored window in the view space (x -320/a..320/a): 0, or -/+ (320/a - 320) for the left/right edge. */
float port_ui_anchor_shift(int anchor /* PortAnchor */, float picture_share);

/* ---- for the self test --------------------------------------------------------------------------------------------------- */

typedef struct PortMapBox {
    float x_max; /* the box is symmetric in x */
    float y_max, y_min;
} PortMapBox;
void port_map_box_pad(float a, PortMapBox* b);
void port_map_box_mouse(float a, int edge_pan, float horizon, PortMapBox* b);
/* Forgets the ownership and names the horizon (view-space y) the box uses instead of asking the map camera (-1e9: the real one). */
void port_mouse_game_test_reset(float horizon);
void port_mouse_game_test_state(int* owns, float* horizon);
/* The rectangles of the card menu's layouts (kind: 0 marshal tile, 1 slot tile, 2 trait row, 3 skill slot, 4 skill list row, 5 grid cell, 6 the grid
 * header's L icon, 7 its R icon, 8 sort key icon, 9 and 10 the detail page arrows). */
int port_mouse_ui_test_card_rect(int kind, int index, float* x, float* y, float* w, float* h);

#endif
