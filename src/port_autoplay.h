/*
 * --autoplay: a developer tool; a controller process on stdin and stdout plays the game from its state (port_autoplay.c,
 * port/docs/playability.md). Off unless asked for.
 */
#ifndef PORT_AUTOPLAY_H
#define PORT_AUTOPLAY_H

#ifdef __cplusplus
extern "C" {
#endif

/* Turns it on (pc_main.c, --autoplay). */
int port_autoplay_enable(void);
int port_autoplay_active(void);
/* Once per game frame, right after port_input_begin_frame and before the game reads the pad: prints the state line and applies
 * the controller's answer as the virtual pad status. */
void port_autoplay_frame(int game_frame);
/* The controller sent QUIT: the main loop ends after this frame. */
int port_autoplay_quit_requested(void);

#ifdef __cplusplus
}
#endif

#endif
