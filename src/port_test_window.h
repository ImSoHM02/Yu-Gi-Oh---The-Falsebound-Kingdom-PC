/*
 * Test windows (docs/testing.md, "Minimized test windows"): the game and the toolkit start with their window minimized
 * (--minimized, PORT_WINDOW_MINIMIZED=1) or beyond the right edge of the desktop (--offscreen, PORT_WINDOW_MINIMIZED=offscreen),
 * without activating anything. Shared by the game (port_display.c) and the toolkit (tk_main.cpp).
 */
#ifndef PORT_TEST_WINDOW_H
#define PORT_TEST_WINDOW_H

#include <SDL3/SDL_video.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { PORT_TEST_WINDOW_NORMAL = 0, PORT_TEST_WINDOW_MINIMIZED = 1, PORT_TEST_WINDOW_OFFSCREEN = 2 };

/* A command-line flag; it wins over PORT_WINDOW_MINIMIZED. */
void port_test_window_set_mode(int mode);

/* The flag's mode, else PORT_WINDOW_MINIMIZED's (1 or offscreen), else PORT_TEST_WINDOW_NORMAL. */
int port_test_window_mode(void);

/* Before aurora_initialize: the X to create the window at. With a mode on, a windowed start and a requested position (x, y >= 0), a
 * place beyond the right edge of the desktop (so the moment the window is shown before port_test_window_apply is not seen; it
 * remembers x, y for the restored place); otherwise x. */
int port_test_window_create_x(int x, int y, int fullscreen);

/* After aurora_initialize: minimizes the window without activating anything (PORT_TEST_WINDOW_MINIMIZED), its restored place at the
 * requested position; PORT_TEST_WINDOW_OFFSCREEN leaves it where it is. Prints one line when a mode is on. */
void port_test_window_apply(SDL_Window* window);

#ifdef __cplusplus
}
#endif

#endif
