/*
 * Diagnostic switches of the PC port (the PORT_TRACE_* family) as one table, so that the settings menu's Developer tab can
 * flip them while the game runs. Each switch starts as its environment variable says (as before: set and not "0" is on;
 * an integer switch takes the number) and can be changed by the menu for the rest of the session. They are not saved: a
 * trace left on in the settings file would flood a normal run.
 *
 * A trace site reads the switch with port_debug(PORT_DBG_xxx), a plain array read, so it can stay in hot code. Switches that
 * are only read once at start-up (PORT_TURBO and friends) are not in the table; the Developer tab lists them as "needs a
 * restart" next to their current environment value (port_debug_restart_switch).
 */
#ifndef PORT_DEBUG_H
#define PORT_DEBUG_H

#ifdef __cplusplus
extern "C" {
#endif

typedef enum PortDebugSwitchId {
    PORT_DBG_TRACE_DVD,       /* PORT_TRACE_DVD: file lookups that miss, TPL conversions (dvd_host.c, asset_host.c) */
    PORT_DBG_TRACE_MODEL,     /* PORT_TRACE_MODEL: model archive conversions (model_host.c) */
    PORT_DBG_TRACE_PRIM,      /* PORT_TRACE_PRIM: every 2D prim before it reaches Aurora (gxstate_host.c) */
    PORT_DBG_TRACE_DISPLAY,   /* PORT_TRACE_DISPLAY: window, framebuffer, widescreen state, sub-viewports */
    PORT_DBG_TRACE_HUD_FLUSH, /* PORT_TRACE_HUD_FLUSH: each deferred HUD batch and what flushed it */
    PORT_DBG_TRACE_BIGPRIMS,  /* PORT_TRACE_BIGPRIMS: screen-sized prims, once each */
    PORT_DBG_DEFER_HUD,       /* PORT_DEFER_HUD: defer the HUD pass in every mode (a test of the deferral) */
    PORT_DBG_GX_SYNC,         /* PORT_GX_SYNC: drain Aurora's command stream after each phase of the frame */
    PORT_DBG_TRACE_EVT,       /* PORT_TRACE_EVT: event script player and mission script interpreters */
    PORT_DBG_TRACE_UI,        /* PORT_TRACE_UI: map scene menu state changes */
    PORT_DBG_TRACE_BATTLE,    /* PORT_TRACE_BATTLE: battle state machine changes */
    PORT_DBG_TRACE_MAP,       /* PORT_TRACE_MAP=<n>: every n frames, the units on the map (integer switch) */
    PORT_DBG_TRACE_SND,       /* PORT_TRACE_SND=<n>: 1 sound driver events, 2 also state dumps (integer switch) */
    PORT_DBG_TRACE_MODS,      /* PORT_TRACE_MODS: every read served from a mod (port_mods.c) */
    PORT_DBG_TRACE_EFFECTS,   /* PORT_TRACE_EFFECTS=<n>: 1 module loads, effect starts and ends; 2 also every tick (integer switch) */
    PORT_DBG_TRACE_MOUSE,     /* PORT_TRACE_MOUSE: mouse events, the pad values they become and the map pointer they place (port_mouse*.c) */
    PORT_DBG_TRACE_HUD_ANCHOR, /* PORT_TRACE_HUD_ANCHOR: every HUD group whose anchor differs from the same group's in the previous frame (port_display_gx.c) */
    PORT_DBG_COUNT
} PortDebugSwitchId;

typedef struct PortDebugSwitch {
    const char* env;   /* "PORT_TRACE_UI" */
    const char* label;
    const char* help;
    int is_int;        /* an integer switch (0 = off) rather than on/off */
    int max;           /* integer switches: the largest value the menu offers */
} PortDebugSwitch;

/* Value of a switch: 0 off, otherwise on (the integer for an integer switch). A macro, not an inline function: the decomp
 * prelude redefines `inline` for C. The first call reads the environment. */
extern int g_port_debug_values[PORT_DBG_COUNT];
extern int g_port_debug_ready;
int port_debug_slow(PortDebugSwitchId id);
#define port_debug(id) (g_port_debug_ready ? g_port_debug_values[(id)] : port_debug_slow(id))

const PortDebugSwitch* port_debug_switch(int id);
void port_debug_set(int id, int value);

/* Switches that are read once at start-up. */
typedef struct PortDebugRestartSwitch {
    const char* env;
    const char* help;
} PortDebugRestartSwitch;
int port_debug_restart_count(void);
const PortDebugRestartSwitch* port_debug_restart_switch(int index);

/* Actions: trace GX3D / HUD prims for the frames [first, last] (PORT_TRACE_GX3D / PORT_TRACE_HUD take the same range from the
 * environment). The functions are in gx3d_trace.c and port_display_gx.c. */
void port_gx3d_trace_frames(int first, int last);
void port_display_trace_hud_frames(int first, int last);

/* Developer mode (release blocker R13): the settings menu's Developer tab and menu, and the developer-only hotkeys (the flight
 * recorder's save key), exist only when the game was started with --developer (or the self test, which checks them). Off by default.
 * A dev.* value in the settings file keeps its effect either way; only the controls are hidden. */
int port_developer_mode(void);
void port_developer_set_mode(int on);

#ifdef __cplusplus
}
#endif

#endif
