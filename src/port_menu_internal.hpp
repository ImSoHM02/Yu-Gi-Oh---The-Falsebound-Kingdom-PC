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
#include <string>
#include <vector>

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

/* The explanation of the previous item: shown in the panel's footer while the item is under the pointer or has the keyboard or
 * gamepad focus (help_line is the same; help_line_for_row also takes the row's label being hovered). */
void tooltip(const char* text);
void help_line(const char* text);
void help_line_for_row(const char* text, bool row_hovered);
/* The footer's help text of this frame (read once by the footer, which clears it), in player language. */
const char* help_frame_text();
/* Between help_collect_begin and help_collect_end every help text given to help_line (focused or not) is kept, as given (not yet
 * in player language): the footer sizes its help band for the longest help of the view. */
void help_collect_begin();
void help_collect_end();
/* A text the footer sizes its help band for (between help_collect_begin and help_collect_end) without showing it. */
void help_measure(const char* text);
const std::vector<std::string>& help_collected();
/* Player language for text from the settings' definitions or the mod loader (no document references, plurals). */
std::string clean_text(const char* text);
/* A key's name in words ("`" is "Backquote", "none" is "None"). */
void key_words(const char* name, char* out, size_t size);
/* A path with one slash style (the system's). */
std::string display_path(const char* path);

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

/* ---- the look (port_menu_theme.cpp; docs/settings-menu.md "Layout") ------------------------------------------------------------------ */

struct Palette {
    ImVec4 ground, sidebar, card, well, well_hover, well_active, line, text, text2, accent, accent_hover, note;
    ImVec4 border;    /* Edge Grey: popup borders, the resting scrollbar grab */
    ImVec4 on_accent; /* Ink on Blue: text on a filled accent surface */
};
const Palette& pal();
ImU32 u32(const ImVec4& c);

/* The accent (#4C8DFF): only for selection, focus and on-states. */
ImVec4 accent();
/* Amber (#E3B341): restart notes and warnings, as a line of text. */
ImVec4 note_colour();
/* The primary text colour, for a status line that must stand out of the secondary copy. */
ImVec4 strong_colour();

enum FontRole { FONT_BODY, FONT_STRONG, FONT_SMALL, FONT_HEADING, FONT_TITLE, FONT_ICON, FONT_ICON_SMALL, FONT_FIGURE, FONT_COUNT };
ImFont* font(FontRole role);
/* The size a role is drawn at (its atlas size; stretched only while a new menu size settles), for ImDrawList text. */
float font_px(FontRole role);

/* ---- surfaces over the game (the overlays outside the panel: versus, replays, shaders, toasts; docs/settings-menu.md "Overlays") ---- */

/* A surface over the running game is the panel's ground or a card at this alpha (the toasts'), with no border and no shadow. */
constexpr float kOverlayAlpha = 0.96f;
/* What a modal dims behind it: black at this alpha. */
constexpr float kScrimAlpha = 0.45f;
ImU32 u32a(const ImVec4& c, float alpha); /* a palette colour with its alpha multiplied */
ImVec2 text_size(FontRole role, const char* text, float wrap_w = 0.0f);
void draw_text(ImDrawList* dl, FontRole role, ImVec2 pos, ImU32 col, const char* text);
/* `text` wrapped to `width`, each line centred on `cx` (align 0.5), or from `x` (0) or to `x` (1); returns the height drawn. With dl
 * null it only measures. */
float draw_text_wrapped(ImDrawList* dl, FontRole role, float x, float y, float width, float align, ImU32 col, const char* text);
/* Text from the versus core or a replay file in the menu's spelling: a score "2-0" or "2 - 0" becomes "2–0" (an en dash, no spaces),
 * doubled spaces become one, "..." becomes "…". Not for dates. */
std::string score_text(const char* text);
/* The device the player used last (the gamepad, or the keyboard and mouse), followed every frame by theme_sync. */
bool input_is_pad();
/* One prompt as the footer draws it: a key glyph (Heading type on a round Well Pressed pill) and its words (Small, Quiet Grey), its
 * left edge at x and its glyph centred on cy; returns its width. With dl null it only measures. */
float draw_prompt(ImDrawList* dl, float x, float cy, const char* glyph, const char* words);
/* The top-left corner's stack (beside the panel when it is open): the replay HUD, then the fast-forward indicator under it. The y
 * where the next card goes, reset to 12 px every frame by theme_sync; a card drawn there moves it below itself. */
float& overlay_corner_y();
/* A 4 px round track (Well Pressed) filled to `frac` in Quiet Grey: the time left, a progress count. */
void draw_progress(ImDrawList* dl, ImVec2 p0, float width, float frac, float alpha = 1.0f);

enum Icon {
    ICON_GRAPHICS, ICON_AUDIO, ICON_CONTROLS, ICON_ENHANCEMENTS, ICON_CHEATS, ICON_MODS, ICON_VERSUS, ICON_DEVELOPER, ICON_HELP,
    ICON_SEARCH, ICON_CHEVRON_DOWN, ICON_CHEVRON_UP, ICON_CHEVRON_RIGHT, ICON_CLOSE, ICON_CHECK, ICON_RESET, ICON_COUNT,
};
/* A Lucide icon centred on `center` (small: the 16 px set, else 20 px at 100%). */
void draw_icon(ImDrawList* dl, Icon icon, ImVec2 center, ImU32 col, bool small = false);
float icon_size(bool small);

/* The fonts and the style: built at start (imgui_init), the style follows ui_scale() every frame, the atlas is rebuilt at the exact
 * pixel size once a new size has settled (called after aurora_end_frame, when the atlas is not locked). */
void theme_init(float window_height, float density);
void theme_sync();
void theme_frame_end();
float fonts_built_scale();

