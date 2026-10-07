#ifndef PORT_SCREENSHOT_H
#define PORT_SCREENSHOT_H

/* Saves the game window's client area as a PNG (Windows only). Returns 1 on success. Debug aid. */
int port_screenshot_png(const char* path);

#endif
