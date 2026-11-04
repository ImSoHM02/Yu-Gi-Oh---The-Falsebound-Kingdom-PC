/*
 * Test windows: minimized or beyond the desktop at start (port_test_window.h, docs/testing.md "Minimized test windows").
 *
 * Aurora creates the window hidden and shows it inside aurora_initialize (SW_SHOWNA under SDL_WINDOW_ACTIVATE_WHEN_SHOWN=0), then sets
 * up its renderer, so a window minimized afterwards would be seen for about a second. It is therefore created beyond the right edge of
 * the desktop and minimized with SetWindowPlacement and SW_SHOWMINNOACTIVE, which also puts its restored place back at the requested
 * position. SDL_MinimizeWindow is not used on Windows: it sends SW_MINIMIZE, which activates the next window in the Z order (one of the
 * user's own). A minimized window keeps its size, so the frames are drawn and presented as before; only the window screenshots
 * (port_screenshot.c, PrintWindow) fail, since the compositor keeps no picture of a minimized window. The off-screen mode is for them.
 */
#include "port_test_window.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL_properties.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

static int g_mode = -1; /* -1: no flag */
static int g_x = -1;    /* the requested position while the window starts beyond the desktop */
static int g_y = -1;

void port_test_window_set_mode(int mode)
{
    g_mode = mode;
}

int port_test_window_mode(void)
{
    const char* env = getenv("PORT_WINDOW_MINIMIZED");

    if (g_mode >= 0) {
        return g_mode;
    }
    if (env != NULL && strcmp(env, "1") == 0) {
        return PORT_TEST_WINDOW_MINIMIZED;
    }
    if (env != NULL && strcmp(env, "offscreen") == 0) {
        return PORT_TEST_WINDOW_OFFSCREEN;
    }
    return PORT_TEST_WINDOW_NORMAL;
}

int port_test_window_create_x(int x, int y, int fullscreen)
{
#ifdef _WIN32
    if (port_test_window_mode() != PORT_TEST_WINDOW_NORMAL && x >= 0 && y >= 0 && !fullscreen) {
        g_x = x;
        g_y = y;
        return GetSystemMetrics(SM_XVIRTUALSCREEN) + GetSystemMetrics(SM_CXVIRTUALSCREEN) + 64;
    }
#else
    (void)y;
    (void)fullscreen;
#endif
    return x;
}

void port_test_window_apply(SDL_Window* window)
{
    int mode = port_test_window_mode();

    if (mode == PORT_TEST_WINDOW_OFFSCREEN) {
        printf("[window] beyond the desktop at start (test run)\n");
        return;
    }
    if (mode != PORT_TEST_WINDOW_MINIMIZED || window == NULL) {
        return;
    }
#ifdef _WIN32
    {
        HWND hwnd = (HWND)SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, NULL);
        WINDOWPLACEMENT wp;

        if (hwnd == NULL) {
            return;
        }
        memset(&wp, 0, sizeof(wp));
        wp.length = sizeof(wp);
        if (GetWindowPlacement(hwnd, &wp)) {
            if (g_x >= 0 && g_y >= 0) {
                LONG width = wp.rcNormalPosition.right - wp.rcNormalPosition.left;
                LONG height = wp.rcNormalPosition.bottom - wp.rcNormalPosition.top;
                POINT client = { 0, 0 };
                RECT outer;

                /* the requested position is the drawing area's corner (SDL places it so); the placement is the frame's */
                if (!ClientToScreen(hwnd, &client) || !GetWindowRect(hwnd, &outer)) {
                    client.x = outer.left = 0;
                    client.y = outer.top = 0;
                }
                wp.rcNormalPosition.left = g_x - (client.x - outer.left);
                wp.rcNormalPosition.top = g_y - (client.y - outer.top);
                wp.rcNormalPosition.right = wp.rcNormalPosition.left + width;
                wp.rcNormalPosition.bottom = wp.rcNormalPosition.top + height;
            }
            wp.flags = 0;
            wp.showCmd = SW_SHOWMINNOACTIVE;
            SetWindowPlacement(hwnd, &wp);
        } else {
            ShowWindow(hwnd, SW_SHOWMINNOACTIVE);
        }
    }
#else
    SDL_MinimizeWindow(window);
#endif
    printf("[window] minimized at start (test run)\n");
}
