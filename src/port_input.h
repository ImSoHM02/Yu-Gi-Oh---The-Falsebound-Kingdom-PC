/*
 * Input of the PC port: the bindings of the GameCube pad on port 0 (settings-driven, rebindable in the menu) and a scripted
 * input source for tests. Both feed Aurora's PAD layer (the SDL gamepad and keyboard sources below PADRead); nothing here
 * touches game state above PADRead. See port/docs/input.md.
 */
#ifndef PORT_INPUT_H
#define PORT_INPUT_H

#ifdef __cplusplus
extern "C" {
#endif

/* Registers the input settings (input.key.*, input.pad.*, input.deadzone*) in the settings store. Call with the other define
 * functions, before the settings file is read. */
void port_input_define_settings(void);

/*
 * Starts Aurora's PAD layer (PADInit; the game's own HSD_PadInit calls it again later, which is a no-op) and applies the
 * bindings of the settings to port 0: the keyboard layout (default in input.md) and any gamepad overrides. The bindings follow
 * the settings from then on (a rebind in the menu applies at the next frame) and are re-applied when a controller connects.
 * Call after aurora_initialize.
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
 * pad status at the PAD source (PADSetVirtualStatus), or removes it when no event is active; also re-applies the bindings
 * when the settings or the connected controller changed.
 */
void port_input_begin_frame(int game_frame);

/* Number of events in the script (for the log). */
int port_input_script_events(void);

/* Installs a virtual pad status on port 0 for the next read (PADSetVirtualStatus), the way a script event does: `buttons` are
 * the PAD_BUTTON_* / PAD_TRIGGER_* bits, the sticks -127..127, the triggers 0..255. Used by --autoplay (port_autoplay.c), which
 * calls it once per frame after port_input_begin_frame; an all-zero call leaves a neutral status installed. */
void port_input_set_virtual(unsigned buttons, int lx, int ly, int cx, int cy, int tl, int tr);

/* The stick clamp for injected input (input.md, "The stick clamp"): a stick pair of port 0 that came from the script or autoplay
 * alone is clamped with the SDK's exact PADClamp, a real device's with Aurora's (which rescales first). port_PADRead notes the
 * source; port_input_take_sdk_clamp returns the PORT_SDK_CLAMP_* bits of the last read once (0 afterwards and for the other ports)
 * and is called by port_PADClamp_one for the first entry it clamps after a read. --scripted-clamp aurora sets 0 (old tapes). */
#define PORT_SDK_CLAMP_MAIN 1
#define PORT_SDK_CLAMP_C 2
void port_input_set_scripted_clamp(int sdk);
int port_input_scripted_clamp(void);
int port_input_take_sdk_clamp(void);

/* ---- rebinding (the menu's Controls tab) --------------------------------------------------------------------------- */

typedef enum PortInputSlotKind {
    PORT_SLOT_BUTTON,     /* A B X Y Z L R START */
    PORT_SLOT_DPAD,
    PORT_SLOT_MAIN_STICK, /* one direction of the main stick (keyboard: full deflection) */
    PORT_SLOT_C_STICK,
} PortInputSlotKind;

/* One GameCube input that can be bound on both the keyboard and the gamepad. */
typedef struct PortInputSlot {
    const char* id;     /* "a", "dpad_up", "lstick_left" */
    const char* label;  /* "A", "D-pad up", "Main stick left" */
    PortInputSlotKind kind;
    const char* key_setting; /* "input.key.a": SDL scancode name, "MouseN" (N = 1..5) or "" for none */
    const char* pad_setting; /* "input.pad.a": SDL gamepad button name, or axis name + "+"/"-" ("lefty-"), or "" = the controller's default */
} PortInputSlot;

#define PORT_INPUT_SLOT_COUNT 20
const PortInputSlot* port_input_slot(int index);

/* The text for what a slot is bound to: a key name ("Space"), "Mouse 1" or "none". */
void port_input_key_label(int slot, char* out, int size);
/* The effective gamepad binding of the controller on port 0, as Aurora has it ("a", "lefty-", "lefttrigger+"); sets *is_default
 * to 1 when the setting is empty (the controller type's default). Returns 0 and an empty string without a controller. */
int port_input_pad_label(int slot, char* out, int size, int* is_default);
/* The controller on port 0 ("" without one). */
const char* port_input_controller_name(void);
/* Nonzero when the controller on `port` is a GameCube controller: PORT_PAD_GAMECUBE_ADAPTER (SDL_GAMEPAD_TYPE_GAMECUBE: an adapter)
 * or PORT_PAD_GAMECUBE_NSO (the Nintendo Switch Online GameCube controller, 057E:2073, by vendor and product, whatever type SDL gives it).
 * It takes the deadzones input.deadzone_gc / input.deadzone_gc_c (default 0.15, the console's), every other pad input.deadzone /
 * input.deadzone_c. */
enum { PORT_PAD_GAMECUBE_ADAPTER = 1, PORT_PAD_GAMECUBE_NSO = 2 };
int port_input_pad_is_gamecube(int port);

/* Binds a keyboard key (text as in the setting) or a gamepad input to a slot. Another slot that held the same key or the same
 * pad input gets this slot's previous binding (a swap); returns the label of that slot, or NULL when there was none. */
const char* port_input_assign(int slot, int gamepad, const char* value);
/* Clears a binding (keyboard: none; gamepad: back to the controller's default). */
void port_input_clear(int slot, int gamepad);
/* Every binding and the deadzones back to their defaults. */
void port_input_reset_defaults(void);

/* The menu is open (or a text field has focus): the game does not see the pad (Aurora's PADBlockInput). */
void port_input_set_blocked(int blocked);
int port_input_blocked(void);

/* Applies the settings to Aurora's PAD layer now (done by port_input_begin_frame when the settings changed). */
void port_input_apply_bindings(void);

#ifdef __cplusplus
}
#endif

#endif
