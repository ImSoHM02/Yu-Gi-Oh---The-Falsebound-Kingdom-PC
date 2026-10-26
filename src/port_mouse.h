/*
 * Mouse support of the PC port (port/docs/mouse.md).
 *
 * The game knows only the GameCube pad. The mouse becomes something the game understands in three ways, all of them new layers
 * above Aurora's input router and none of them a change to the game's logic:
 *   - buttons: a click is a press of a pad button at the PAD source (default left = A, right = B; settings mouse.left,
 *     mouse.right, mouse.middle), the same place the keyboard and a scripted run feed the pad (port_PADRead);
 *   - the wheel and a middle-button drag are the analog triggers and the C stick for a tick (the map camera's zoom and turn);
 *   - the position: the map scene's pointer is placed by the game's own pointer function (port_mouse_game.c, called from
 *     map_pointer_update under TARGET_PC), and menus that have a selection index get it set to the item under the pointer.
 *
 * This file is the device layer (an Aurora input layer below the game's PAD layer and Dear ImGui, so the settings menu has the mouse
 * first), the settings, and the screen mapping; it knows nothing about the game's state. port_mouse_game.c holds the game side.
 * Everything runs on the main thread, once per game tick (port_mouse_begin_frame), so a click shorter than a tick is not lost.
 */
#ifndef PORT_MOUSE_H
#define PORT_MOUSE_H

