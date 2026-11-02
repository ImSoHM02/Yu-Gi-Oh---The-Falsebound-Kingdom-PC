#ifndef PORT_SCREENSHOT_H
#define PORT_SCREENSHOT_H

#ifdef __cplusplus
extern "C" {
#endif

/* Saves the game window's client area as a PNG (Windows only). Returns 1 on success. Debug aid; also the settings menu's
 * Take screenshot. */
int port_screenshot_png(const char* path);

/* The same capture as RGBA8 (alpha 255), at most `max_width` wide (halved until it fits; 0 = full size), malloc'd; NULL when it failed
 * (always on other systems). Online versus shows it again behind "Waiting for <name>..." (docs/versus-online.md). */
unsigned char* port_screenshot_rgba(int* width, int* height, int max_width);

#ifdef __cplusplus
}
#endif

#endif
