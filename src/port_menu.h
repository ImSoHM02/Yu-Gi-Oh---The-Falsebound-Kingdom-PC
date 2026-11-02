/*
 * The in-game settings menu of the PC port: a Dear ImGui menu bar and settings window, in the style of the Harbour Masters
 * ports (Ship of Harkinian and friends). See docs/settings-menu.md.
 *
 * Built on Aurora's own ImGui integration: Aurora creates the ImGui context, calls ImGui::NewFrame in aurora_begin_frame and
 * renders the draw data on the swapchain after its present blit in aurora_end_frame, so the menu is drawn at window
 * resolution on top of the finished game picture and never passes through the game's GX state, the widescreen projection
 * hook or the HUD deferral (port_display_gx.c, gxstate_host.c). The game keeps running behind the menu.
 *
 * Every option is a setting of the central store (port_settings.h); the menu only reads and writes through it, so a change
 * is applied live by the module that owns the setting and saved to yugioh_fk.ini. Values forced by a command-line flag or a
 * PORT_* variable are shown greyed out.
 */
#ifndef PORT_MENU_H
#define PORT_MENU_H

#include <aurora/aurora.h>

#ifdef __cplusplus
extern "C" {
#endif

struct AuroraEvent;

/* Registers the menu's own settings (menu.*, dev.*). Call with the other define functions, before the file is read. */
void port_menu_define_settings(void);

/* Before aurora_initialize: sets AuroraConfig.imGuiInitCallback (fonts, theme and input flags are set up there). */
void port_menu_configure_aurora(AuroraConfig* config);

/* After aurora_initialize. */
void port_menu_init(void);

/* --menu-script "FRAME:op[=arg],...": a test hook that drives the menu at game frames. Ops: open, close, toggle, tab=<name>,
 * panel=0|1, key=<scancode name>[:up|:down] (a synthetic key press and release two frames later, or just one of them: arrows and
 * Enter drive the widgets through ImGui's keyboard navigation; there is no scripted mouse, see settings-menu.md), capture=<slot>:<kb|pad> (the slot id
 * of a binding such as a, start, lstick_up, or menu for the menu key), cancel, toast=<text>, shot (the menu's Take screenshot),
 * vpad=attach|detach|down:<button>|up:<button> (a virtual SDL gamepad for runs without hardware; buttons by SDL name: back, a, dpdown),
 * cheat=<op> (the Cheats tab without the mouse: on, off, invincible:0|1, onehit:0|1, gold_set:N, gold_add:N, monsters:all|teams:LEVEL,
 * monster:ID:LEVEL, marshals:all:LEVEL, marshal:SLOT:LEVEL; docs/cheats.md).
 * Returns 0, or -1 with a message in err. */
int port_menu_set_script(const char* text, char* err, int errlen);

/* Feeds one Aurora event (the toggle key). Call for every event the pump returns. */
void port_menu_handle_event(const struct AuroraEvent* event);

/* The three hooks of the frame loop (port_loop.c): right after aurora_begin_frame succeeded (frame timing), right before
 * aurora_end_frame (the ImGui calls) and right after aurora_end_frame (frame timing). */
void port_menu_frame_begin(int game_frame);
void port_menu_frame_draw(int game_frame);
void port_menu_frame_end(void);

/* A message at the bottom of the screen, from code outside the menu (the flight recorder). Main thread only. */
void port_menu_toast(const char* text);
/* A toast that stays `seconds` from the first frame it is drawn (a notice raised while the game starts up, before anything is on screen:
 * the memory card's set-aside files, port_card_check.cpp). The text may hold line breaks. Main thread only. */
void port_menu_notice(const char* text, int seconds);
/* 1 while the Controls tab waits for a key to rebind: the key then belongs to the rebind. */
int port_menu_capturing(void);
/* One cheat action as --menu-script's cheat=<op> (docs/cheats.md), for --autoplay's CHEAT line. Returns 0, or -1 with a message in err. */
int port_menu_cheat_op(const char* text, char* err, int errlen);
/* 1 while a text field of the menu has the keyboard (ImGui's WantTextInput): keys are being typed, not pressed for the game. */
int port_menu_text_input_wanted(void);

/* The menu bar is up. While it is, and menu.block_input is on, the game does not see the pad (PADBlockInput). */
int port_menu_is_open(void);
void port_menu_set_open(int open);
/* Opens the menu on the tab with this --menu-script name ("versus"); before the menu is ready, at its first frame. */
void port_menu_open_tab(const char* id);
/* Online versus: the picture shown behind "Waiting for <name>..." during a lockstep wait (RGBA8, malloc'd: the menu takes it). */
void port_menu_versus_stall_picture(unsigned char* rgba, int width, int height);

/* At exit. */
void port_menu_shutdown(void);

/* Frame statistics of the Developer tab and the overlay (milliseconds; the period includes the pacing sleep). */
typedef struct PortMenuFrameStats {
    double fps;         /* game frames per second over the last second */
    double period_ms;   /* time between the starts of the last two frames */
    double busy_ms;     /* the last frame's work: begin_frame to the end of end_frame */
    double busy_max_ms; /* the largest busy time of the last 120 frames */
} PortMenuFrameStats;
void port_menu_frame_stats(PortMenuFrameStats* out);

/* ---- hooks for the self test (port_selftest_menu.c), which runs without a drawn frame ------------------------------------ */

/* Makes ImGui believe a text field has the keyboard (io.WantTextInput), as the next frame would while the user types. */
void port_menu_test_force_text_input(int on);
/* Makes ImGui believe the pointer is over a menu window (io.WantCaptureMouse), as the next frame would while the user points at it. */
void port_menu_test_force_capture_mouse(int on);
/* The rebinding capture without the UI: start, cancel, ask, and the per-frame step that applies a captured input. */
void port_menu_test_begin_capture(int slot, int keyboard); /* slot: PortInputSlot index, or -2 for the menu key */
void port_menu_test_cancel_capture(void);
int port_menu_test_capturing(void);
void port_menu_test_pump(void);
/* The gamepad shortcut's hold timer over a sequence of (pressed, seconds) steps; returns how many times it fired. */
int port_menu_test_back_hold(const int* pressed, const double* seconds, int steps);
/* Whether the gamepad shortcut sees a Back button held on any connected gamepad (the SDL poll behind it). */
int port_menu_test_gamepad_back(void);
/* The scancode the menu key resolves to (0 if none). */
int port_menu_test_toggle_scancode(void);

/* Self test (port_selftest_menu.c): the settings round trip, bindings, input capture and the menu's own logic. Returns the
 * number of failures. */
int port_selftest_menu(void);

#ifdef __cplusplus
}
#endif

#endif
