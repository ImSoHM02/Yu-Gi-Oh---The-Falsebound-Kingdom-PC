#ifndef PORT_SCREENSHOT_H
#define PORT_SCREENSHOT_H

#ifdef __cplusplus
extern "C" {
#endif

/* Saves the game window's client area as a PNG (Windows only). Returns 1 on success. Debug aid; also the settings menu's
 * Take screenshot. */
int port_screenshot_png(const char* path);

#ifdef __cplusplus
}
#endif

#endif
