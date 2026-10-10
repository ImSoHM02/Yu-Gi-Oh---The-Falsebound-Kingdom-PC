/*
 * The game side of the mouse: the map pointer and menu hover (port/docs/mouse.md). port_mouse.h is the device side.
 */
#ifndef PORT_MOUSE_GAME_H
#define PORT_MOUSE_GAME_H

#include <dolphin/types.h>

/* Called by fn_80016058 (src/game/unit_800060C8.c) under TARGET_PC; the decomp file declares them itself. */
extern f32 g_port_map_x_max, g_port_map_x_min, g_port_map_y_max, g_port_map_y_min;
void port_map_pointer_begin(void);
int port_map_mouse_pointer(f32* screen_x, f32* screen_y, f32* prev_x, f32* prev_y);

/* Once per game tick after the scripted input, before the game reads the pad: builds the tick's context from the game's state and
 * takes the mouse snapshot (port_mouse_begin_frame). */
void port_mouse_game_begin_tick(int game_frame);

/* Once per game tick between the pad read and the scene update: menus that follow the pointer get their selection set. */
void port_mouse_game_hover(int game_frame);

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

#endif
