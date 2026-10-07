/*
 * Input of the PC port: a default keyboard layout for port 0 and a scripted input source for tests.
 * Both feed Aurora's PAD layer (the SDL gamepad and keyboard sources below PADRead); nothing here touches
 * game state above PADRead. See port/docs/input.md.
 */
#ifndef PORT_INPUT_H
#define PORT_INPUT_H

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Starts Aurora's PAD layer (PADInit; the game's own HSD_PadInit calls it again later, which is a no-op) and binds
 * the default keyboard layout to port 0, unless the user's saved bindings (keyboard_bindings.dat in Aurora's user
 * path) already define one. Call after aurora_initialize.
 */
void port_input_init(void);

/*
 * Parses a script of timed button events: comma-separated `FRAME:INPUTS[/HOLD]` items, for example
 * "120:START,180:A/10,300:UP+A,400:LY=100/30". FRAME is the game frame (the number of frames completed, as in
 * --shot), HOLD the number of frames the inputs stay down (default 4). INPUTS is a list joined by `+` of
 * button names (A B X Y Z L R START UP DOWN LEFT RIGHT) and stick values (LX LY CX CY, -127 to 127; TL TR,
 * 0 to 255; written NAME=value). Returns 0, or -1 with a message in `err` (size errlen) when the text is
 * malformed.
 */
int port_input_set_script(const char* text, char* err, int errlen);

/*
 * Called once per game frame before the game reads the pads: applies the script for `game_frame` as a virtual
 * pad status at the PAD source (PADSetVirtualStatus), or removes it when no event is active. Does nothing
 * without a script.
 */
void port_input_begin_frame(int game_frame);

/* Number of events in the script (for the log). */
int port_input_script_events(void);

#ifdef __cplusplus
}
#endif

#endif
