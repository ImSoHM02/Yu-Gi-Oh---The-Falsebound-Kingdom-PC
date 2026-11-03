/*
 * The settings menu's sounds (docs/settings-menu.md, "Menu sounds"): the game's own interface sounds from the common bank of the
 * player's disc (group 0, bank 0xBC), played through the game's own snd_play when the menu's focus moves, a control is used, the
 * menu backs out, opens or closes. The menu only asks (port_menu_sound, any time while it draws); the sound starts in
 * port_menu_sound_tick, which the main loop calls right after the game's own scene update, where the game itself calls snd_play.
 *
 * Plain C, no decomp types: the menu (C++, without the decomp prelude) includes it too.
 */
#ifndef PORT_MENU_SOUND_H
#define PORT_MENU_SOUND_H

#ifdef __cplusplus
extern "C" {
#endif

typedef enum PortMenuSound {
    PORT_MENU_SOUND_MOVE,   /* the focus moved (0x9006, the cursor of the game's menus) */
    PORT_MENU_SOUND_CHANGE, /* Left or Right changed a select or a slider (0x9006, the debug menu's value change) */
    PORT_MENU_SOUND_PAGE,   /* the previous or next category (0x9004, the card menu's page) */
    PORT_MENU_SOUND_TOGGLE, /* a switch or a chip turned on or off (0x9003, the map shop's mark) */
    PORT_MENU_SOUND_DECIDE, /* a button pressed, a select opened or a choice taken, a reset (0x9002, the title menu's A) */
    PORT_MENU_SOUND_ERROR,  /* refused: a reset where there is nothing to reset (0x900A, the shop's "not enough gold") */
    PORT_MENU_SOUND_BACK,   /* Esc or B went back (0x9001, the title menu's B) */
    PORT_MENU_SOUND_OPEN,   /* the player opened the menu (0x9000, the title's START) */
    PORT_MENU_SOUND_CLOSE,  /* the player closed it (0x9001) */
    PORT_MENU_SOUND_KINDS
} PortMenuSound;

/* The setting audio.menu_sounds (on by default), defined with the other settings before the file is read. */
void port_menu_sound_define_settings(void);

/* Asks for a sound; the request waits for the next tick. Within one tick only the most important request plays (the order of the
 * enum, the last ones first), and the focus and value sounds play at most every 80 ms, so a held key or direction repeating
 * fast ticks at a steady pace instead of piling sounds up. */
void port_menu_sound(PortMenuSound kind);

/* Once per game tick, at the point where the game calls snd_play (port_loop.c, after scene_update): starts the waiting sound,
 * if the setting is on, the volume of the sound effects and the master volume are above 0 and the game's sound is running, and
 * only where it cuts off no sound of the game (port_snd_menu_check). Requests older than 150 ms are dropped. */
void port_menu_sound_tick(void);

/* The self test: the queue's choice and pacing (port_menu_sound_selftest, failures), and the real path with the driver running
 * (port_selftest_snd.cpp: a request played at once; the AX handle of the voice it got, 0 when it did not play). */
int port_menu_sound_selftest(void);
unsigned int port_menu_sound_test_play_now(PortMenuSound kind);

#ifdef __cplusplus
}
#endif

#endif /* PORT_MENU_SOUND_H */