/* A tab's content: section() starts a card (one per section) inside it; `width` is the cards' width. */
void begin_tab_content(int tab, float width);
void end_tab_content();
/* The section heading (and card) inside a tab. */
void section(const char* title);
const char* current_section();

/* A row with a secondary line under its label (`hint`, in `hint_col`: a key hint, "set for this run by...", a restart note). */
bool row_label_ex(const char* text, const char* hint, ImVec4 hint_col);
/* The next row's control is a switch: its label may use more of the row. */
void row_next_switch();
/* The row row_label started is taller than its label (a wrapped value): it ends at `y`. */
void row_extend_to(float y);
/* The next row's control: its natural width and the narrowest it can be (a select: its widest choice, row_select_width). */
void row_next_control(float natural, float min_w);
float row_select_width(const char* const* names, int count = -1);
/* After the control of a row: draws the focus ring around the whole row when the control has the keyboard or gamepad focus. */
void row_focus_ring();
/* The next row is a setting's (row_label_ex keeps room for its marker after the label); `changed`: it differs from its default and
 * shows the marker, a dot in the secondary colour. */
void row_next_marker(bool changed);
/* After a setting row's control and its focus ring (end_row): draws the marker of a changed row; while the row is under the pointer
 * (or `control_focused` with the mouse) the marker becomes a small reset button. True when that was clicked. */
bool row_marker(const char* str_id, bool control_focused);
/* What the focused control offers this frame, for the footer's prompts (set by the widgets, cleared by the panel every frame). */
struct FocusOffer {
    bool change = false; /* a select or a slider: Left and Right change it */
    bool reset = false;  /* a changed setting row: Y or Delete resets it */
};
FocusOffer& focus_offer();
/* The menu's sounds (port_menu_sound.h): a widget's own sound for what it just did, which takes the place of the panel's general
 * ones (focus moved, an item activated) for this frame; ui_sound_claim() takes it without a sound (a slider grabbed). */
void ui_sound(int kind);
void ui_sound_claim();
void show_tooltip(const char* text);

/* Copy inside a card, wrapped: secondary, amber note, primary. */
void paragraph(const char* fmt, ...);
void note(const char* fmt, ...);
void strong(const char* fmt, ...);
void bullet(const char* fmt, ...); /* a bullet and wrapped text */

/* Controls of the menu's own design (the same in every category). The *_widget forms draw at the cursor with the width set by
 * SetNextItemWidth / row_label; checkbox, slider_int and combo take an ImGui-style "Label##id" and make it a row (a "##id" only label
 * draws the control alone, in a row row_label started or in a table cell). */
bool toggle(const char* str_id, bool* v);
bool slider_int_widget(const char* str_id, int* v, int vmin, int vmax, const char* format, int step = 1);
bool slider_float_widget(const char* str_id, float* v, float vmin, float vmax, const char* format, float step = 0.0f);
bool begin_combo(const char* str_id, const char* preview); /* then combo_item()s and ImGui::EndCombo() */
bool combo_item(const char* label, bool selected);
/* After a begin_combo block: Left or Right on the focused (closed) select steps to the previous or next of its `count` choices and
 * applies it at once, as picking it from the list does; it stops at the ends. Returns the new index (`cur` when nothing changed)
 * and plays the change sound when it moved. */
int combo_step(int cur, int count);
bool combo_widget(const char* str_id, int* cur, const char* const items[], int count);
bool checkbox(const char* label, bool* v);
bool slider_int(const char* label, int* v, int vmin, int vmax, const char* format = "%d");
bool combo(const char* label, int* cur, const char* const items[], int count);
bool icon_button(const char* str_id, Icon icon);
/* A small on/off button that shows its label (a grid of choices: the versus arenas); accent when on. */
bool chip(const char* label, bool* v);
/* BeginTable and EndTable for a table inside a card (the cells do not wrap at the card edge by default). */
bool begin_table(const char* str_id, int columns, ImGuiTableFlags flags = 0);
void end_table();
/* Instead of ImGui::SameLine() before a button: the button stays on this line when it fits, else it starts the next one. */
void flow(const char* next_button_label);

/* ---- the panel (port_menu_shell.cpp) ------------------------------------------------------------------------------------------------- */

/* Draws the panel docked at the left (sidebar, search, the category's cards, footer) with its slide. */
void draw_shell();
/* The right edge of the panel on the screen (0 when it is not shown), for the overlays that move aside. */
float shell_right_edge();
/* port_menu_set_open: the slide (animated only when the player toggled the menu) and where the navigation starts. */
void shell_opened(bool animate);
void shell_closed(bool animate);
/* --menu-script search=<text>: the search field holds <text>. */
void shell_set_search(const char* text);
/* The search index: rows record their label while a tab is drawn (also by the index pass over every tab). */
void search_begin_tab(int tab);
void search_end_tab();
void search_set_section(const char* title);
void search_card_begin(const char* title);
void search_record(const char* label, const char* label_end);
/* True while the search index pass draws the tabs off screen (tabs' code that must not act then can check it). */
bool search_indexing();
/* After a setting row's control (end_row): a search result that named this row puts the focus on the control. */
void search_row_done();

/* ---- port_menu.cpp ------------------------------------------------------------------------------------------------------------------- */

/* Shows or hides the menu; `animate`: the panel slides (the player's own toggle: F1, Back held, Esc or B). */
void set_open(bool open, bool animate);
/* The secondary line under the label of the next setting_* row (a key hint such as "Alt+Enter or F11"). */
void next_row_hint(const char* text);
/* A label at the left and a value at the right end of a row. */
void row_value(const char* label, const char* fmt, ...);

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