#ifdef __cplusplus
extern "C" {
#endif

struct AuroraEvent;

/* ---- setup -------------------------------------------------------------------------------------------------------------- */

/* Registers the mouse settings (mouse.*). Call with the other define functions, before the settings file is read. */
void port_mouse_define_settings(void);

/* Every mouse.* setting back to its default (the Controls tab's reset). */
void port_mouse_reset_defaults(void);

/* After aurora_initialize: registers the input layer. */
void port_mouse_init(void);
void port_mouse_shutdown(void);

/* A scripted or autoplay run owns the input: real (physical) mouse events are ignored and only injected ones count, so that a person
 * moving the mouse over a test window cannot change what the run does. */
void port_mouse_set_hermetic(int on);
int port_mouse_hermetic(void);

/* Window events the router does not carry (the pointer leaving the window, focus lost). Call for every event the pump returns. */
void port_mouse_handle_event(const struct AuroraEvent* event);

/* The settings menu is open or a rebind is waiting: the mouse belongs to the menu (the layer is disabled; held buttons are released). */
void port_mouse_set_blocked(int blocked);

/* ---- the screen mapping (pure functions, checked by the self test) ----------------------------------------------------- */

/*
 * The game's view space: x from -320 to 320 across the 4:3 picture, y from 240 at the top to -240 at the bottom, what the 3D rays
 * (math_image_plane_to_world) and the centred HUD use. A window point maps like this for the display modes (aspect: PortAspect of port_display.h):
 *   4:3      the largest 4:3 rectangle of the window, centred (FIT); a point on the bars is not inside
 *   stretch  the whole window is the picture
 *   wide     a window wider than 4:3 is the picture with the 3D widened (Hor+): x covers -320/a .. 320/a, a = (4/3) * h / w;
 *            a window not wider than 4:3 is the 4:3 rectangle as above
 * Returns 1 when the point is on the picture. The result is clamped to the picture otherwise. `a_out` (may be NULL) gets the
 * widening factor (1 when nothing is widened), which is also the picture's share of the window width.
 */
int port_mouse_map_to_view(float wx, float wy, float win_w, float win_h, int aspect, float* vx, float* vy, float* a_out);
/* The inverse (for tests: where must the pointer be to be at a view point). Returns 0 when the point is off the picture. */
int port_mouse_view_to_window(float vx, float vy, float win_w, float win_h, int aspect, float* wx, float* wy);

/* ---- the click state machine (pure, checked by the self test) ---------------------------------------------------------- */

typedef struct PortMouseButtonState {
    int down;    /* the button is down now */
    int pending; /* presses (down edges) not shown to the game yet */
    int shown;   /* shown as down to the game in the last tick */
} PortMouseButtonState;

/* One game tick of a button: returns 1 when the game sees the button down this tick. A press is shown for at least one whole tick
 * (a click that went down and up between two ticks is still a press), two presses are separated by a tick of release, and a held
 * button stays down. `hold` > 0 keeps a new press back for this tick (the map pointer is still being placed: see mouse.md). */
int port_mouse_button_tick(PortMouseButtonState* b, int hold);

/* ---- per-tick interface for the game side ------------------------------------------------------------------------------ */

typedef struct PortMouseTickContext {
    int hold_press;        /* keep new presses back one tick (the map pointer was moved this tick and the game reads it next tick) */
    int zoom_active;       /* the wheel is turned into the analog triggers this tick (map camera) */
    int rotate_active;     /* a middle-button drag is turned into the C stick this tick (map camera) */
    int click_start;       /* a left click also presses START (the title's PUSH START and the opening movie, which wait for START only) */
    unsigned click_bits;   /* a left click presses these pad buttons instead of mouse.left (a menu's button prompt: the button it shows) */
    int suppress_left;     /* a left click presses nothing this tick (a menu with an item layout, the pointer on no item) */
    /* stage 3 */
    unsigned right_bits;   /* a right click presses these pad buttons instead of mouse.right (the unit list's "back" is Z, not B) */
    int battle_zoom_active; /* the wheel is turned into the main stick's Y this tick (the battle camera's depth, phases 5 and 8) */
    int battle_steps_h;     /* a middle-button drag steps the battle camera sideways: D-pad left and right (command menu and target choice) */
    int battle_steps_v;     /* ... and up and down (command menu only) */
} PortMouseTickContext;

/* Called once per game tick, after the scripted input and before the game reads the pad. Takes this tick's snapshot: the buttons
 * the game will see, the trigger and C stick values of the wheel and the drag. */
void port_mouse_begin_frame(int game_frame, const PortMouseTickContext* ctx);

/* The pad status port 0 returns this tick, with the mouse added (called by port_PADRead after the real read). The buttons are
 * OR-ed in; the sticks and the triggers take the larger magnitude. */
void port_mouse_pad_overlay(unsigned short* buttons, signed char* stick_x, signed char* stick_y, signed char* cstick_x,
                            signed char* cstick_y, unsigned char* trigger_l, unsigned char* trigger_r);

/* The mouse's state as the game side needs it. All positions are in the game's view space (above). */
typedef struct PortMouseView {
    int enabled;       /* mouse.enabled, and not blocked */
    int present;       /* the pointer is over the window and its position is known */
    int on_picture;    /* the pointer is on the game picture (not on the bars of a 4:3 picture in a wider window) */
    float x, y;        /* the pointer, clamped to the picture */
    float a;           /* the picture's share of the window width (1 when nothing is widened) */
    int moved;         /* the position changed (or a button went down) since port_mouse_take_moved() last returned it */
    unsigned serial;   /* counts every move and button press: a consumer that keeps the last value it saw misses none (the menus' hover) */
    unsigned presses;  /* counts the left button's presses (down edges) */
    unsigned right_presses; /* counts the right button's presses */
    int left, right, middle; /* physical buttons down now */
    float win_w, win_h;
} PortMouseView;
void port_mouse_view(PortMouseView* out);
/* Returns the "moved" flag and clears it. */
int port_mouse_take_moved(void);
/* Whole wheel notches turned since the last call (positive = away from the user = up), the fraction kept. The menus' wheel (lists and
 * grids scroll): separate from the map camera's zoom budget, which only counts where the camera reads it. */
int port_mouse_take_menu_wheel(void);

/* Settings read by the game side. */
typedef struct PortMouseOptions {
    int hover_select;        /* menus select the item under the pointer */
    int edge_pan;            /* the map scrolls when the pointer is at the screen's edge */
    float edge_pan_speed;
    int wheel_zoom;
    float zoom_step;         /* map camera distance units per wheel notch */
    int drag_rotate;
    float rotate_speed;
    int battle_camera;       /* the wheel and a middle drag move the battle camera (stage 3) */
} PortMouseOptions;
void port_mouse_options(PortMouseOptions* out);

/* ---- injection (scripts and tests) -------------------------------------------------------------------------------------- */

/* Events pushed through Aurora's input router from a synthetic mouse source: they take the same path as a real mouse (the ImGui layer
 * above can capture them, the game layer sees them). The position is in window units (like SDL's mouse coordinates). */
void port_mouse_inject_move(float wx, float wy);
void port_mouse_inject_button(int button /* 1 left, 2 middle, 3 right */, int down);
void port_mouse_inject_wheel(float notches /* positive = away from the user (zoom in) */);
/* The same by fractions of the window (0..1000 across and down): the unit the input script and the autoplay tool use. */
void port_mouse_inject_move_permille(int mx, int my);
/* The same by view-space coordinates (the autoplay tool, the self test). */
void port_mouse_inject_move_view(float vx, float vy);
/* Window size in window units, as the mapping uses it (0 when there is no window yet). */
void port_mouse_window_size(float* w, float* h);

/* ---- self test hooks ---------------------------------------------------------------------------------------------------- */

/* Forgets everything (positions, buttons, budgets). */
void port_mouse_test_reset(void);
/* Number of presses/releases the layer has seen from the router (counts events reaching the layer, to check what the menu captured). */
unsigned port_mouse_test_event_count(void);
/* The overlay the next port_mouse_pad_overlay would add, without consuming anything. */
void port_mouse_test_peek(unsigned short* buttons, signed char* cx, signed char* cy, unsigned char* tl, unsigned char* tr);
/* The main stick part of that overlay (the battle camera's zoom). */
void port_mouse_test_peek_stick(signed char* sx, signed char* sy);
/* The Aurora pointer mode the layer asks for: 0 none, 1 visible, 2 auto-hide, 3 hidden. */
int port_mouse_test_pointer_mode(void);
/* Makes the router re-evaluate which layer captures the mouse (it does so after events; a test that changes ImGui's flag asks). */
void port_mouse_test_reconcile(void);

#ifdef __cplusplus
}
#endif

#endif
