/*
 * The original game's developer debug menu (scene -1) on PC (port/docs/debug-menu.md).
 *
 * The retail main.dol still has the menu: scene_neg_update (input, unit_8009C110.c) and dbg_menu_draw (its HUD pass), a page of
 * 16 rows that each edit one GameSysState.debug_var value and start a scene, a cut-scene, a sound or the memory card screens.
 * Nothing in retail code ever switches to scene -1 (the boot switches to the title, scene 8, where the developer build
 * switched to -1). The port reaches it through the game's own scene switch only:
 *
 *   - at start (dev.debug_menu_boot, --debug-menu, PORT_DEBUG_MENU=1): game_init's scene_switch(8, 0) becomes
 *     scene_switch(-1, 0), exactly what the one-instruction console patch does (li r3, 8 -> li r3, -1 at 0x8008F6FC). The menu
 *     is then the root of the scene stack, as in the developer build: every scene it starts returns to it;
 *   - while playing (Developer tab, "Open the debug menu"): scene_request_push(-1, 0) on top of the current scene. Leaving pops
 *     back; the scene underneath is entered again (scene_switch exits a scene when another is pushed on it and enters it again
 *     on the way back: the game's own scene stack behaviour);
 *   - leaving (Developer tab, or START while scene -1 or scene 0 is shown): scene_request_pop(); at the bottom of the stack
 *     (the start option) scene_request_replace(8, 0), the title. START is not read by the menu itself, and scene 0 (PREVIEW)
 *     has no update handler at all, so in the original nothing leaves it.
 */
#ifndef PORT_DEBUG_MENU_H
#define PORT_DEBUG_MENU_H

#ifdef __cplusplus
extern "C" {
#endif

typedef enum PortDebugMenuRequest {
    PORT_DBGMENU_NONE = 0,
    PORT_DBGMENU_OPEN,      /* scene_request_push(-1, 0) */
    PORT_DBGMENU_LEAVE,     /* scene_request_pop() from scene -1 or 0; replace with the title at the stack's bottom */
    PORT_DBGMENU_OPEN_RAW,  /* the console "open" cheat's byte writes (fade slot 0, cur -2, next -1, op 0): checks the cheat */
    PORT_DBGMENU_LEAVE_RAW, /* the console "back to the title" cheat's byte writes (next 8, op 0) */
} PortDebugMenuRequest;

/* Registers dev.debug_menu_boot. Call with the other define functions, before the settings file is read. */
void port_debug_menu_define_settings(void);

/* Asks for an action; it is carried out at the start of the next game tick in which it is safe (no scene switch or fade in
 * progress, no memory card screen, no pause, no cut-scene). A new request replaces one that is still waiting. */
void port_debug_menu_request(PortDebugMenuRequest req);

/* Called by the frame loop right before scene_update (after the pad was read): carries out a waiting request and START-to-leave. */
void port_debug_menu_tick(int frame);

/* For the Developer tab. */
int port_debug_menu_scene(void);          /* the scene being shown (sys_scene_get(1)) */
int port_debug_menu_can_open(void);       /* 1 when "Open" would be carried out now */
int port_debug_menu_can_leave(void);      /* 1 when the debug menu or scene 0 is shown */
int port_debug_menu_pending(void);        /* the waiting request, PORT_DBGMENU_NONE if none */
int port_debug_menu_boot_active(void);    /* 1 when this run started in the menu */

/* game_init's scene switch goes through this (port/CMakeLists.txt compiles sys_init.c with scene_switch renamed). */
void port_boot_scene_switch(int scene, int op);

#ifdef __cplusplus
}
#endif

#endif
