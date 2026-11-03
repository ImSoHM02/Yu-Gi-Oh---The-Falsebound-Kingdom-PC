/*
 * Shared pieces of the settings menu's C++ files (port_menu.cpp, port_menu_controls.cpp, port_menu_dev.cpp). Not for other
 * modules: they use port_menu.h.
 *
 * How to add an option (the pattern later features follow):
 *   1. Register the setting where it belongs (a PortSettingDef in the module that applies it, defined from a
 *      *_define_settings() called in pc_main.c before the settings file is read). Give it a label and a help line; set
 *      PORT_SETTING_RESTART when it is only read at start-up.
 *   2. In the tab function below, call the widget for its kind: menu::setting_bool("key"), setting_enum, setting_int,
 *      setting_float. The widget shows the label and help from the definition, greys itself out (with a tooltip) when a
 *      flag or PORT_* variable forces the value for this run, offers "reset to default" on right click and marks a
 *      pending restart.
 *   3. Apply the value in the owning module when port_settings_generation() changes (the display, audio and input modules
 *      all do). The menu never applies anything itself.
 */
#ifndef PORT_MENU_INTERNAL_HPP
#define PORT_MENU_INTERNAL_HPP

#include <imgui.h>

#include <cstdint>

namespace menu {

enum Tab {
    TAB_GRAPHICS,
    TAB_AUDIO,
    TAB_CONTROLS,
    TAB_ENHANCEMENTS,
    TAB_CHEATS,
    TAB_MODS,
    TAB_VERSUS,
    TAB_DEVELOPER,
    TAB_HELP,
    TAB_COUNT,
};

extern const char* const kTabNames[TAB_COUNT]; /* "Graphics" ... */
extern const char* const kTabIds[TAB_COUNT];   /* "graphics" ... (the --menu-script names) */

/* ---- widgets over the settings store (port_menu.cpp) ---------------------------------------------------------- */

/* Each draws the setting `key` with the label of its definition (or `label`), writes a change through the store's setters and
 * returns true when the value changed this frame. */
bool setting_bool(const char* key, const char* label = nullptr);
bool setting_enum(const char* key, const char* label = nullptr);
bool setting_int(const char* key, const char* label = nullptr, const char* format = "%d");
bool setting_float(const char* key, const char* label = nullptr, const char* format = "%.2f", float display_scale = 1.0f);

/* The tooltip of the previous item. */
void tooltip(const char* text);

/* A row of a tab: draws the label at the left and moves to the column where the widget goes (and sets its width). Returns
 * whether the label is hovered. The setting_* widgets do this themselves; custom rows call it first. */
bool row_label(const char* text);

/* The size of the menu's elements relative to the 13 px design size, from the window size and the user's menu.scale. */
float ui_scale();

/* A tab the program opened by itself (port_menu_open_tab: the versus lobby's screens) takes the keyboard and gamepad navigation,
 * so that Enter or A presses its main button without first moving the frame there. The tab calls this right after each candidate
 * item, the main one first: the first call of a pending request puts the navigation frame on that item (`what` names it in the
 * log) and returns true. A tab that calls it for no item gets the navigation on its first item on the next frame. Tabs the player
 * opens (a click, F1) are left as they were. */
bool take_open_focus(const char* what);

/* A short message at the bottom of the screen. */
void toast(const char* fmt, ...);
/* A toast shown for `seconds` from its first drawn frame (port_menu_notice). */
void notice(const char* text, int seconds);

/* A section heading inside a tab. */
void section(const char* title);

/* Accent colour of the theme. */
ImVec4 accent();

/* ---- tabs ----------------------------------------------------------------------------------------------------- */

void draw_graphics_tab();     /* port_menu.cpp */
void draw_audio_tab();        /* port_menu.cpp */
void draw_enhancements_tab(); /* port_menu.cpp */
void draw_cheats_tab();       /* port_menu_cheats.cpp */
void draw_mods_tab();         /* port_menu_mods.cpp */
void draw_help_tab();         /* port_menu.cpp */
void draw_controls_tab();     /* port_menu_controls.cpp */
void draw_developer_tab();    /* port_menu_dev.cpp */
void draw_versus_tab();       /* port_menu_versus.cpp: online versus (docs/versus-online.md) */
void draw_versus_overlays();  /* port_menu_versus.cpp: "Waiting for", "is choosing", the top-side banner, over the game */
void draw_versus_view_settings(); /* port_vs_view_ui.cpp (OV6): the Versus tab's View section */

/* ---- controls: rebinding capture (port_menu_controls.cpp) ----------------------------------------------------- */

/* Starts waiting for the next key, mouse button, gamepad button or axis movement; the result goes to the binding of `slot`
 * (keyboard: a key or mouse button, otherwise a gamepad input). slot == kMenuKeySlot rebinds the menu's own toggle key. Esc
 * cancels. */
constexpr int kMenuKeySlot = -2;
void controls_begin_capture(int slot, bool keyboard);
void controls_cancel_capture();
bool controls_capturing();
/* Once per frame (before drawing): re-arms a capture after a wrong kind of input, times out. */
void controls_frame();
/* The scancode of the menu's toggle key (setting menu.toggle_key), 0 (SDL_SCANCODE_UNKNOWN) if none. */
int toggle_scancode();
/* The fast-forward key and gamepad button are rebound with the same capture (port_fastfwd.c, settings ff.key and ff.pad). */
constexpr int kFastForwardSlot = -3;

/* ---- cheats (port_menu_cheats.cpp) ---------------------------------------------------------------------------------- */

/* One op of --menu-script's cheat=<op> (see port_menu_cheats.cpp for the list). With run false only the text is checked. Returns 0, or
 * -1 with a message in err. */
int cheats_script_op(const char* text, bool run, char* err, int errlen);

/* ---- the online versus game check's test (port_menu_versus_check.cpp) ---------------------------------------------------- */
/* --menu-script vscheck=<case>: builds this game's check and shows it against simulated case <case> (0 = the same game). */
int versus_check_script_op(const char* arg, bool run, char* err, int errlen);
void draw_versus_check_section(); /* inside the Developer tab */
/* ---- developer (port_menu_dev.cpp) ---------------------------------------------------------------------------- */

void dev_frame_begin(int game_frame);
void dev_frame_end();
void dev_draw_overlay(); /* the frame-rate overlay if dev.overlay is on */
void dev_draw_route_view(); /* the enemy routes over the map if dev.route_view is on (port_enemy_routes.h) */
void draw_flight_section(); /* the flight recorder's controls (port_menu_flight.cpp), drawn inside the Developer tab */
void dev_request_screenshot();
/* Once per drawn frame, before the menu is drawn: carries out a pending screenshot. */
void dev_frame_hook(int game_frame);
/* The menu, the overlay and the toasts step aside for the frames around a screenshot so that they are not in the picture. */
bool dev_hide_menu_for_shot();

/* ---- state shared between the files --------------------------------------------------------------------------- */

struct Shared {
    bool open = false;      /* the menu bar is up */
    bool panel = true;      /* the settings window is up (while the bar is) */
    int tab = TAB_GRAPHICS;
    int request_tab = -1;   /* select this tab on the next draw */
    float request_scroll = -1.0f; /* scroll the open tab's content to this height on the next draw (--menu-script scroll=) */
    int request_focus = -1; /* port_menu_open_tab opened this tab: its main item takes the navigation (take_open_focus) */
    int request_focus_frame = -1; /* ImGui's frame of the request: a button that changes the screen asks in the middle of a draw */
    bool focus_first = false; /* the tab named no main item: the navigation goes to its first item on the next draw */
    int game_frame = 0;
};
Shared& shared();

} // namespace menu

#endif
