/*
 * Display of the PC port: window, resolution, aspect ratio, widescreen projection and HUD anchoring.
 * See docs/display.md. Every user-visible choice lives in the settings store (port_settings.h); this module
 * registers the display keys, applies them at start-up and re-reads them whenever the store changes.
 */
#ifndef PORT_DISPLAY_H
#define PORT_DISPLAY_H

#include <aurora/aurora.h>

#ifdef __cplusplus
extern "C" {
#endif

struct AuroraEvent;

/* Aspect modes (setting display.aspect). */
typedef enum PortAspect {
    PORT_ASPECT_43,      /* 4:3 pillarbox: the game keeps its aspect, centred with black bars at any window shape */
    PORT_ASPECT_WIDE,    /* widescreen: Hor+ 3D (vertical field of view kept), HUD anchored (display.hud_anchor) */
    PORT_ASPECT_STRETCH, /* the 4:3 picture stretched over the window (what the game does with no port support) */
} PortAspect;

/* HUD anchoring in widescreen (setting display.hud_anchor). */
typedef enum PortHudAnchor {
    PORT_HUD_EDGES,  /* elements stick to the left, centre or right of the screen by the rule in display.md */
    PORT_HUD_CENTER, /* the whole HUD stays in the centre 4:3 area; only full-screen quads cover the screen */
} PortHudAnchor;

/* Registers the display and window settings (display.*, window.*) in the settings store. Call first. */
void port_display_define_settings(void);

/* Before aurora_initialize: window size, position and fullscreen from the settings go into the Aurora config. */
void port_display_configure_aurora(AuroraConfig* config);

/* The multisampling Aurora was started with: 1 (off), 2, 4 or 8. The setting changes only at the next start. */
unsigned port_display_msaa_samples(void);

/* Test runs (docs/testing.md): 1 = --minimized (PORT_WINDOW_MINIMIZED=1), the window starts minimized without activating anything;
 * 2 = --offscreen (PORT_WINDOW_MINIMIZED=offscreen), it stays beyond the right edge of the desktop, where window screenshots still
 * work. Call before port_display_configure_aurora. */
void port_display_request_start_mode(int mode);

/* After aurora_initialize: applies the viewport policy (and minimizes the window when asked to). */
void port_display_init(void);

/* Once per frame before aurora_begin_frame: re-reads the settings when the store changed and applies what differs
 * (fullscreen, window size, aspect mode). */
void port_display_begin_frame(int game_frame);

/* Test hook (--settings-script): "FRAME:key=value,..." sets settings at game frames through the menu's setters. Returns 0, or -1 with a message. */
int port_display_set_script(const char* text, char* err, int errlen);

/* Feeds one Aurora event (SDL key presses for Alt+Enter and F11, window moves and resizes). */
void port_display_handle_event(const struct AuroraEvent* event);

/* Switches between fullscreen and the window (the setting follows, so the menu and the keys agree). */
void port_display_toggle_fullscreen(void);

/* Stores the current windowed size and position in the settings (not while fullscreen, and never over a value that a flag or
 * environment variable set for this run). Returns 1 when a setting changed. A menu may call it for "save". */
int port_display_remember_window(void);

/* At exit: with display.remember_window on, stores the window geometry and writes the settings file if it changed. */
void port_display_shutdown(void);

PortAspect port_display_aspect(void);
/* Self test hook: the aspect mode in force until the next settings change is read; returns the one that was. The tests that depend on the 4:3 mapping
 * (the mouse's) use it so that a user's settings file (wide, fullscreen...) cannot change what they check. */
PortAspect port_display_test_set_aspect(PortAspect aspect);

/* The refresh rate in Hz of the display the window is on right now (the desktop mode: borderless fullscreen and windowed both
 * run at it), 0 when it is not known. Follows the window from one monitor to another. PORT_DISPLAY_HZ=<hz> overrides it (a test). */
float port_display_refresh_hz(void);

/* 1 while Aurora presents with VSync (the setting, fullscreen, or the frame rate "display"): a present then waits for the display. */
int port_display_vsync_active(void);

#ifdef __cplusplus
}
#endif

#endif
