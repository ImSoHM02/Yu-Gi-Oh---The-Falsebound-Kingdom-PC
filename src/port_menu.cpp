/*
 * The in-game settings menu: frame integration, theme, widgets over the settings store, and the Graphics, Audio,
 * Enhancements, Mods and Help tabs. The Controls tab is port_menu_controls.cpp, the Developer tab port_menu_dev.cpp.
 * See port_menu.h and docs/settings-menu.md.
 */
#include "port_menu.h"
#include "crash_handler.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_timer.h>
#include <SDL3/SDL_video.h>
#include <aurora/aurora.h>
#include <aurora/event.h>
#include <imgui.h>
#include <imgui_internal.h> /* FocusWindow, SetFocusID: what a click on an item does (take_open_focus) */

#include "../include/port_audio.h" /* not on this library's include path: port/include also holds the decomp's header shims */
#include "port_card.h"
#include "port_cheats.h"
#include "port_debug_menu.h"
#include "port_debug.h"
#include "port_disc.h"
#include "port_display.h"
#include "port_dol_data.h"
#include "port_fastfwd.h"
#include "port_input.h"
#include "port_menu_internal.hpp"
#include "port_menu_sound.h"
#include "port_mods.h"
#include "port_paths.h"
#include "port_settings.h"
#include "port_shadermsg.h"
#include "port_versus.h"
#include "port_vs_cam.h"
#include "port_vs_online.h"
#include "port_vs_view.h"
#include "port_vs_replay.h"
#include "port_cardjump.h"
#include "port_mouse.h"

extern "C" void AuroraGetRenderSize(uint32_t* width, uint32_t* height); /* dolphin/gx/GXAurora.h: the content framebuffer */

#if __has_include("port_version.h")
#include "port_version.h"
#endif
#ifndef PORT_VERSION_STRING
#define PORT_VERSION_STRING "unknown"
#endif

namespace menu {

const char* const kTabNames[TAB_COUNT] = { "Graphics", "Audio", "Controls", "Enhancements", "Cheats", "Mods", "Versus", "Developer", "Help" };
const char* const kTabIds[TAB_COUNT] = { "graphics", "audio", "controls", "enhancements", "cheats", "mods", "versus", "developer", "help" };

namespace {

Shared g_shared;
bool g_ready;             /* the ImGui context exists and the menu was initialised */
const char* g_next_hint;  /* next_row_hint: the secondary line of the next setting row */

struct Toast {
    std::string text;
    uint64_t expires_ns;  /* 0: not drawn yet, the clock starts at the first frame that shows it (notice) */
    uint64_t duration_ns;
};
std::vector<Toast> g_toasts;

std::vector<std::pair<std::string, std::string>> g_startup_values; /* settings with PORT_SETTING_RESTART: value at start */

uint64_t now_ns()
{
    return SDL_GetTicksNS();
}

std::string value_text(const PortSettingDef* d)
{
    char buf[64];

    switch (d->kind) {
    case PORT_SETTING_FLOAT:
        snprintf(buf, sizeof(buf), "%g", (double)port_settings_get_float(d->key));
        return buf;
    case PORT_SETTING_STRING:
        return port_settings_get_string(d->key);
    default:
        snprintf(buf, sizeof(buf), "%d", port_settings_get_int(d->key));
        return buf;
    }
}

bool restart_pending(const PortSettingDef* d)
{
    if ((d->flags & PORT_SETTING_RESTART) == 0) {
        return false;
    }
    for (const auto& kv : g_startup_values) {
        if (kv.first == d->key) {
            return kv.second != value_text(d);
        }
    }
    return false;
}

} // namespace

Shared& shared()
{
    return g_shared;
}

void next_row_hint(const char* text)
{
    g_next_hint = text;
}

/* A label at the left and a value at the right end of the row (the Help category's facts). */
void row_value(const char* label, const char* fmt, ...)
{
    char buf[1100];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    const ImVec2 ts = ImGui::CalcTextSize(buf);

    /* the value's natural width is its text; it may be narrower (it then wraps, never cut) down to about six ems */
    row_next_control(ts.x, std::min(ts.x, ImGui::GetFontSize() * 6.0f));
    row_label_ex(label, g_next_hint, pal().text2); /* next_row_hint: a line under the label */
    g_next_hint = nullptr;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::CalcItemWidth();
    const float fh = ImGui::GetFrameHeight();
    ImDrawList* dl = ImGui::GetWindowDrawList();

    if (ts.x <= w + 0.5f) {
        ImGui::Dummy(ImVec2(w, fh));
        dl->AddText(ImVec2(p.x + w - ts.x, p.y + (fh - ts.y) * 0.5f), u32(pal().text2), buf); /* one line, right-aligned */
    } else {
        const ImVec2 ws = ImGui::CalcTextSize(buf, nullptr, false, w);
        const float y = p.y + (fh - ImGui::GetFontSize()) * 0.5f;

        ImGui::Dummy(ImVec2(w, std::max(fh, ws.y)));
        dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(p.x, y), u32(pal().text2), buf, nullptr, w); /* wrapped in its column */
        row_extend_to(y + ws.y + 10.0f * ui_scale());
    }
}

/* ---- widgets over the settings store ---------------------------------------------------------------------------- */

namespace {

/* How a choice of an enum setting is shown: the stored names are the settings file's (lowercase, short); the menu shows words. */
void enum_display(const char* key, const char* name, char* out, size_t size)
{
    static const struct {
        const char* key;
        const char* name;
        const char* text;
    } k[] = {
        { "display.hud_anchor", "edges", "At the edges" },
        { "display.hud_anchor", "center", "In the middle" },
        { "graphics.resolution", "window", "Match the window" },
        { "graphics.resolution", "1x", "1x (640 \xC3\x97 480)" },
        { "graphics.resolution", "2x", "2x (1280 \xC3\x97 960)" },
        { "graphics.resolution", "3x", "3x (1920 \xC3\x97 1440)" },
        { "graphics.resolution", "4x", "4x (2560 \xC3\x97 1920)" },
        { "graphics.backend", "auto", "Automatic" },
        { "graphics.backend", "d3d12", "Direct3D 12" },
        { "graphics.backend", "vulkan", "Vulkan" },
        { "graphics.backend", "d3d11", "Direct3D 11" },
        { "graphics.fps", "30", "30 (the original)" },
        { "graphics.fps", "display", "Match the display" },
        { "effects.mode", "c", "On" },
        { "effects.mode", "stub", "Off" },
    };

    for (const auto& e : k) {
        if (strcmp(e.key, key) == 0 && strcmp(e.name, name) == 0) {
            snprintf(out, size, "%s", e.text);
            return;
        }
    }
    snprintf(out, size, "%s", name);
    bool word = true;

    for (const char* c = name; *c != '\0'; c++) {
        word &= (*c >= 'a' && *c <= 'z') || *c == '_';
    }
    if (word && out[0] != '\0') {
        for (char* c = out; *c != '\0'; c++) {
            *c = *c == '_' ? ' ' : *c;
        }
        out[0] = (char)(out[0] - 'a' + 'A'); /* "bilinear" -> "Bilinear", "a" -> "A" */
    }
}

/* The footer's help for a setting, in the player's words (the definitions' own help is written for the settings file). A setting not
 * listed shows its definition's help, cleaned (clean_text). */
const char* player_help(const char* key)
{
    static const struct {
        const char* key;
        const char* text;
    } k[] = {
        { "display.aspect", "4:3 shows the picture as on the console. Wide fills a widescreen with the game's own wider view. Stretch pulls the 4:3 picture to the window's shape." },
        { "display.hud_anchor", "In widescreen, the HUD can sit at the screen's edges or stay in the middle 4:3 area." },
        { "display.fullscreen", "Fills the whole screen. Alt+Enter or F11 switches it while you play." },
        { "display.remember_window", "Opens the game next time with the window's size and place from when you quit." },
        { "graphics.resolution", "Match the window draws at the window's size. 1x to 4x draw at a fixed multiple of the console's picture: a sharper or softer look, and less work for a slow graphics card." },
        { "graphics.filter", "How a fixed internal resolution is scaled to the window: Bilinear is softer, Area keeps more detail." },
        { "graphics.vsync", "Waits for the display before each new picture, which avoids tearing. Always on in fullscreen." },
        { "graphics.msaa", "Smooths jagged edges. Higher costs more graphics power." },
        { "graphics.backend", "Which graphics system draws the game. Automatic picks the best one that starts; change it only if the game does not start or draws wrongly." },
        { "graphics.shader_message", "Shows a small progress note in a corner while the graphics card prepares new effects for the first time." },
        { "menu.scale", "The size of this menu. Its size also follows the window's height." },
        { "audio.master", "The volume of everything the game plays." },
        { "audio.music", "The volume of the music: the title, map and battle music and the fanfares." },
        { "audio.sfx", "The volume of the sound effects: menu sounds, attacks, hits and monster cries." },
        { "audio.mute", "Silences the game. The volume levels stay as they are." },
        { "audio.menu_sounds", "This menu plays the game's own cursor, confirm and back sounds as you use it, at the volume of the sound effects." },
        { "graphics.fps", "How many pictures a second the game shows. The game itself always runs at its original 30 steps a second; Match the display follows your monitor." },
        { "graphics.interpolation", "Above 30 frames a second, smooths the movement between the game's steps, one step (33 ms) behind the game. Off repeats each step instead." },
        { "effects.mode", "On plays the attack and magic effects as on the console; one not available yet ends at once, without picture or hit sound. Off ends them all." },
        { "menu.block_input", "While this menu is open, the game does not react to the keyboard or the gamepad." },
        { "menu.gamepad_open", "Hold the gamepad's Back button for a second to show or hide this menu." },
        { "ff.speed", "How much faster the game runs while you hold the fast-forward key or button." },
        { "ff.indicator", "Shows a small note in a corner while fast forward is on." },
        { "input.card_jumps", "Quick jumps in the monster grid with Page Up, Page Down, Home, End and typed numbers." },
        { "input.deadzone", "How far the main stick must move before the game reacts." },
        { "input.deadzone_c", "How far the C-stick must move before the game reacts." },
        { "input.deadzone_gc", "The main stick's dead zone for a GameCube controller." },
        { "input.deadzone_gc_c", "The C-stick's dead zone for a GameCube controller." },
        { "mouse.enabled", "Lets you play with the mouse: it moves the map cursor, picks menu items and its buttons press pad buttons. Not every screen follows it yet." },
        { "mouse.cursor", "Show keeps the pointer visible, Auto hides it after two seconds without moving, Hide never shows it over the game." },
        { "mouse.left", "The pad button a left click presses." },
        { "mouse.right", "The pad button a right click presses." },
        { "mouse.middle", "The pad button a middle click presses. Holding it and moving turns the camera instead." },
        { "mouse.x1", "The pad button the first side button presses." },
        { "mouse.x2", "The pad button the second side button presses." },
        { "mouse.hover_select", "In menus, the item under the pointer is selected; a click confirms it." },
        { "mouse.edge_pan", "The map scrolls while the pointer is near the window's edge." },
        { "mouse.edge_pan_speed", "How fast the map scrolls at the edge. 1 is about the main stick at full tilt." },
        { "mouse.wheel_zoom", "The wheel moves the map camera in and out." },
        { "mouse.zoom_step", "How far one notch of the wheel moves the map camera." },
        { "mouse.drag_rotate", "Holding the middle button and moving turns the map camera and the monster in Team Make Up." },
        { "mouse.rotate_speed", "How fast the camera turns while you drag." },
        { "mouse.battle_camera", "In battle, the wheel and a middle drag move the camera." },
        { "mods.enabled", "Loads the mods from the mods folder. Off plays the game as on the disc." },
        { "versus.name", "The name the other player sees." },
        { "versus.delay", "How long a press waits before it acts, the same on both sides. Auto picks it from the connection." },
        { "versus.upnp", "When you host, asks your router to open the port. Leave it off on a VPN or when you opened the port yourself." },
        { "versus.port", "The network port the host waits on. Open it on your router, or use a VPN." },
        { "versus.replays_kept", "How many recent matches are kept as replays. Saved replays are never deleted." },
        { "versus.bottom_side", "As the guest, shows your own side at the bottom of the battle screen, as the host sees theirs." },
        { "versus.mirror", "As the guest, turns the arena so that your side is in front." },
        { "versus.free_camera", "Hold Z and move the C-stick to look around the battle, L and R to zoom. Only your own screen moves." },
    };

    for (const auto& e : k) {
        if (strcmp(e.key, key) == 0) {
            return e.text;
        }
    }
    return nullptr;
}

struct Row {
    const PortSettingDef* def = nullptr;
    bool forced = false;
    bool changed = false; /* differs from its default (never for a forced row: it offers no reset) */
    bool label_hovered = false;
    const char* format = nullptr; /* a number's format as the row shows it (setting_int, setting_float) */
    float display_scale = 1.0f;
    char id[128];
};

/* Whether a setting's value differs from its definition's default. */
bool at_default(const PortSettingDef* d)
{
    switch (d->kind) {
    case PORT_SETTING_FLOAT:
        return std::fabs(port_settings_get_float(d->key) - d->def_float) < 1e-6f;
    case PORT_SETTING_STRING:
        return strcmp(port_settings_get_string(d->key), d->def_string != nullptr ? d->def_string : "") == 0;
    default:
        return port_settings_get_int(d->key) == d->def_int;
    }
}

/* The default as the row shows its value ("On", "Direct3D 12", "100%"), for the footer's help of a changed row. */
std::string default_words(const Row& r)
{
    const PortSettingDef* d = r.def;
    char buf[128] = "";

    switch (d->kind) {
    case PORT_SETTING_BOOL:
        return d->def_int != 0 ? "On" : "Off";
    case PORT_SETTING_ENUM:
        if (d->names != nullptr && d->def_int >= 0) {
            enum_display(d->key, d->names[d->def_int], buf, sizeof(buf));
        }
        return buf;
    case PORT_SETTING_INT:
        snprintf(buf, sizeof(buf), r.format != nullptr ? r.format : "%d", d->def_int);
        return buf;
    case PORT_SETTING_FLOAT:
        snprintf(buf, sizeof(buf), r.format != nullptr ? r.format : "%g", (double)(d->def_float * r.display_scale));
        return buf;
    default:
        return d->def_string != nullptr && d->def_string[0] != '\0' ? d->def_string : "empty";
    }
}

bool begin_row(const char* key, const char* label, Row& r)
{
    const char* hint = g_next_hint;
    char line[160] = "";
    ImVec4 hint_col = pal().text2;

    g_next_hint = nullptr;
    r.def = port_settings_find(key);
    if (r.def == nullptr) {
        ImGui::TextDisabled("(setting %s is not registered)", key);
        return false;
    }
    r.forced = port_settings_overridden(key) != 0;
    r.changed = !r.forced && !at_default(r.def);
    row_next_marker(r.changed);
    snprintf(r.id, sizeof(r.id), "##%s", key);
    if (r.forced) {
        snprintf(line, sizeof(line), "Set for this run by how the game was started");
        hint = line;
        ImGui::BeginDisabled();
    } else if (restart_pending(r.def)) {
        hint = "Restart the game to apply";
        hint_col = note_colour();
    }
    r.label_hovered = row_label_ex(label != nullptr ? label : r.def->label, hint, hint_col);
    return true;
}

void end_row(const Row& r)
{
    ImGuiContext& g = *GImGui;
    const PortSettingDef* d = r.def;
    const char* ph = player_help(d->key);
    std::string tip = ph != nullptr ? ph : (d->help != nullptr ? d->help : "");
    const bool focused = ImGui::IsItemFocused(); /* the control (the last item) */
    row_focus_ring();
    search_row_done();
    if (r.forced) {
        tip += tip.empty() ? "" : " ";
        tip += "This run keeps the value the game was started with; your saved setting is not changed.";
    } else if ((d->flags & PORT_SETTING_RESTART) != 0) {
        tip += tip.empty() ? "" : " ";
        tip += "A change applies the next time the game starts.";
    }
    if (r.changed) {
        tip += tip.empty() ? "" : " ";
        tip += "Changed from the default, " + default_words(r) + ".";
    } else if (!r.forced) {
        /* the footer's help band is sized for this row's help once it is changed: a change does not grow the band */
        help_measure((tip + (tip.empty() ? "" : " ") + "Changed from the default, " + default_words(r) + ".").c_str());
    }
    help_line_for_row(tip.c_str(), r.label_hovered); /* the footer's help line */
    if (r.forced) {
        ImGui::EndDisabled();
    }
    if (!r.forced && ImGui::BeginPopupContextItem()) {
        if (ImGui::MenuItem("Reset to default")) {
            port_settings_reset(d->key);
        }
        ImGui::EndPopup();
    }
    if (r.forced) {
        return;
    }
    /* Reset to default: the marker's button for the mouse; Delete and the pad's Y on the focused row (Y is the menu's own here, so
     * it does not also press the control as ImGui's "input" button) */
    bool reset = false;

    if (focused) {
        const ImGuiID owner = g.LastItemData.ID;

        ImGui::SetKeyOwner(ImGuiKey_GamepadFaceUp, owner);
        const bool pressed = (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceUp, ImGuiInputFlags_None, owner) ||
                              ImGui::IsKeyPressed(ImGuiKey_Delete, false)) &&
                             g.ActiveId == 0 && !g.IO.WantTextInput && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);

        if (pressed) {
            if (r.changed) {
                reset = true;
            } else {
                ui_sound(PORT_MENU_SOUND_ERROR); /* already the default */
            }
        }
        focus_offer().reset = r.changed;
    }
    if (r.changed) {
        char bid[140];

        snprintf(bid, sizeof(bid), "%s##reset", r.id);
        if (row_marker(bid, focused)) {
            reset = true;
        }
        if (g.LastItemData.ID == ImGui::GetID(bid)) { /* the button is up (not only the dot) */
            tooltip(("Reset to the default, " + default_words(r) + ".").c_str());
        }
    }
    if (reset) {
        port_settings_reset(d->key);
        ui_sound(PORT_MENU_SOUND_DECIDE);
        printf("[menu] %s reset to its default\n", d->key);
    }
}

} // namespace

bool setting_bool(const char* key, const char* label)
{
    Row r;
    bool changed = false;

    row_next_switch();
    if (!begin_row(key, label, r)) {
        return false;
    }
    bool v = port_settings_get_int(key) != 0;

    if (toggle(r.id, &v)) {
        port_settings_set_int(key, v ? 1 : 0);
        changed = true;
    }
    end_row(r);
    return changed;
}

bool setting_enum(const char* key, const char* label)
{
    Row r;
    bool changed = false;

    {
        /* the select's natural width: its widest choice as shown */
        const PortSettingDef* d = port_settings_find(key);
        float w = 0.0f;

        for (int i = 0; d != nullptr && d->names != nullptr && d->names[i] != nullptr; i++) {
            char item[96];

            enum_display(key, d->names[i], item, sizeof(item));
            const char* one[1] = { item };

            w = std::max(w, row_select_width(one, 1));
        }
        if (w > 0.0f) {
            row_next_control(w, w);
        }
    }
    if (!begin_row(key, label, r)) {
        return false;
    }
    int cur = port_settings_get_int(key);
    const char* const* names = r.def->names;
    char preview[96] = "";

    if (names != nullptr && cur >= 0) {
        enum_display(key, names[cur], preview, sizeof(preview));
    }
    if (begin_combo(r.id, preview)) {
        for (int i = 0; names != nullptr && names[i] != nullptr; i++) {
            char item[96];

            enum_display(key, names[i], item, sizeof(item));
            ImGui::PushID(i);
            if (combo_item(item, i == cur)) {
                port_settings_set_int(key, i);
                changed = true;
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    {
        /* Left and Right on the focused select: the previous or next choice, applied at once (a restart-only setting changes the
         * value for the next start, as a pick from the list does) */
        int n = 0;

        while (names != nullptr && names[n] != nullptr) {
            n++;
        }
        const int next = combo_step(cur, n);

        if (next != cur) {
            port_settings_set_int(key, next);
            changed = true;
        }
    }
    end_row(r);
    return changed;
}

bool setting_int(const char* key, const char* label, const char* format)
{
    Row r;
    bool changed = false;

    row_next_control(180.0f * ui_scale(), 110.0f * ui_scale()); /* a slider: 180 design px, down to 110 for its label */
    if (!begin_row(key, label, r)) {
        return false;
    }
    int v = port_settings_get_int(key);
    const int range = r.def->max - r.def->min;

    r.format = format;

    if (slider_int_widget(r.id, &v, r.def->min, r.def->max, format, range > 200 ? std::max(1, range / 100) : 1)) {
        changed = port_settings_set_int(key, v) != 0;
    }
    end_row(r);
    return changed;
}

bool setting_float(const char* key, const char* label, const char* format, float display_scale)
{
    Row r;
    bool changed = false;

    row_next_control(180.0f * ui_scale(), 110.0f * ui_scale());
    if (!begin_row(key, label, r)) {
        return false;
    }
    float v = port_settings_get_float(key) * display_scale;

    r.format = format;
    r.display_scale = display_scale;
    const float lo = r.def->fmin * display_scale, hi = r.def->fmax * display_scale;
    /* a percentage moves 5 at a time from the keyboard or gamepad, anything else a fiftieth of its range */
    const float step = display_scale == 100.0f ? 5.0f : (hi - lo) / 50.0f;

    if (slider_float_widget(r.id, &v, lo, hi, format, step)) {
        changed = port_settings_set_float(key, v / display_scale) != 0;
    }
    end_row(r);
    return changed;
}

/* At most 4 toasts: the oldest short one goes first, so that a start-up notice is not pushed out before it was read. */
void trim_toasts()
{
    while (g_toasts.size() > 4) {
        auto it = std::find_if(g_toasts.begin(), g_toasts.end(), [](const Toast& t) { return t.duration_ns <= 3500000000ull; });
        g_toasts.erase(it != g_toasts.end() ? it : g_toasts.begin());
    }
}

void toast(const char* fmt, ...)
{
    char buf[300];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    g_toasts.push_back({ buf, now_ns() + 3500000000ull, 3500000000ull });
    trim_toasts();
    printf("[menu] %s\n", buf);
}

void notice(const char* text, int seconds)
{
    std::string line(text);

    g_toasts.push_back({ text, 0, (uint64_t)(seconds > 0 ? seconds : 1) * 1000000000ull });
    trim_toasts();
    std::replace(line.begin(), line.end(), '\n', ' '); /* one line in the log */
    printf("[menu] notice: %s\n", line.c_str());
}
/* ---- Graphics ------------------------------------------------------------------------------------------------ */

namespace {

struct Preset {
    int w, h;
};
constexpr Preset kPresets[] = {
    { 640, 480 }, { 800, 600 }, { 960, 720 }, { 1280, 960 }, { 1280, 720 }, { 1600, 900 }, { 1920, 1080 }, { 2560, 1440 },
};

void window_size_controls()
{
    int w = port_settings_get_int("display.width");
    int h = port_settings_get_int("display.height");
    bool fullscreen = port_settings_get_int("display.fullscreen") != 0;
    bool forced = port_settings_overridden("display.width") || port_settings_overridden("display.height");
    char preview[48];
    bool custom = true;

    snprintf(preview, sizeof(preview), "%d \xC3\x97 %d", w, h);
    for (const Preset& p : kPresets) {
        if (p.w == w && p.h == h) {
            custom = false;
        }
    }
    if (fullscreen || forced) {
        ImGui::BeginDisabled();
    }
    row_label_ex("Window size", forced ? "Set for this run by how the game was started" : (fullscreen ? "Not used while fullscreen" : nullptr), pal().text2);
    if (begin_combo("##preset", custom ? "Custom" : preview)) {
        for (const Preset& p : kPresets) {
            char label[48];

            snprintf(label, sizeof(label), "%d \xC3\x97 %d%s", p.w, p.h, p.w * 3 == p.h * 4 ? "  (4:3)" : (p.w * 9 == p.h * 16 ? "  (16:9)" : ""));
            if (combo_item(label, p.w == w && p.h == h)) {
                port_settings_set_int("display.width", p.w);
                port_settings_set_int("display.height", p.h);
            }
        }
        ImGui::EndCombo();
    }
    {
        const int n = (int)(sizeof(kPresets) / sizeof(kPresets[0]));
        int at = -1; /* a custom size: either key takes the first size of the list */

        for (int i = 0; i < n; i++) {
            if (kPresets[i].w == w && kPresets[i].h == h) {
                at = i;
            }
        }
        const int next = combo_step(at, n);

        if (next != at) {
            port_settings_set_int("display.width", kPresets[next].w);
            port_settings_set_int("display.height", kPresets[next].h);
        }
    }
    row_focus_ring();
    if (fullscreen || forced) {
        ImGui::EndDisabled();
    }
    tooltip(forced ? "This run keeps the window size the game was started with; your saved size is not changed."
                   : (fullscreen ? "Not used while fullscreen." : "The size of the window's picture when not fullscreen. Dragging the window's edge works too; the size is remembered when the game exits."));
    {
        /* exact values: Enter applies (typing a number must not resize the window at every digit) */
        if (fullscreen || forced) {
            ImGui::BeginDisabled();
        }
        row_label_ex("Exact size", "Press Enter to apply", pal().text2);
        const float cw = ImGui::CalcItemWidth();
        const float xw = ImGui::CalcTextSize("\xC3\x97").x + ImGui::GetStyle().ItemSpacing.x * 2.0f;
        const float fw = std::floor((cw - xw) * 0.5f);

        ImGui::SetNextItemWidth(fw);
        bool apply = ImGui::InputInt("##width", &w, 0, 0, ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("\xC3\x97");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(fw);
        apply |= ImGui::InputInt("##height", &h, 0, 0, ImGuiInputTextFlags_EnterReturnsTrue);
        if (fullscreen || forced) {
            ImGui::EndDisabled();
        }
        if (apply) {
            port_settings_set_int("display.width", w);
            port_settings_set_int("display.height", h);
        }
    }
}

const char* backend_name()
{
    switch (aurora_get_backend()) {
    case BACKEND_D3D11: return "Direct3D 11";
    case BACKEND_D3D12: return "Direct3D 12";
    case BACKEND_METAL: return "Metal";
    case BACKEND_VULKAN: return "Vulkan";
    case BACKEND_OPENGL: return "OpenGL";
    case BACKEND_OPENGLES: return "OpenGL ES";
    case BACKEND_WEBGPU: return "WebGPU";
    case BACKEND_NULL: return "Null";
    default: return "automatic";
    }
}

/* A button on its own line under a card's rows: the reset buttons and the like. */
void card_button_gap()
{
    ImGui::Dummy(ImVec2(0.0f, 4.0f * ui_scale()));
}

void reset_keys(const char* const* keys, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (!port_settings_overridden(keys[i])) {
            port_settings_reset(keys[i]);
        }
    }
}

} // namespace

void draw_graphics_tab()
{
    section("Display");
    setting_enum("display.aspect");
    {
        bool wide = port_settings_get_int("display.aspect") == PORT_ASPECT_WIDE;

        if (!wide) {
            ImGui::BeginDisabled();
            next_row_hint("Only with the wide aspect ratio");
        }
        setting_enum("display.hud_anchor");
        if (!wide) {
            ImGui::EndDisabled();
        }
    }
    next_row_hint("Alt+Enter or F11");
    setting_bool("display.fullscreen");
    window_size_controls();
    setting_bool("display.remember_window");

    section("Rendering");
    setting_enum("graphics.resolution");
    {
        bool native = port_settings_get_int("graphics.resolution") == 0;

        if (native) {
            ImGui::BeginDisabled();
            next_row_hint("Only with a fixed internal resolution");
        }
        setting_enum("graphics.filter");
        if (native) {
            ImGui::EndDisabled();
        }
    }
    setting_bool("graphics.vsync");
    setting_enum("graphics.msaa");
    setting_enum("graphics.backend");
    setting_bool("graphics.shader_message");

    section("This menu");
    setting_float("menu.scale", "Menu size", "%.0f%%", 100.0f);

    section("Current state");
    {
        AuroraWindowSize s = aurora_get_window_size();
        uint32_t rw = 0, rh = 0;
        const bool fs = (SDL_GetWindowFlags(aurora_get_window()) & SDL_WINDOW_FULLSCREEN) != 0;

        AuroraGetRenderSize(&rw, &rh);
        row_value("Window", "%u \xC3\x97 %u%s", s.native_fb_width, s.native_fb_height, fs ? ", fullscreen" : "");
        row_value("Rendering", "%u \xC3\x97 %u", rw, rh);
        row_value("Graphics API", "%s", backend_name());
    }
    card_button_gap();
    if (ImGui::Button("Reset graphics to defaults")) {
        static const char* const keys[] = { "display.aspect", "display.hud_anchor", "display.fullscreen", "display.width",
                                            "display.height", "display.remember_window", "graphics.resolution",
                                            "graphics.filter", "graphics.vsync", "graphics.msaa", "graphics.backend",
                                            "graphics.shader_message", "menu.scale" };

        reset_keys(keys, sizeof(keys) / sizeof(keys[0]));
    }
}

/* ---- Audio --------------------------------------------------------------------------------------------------- */

void draw_audio_tab()
{
    section("Volume");
    setting_int("audio.master", nullptr, "%d%%");
    setting_bool("audio.mute");
    setting_int("audio.music", nullptr, "%d%%");
    setting_int("audio.sfx", nullptr, "%d%%");
    if (port_audio_output_disabled()) {
        card_button_gap();
        note("This run started without sound; the levels are kept.");
    }
    section("Menu");
    setting_bool("audio.menu_sounds");
    card_button_gap();
    if (ImGui::Button("Reset audio to defaults")) {
        static const char* const keys[] = { "audio.master", "audio.music", "audio.sfx", "audio.mute", "audio.menu_sounds" };

        reset_keys(keys, sizeof(keys) / sizeof(keys[0]));
    }

}

/* ---- Enhancements --------------------------------------------------------------------------------------------- */

void draw_enhancements_tab()
{
    section("Smooth motion");
    setting_enum("graphics.fps");
    {
        bool fast = port_settings_get_int("graphics.fps") != 0;

        if (!fast) {
            ImGui::BeginDisabled();
            next_row_hint("Only above 30 frames per second");
        }
        setting_bool("graphics.interpolation");
        if (!fast) {
            ImGui::EndDisabled();
        }
    }
    {
        PortMenuFrameStats st;

        port_menu_frame_stats(&st);
        row_value("Showing now", "%.0f fps", st.fps);
    }

    section("Battle effects");
    setting_enum("effects.mode");

    section("Fast forward");
    {
        char key[48];
        const char* pad = port_settings_get_string("ff.pad");
        const int speed = port_settings_get_int("ff.speed");

        key_words(port_settings_get_string("ff.key"), key, sizeof(key));
        paragraph("Hold %s%s%s to run the game %d times as fast. The key, the button and the speed are in Controls.",
                  key[0] != '\0' ? key : "the fast-forward key", pad[0] != '\0' ? " or the gamepad's " : "", pad[0] != '\0' ? pad : "", speed);
    }

    section("Cheats");
    paragraph("Gold, monster and marshal levels, an invincible side and one-hit wins are in Cheats (all off by default).");
}

/* ---- Help / About ---------------------------------------------------------------------------------------------- */

namespace {

std::string g_change_msg; /* the last "Change disc..." result */
bool g_change_ok;

/* "Change disc..." and the whole-image check (port_disc.h, release blockers R2 and R3). */
void draw_help_disc()
{
    PortDiscVerify v;
    int changed = 0;

    section("Game disc");
    row_value("Disc image", "%s", port_disc_path()[0] != '\0' ? display_path(port_disc_path()).c_str() : "None");
    row_value("Chosen by", "%s", port_disc_source_name(port_disc_source()));
    port_doldata_counts(&changed);
    switch (port_doldata_source()) {
    case PORT_DOL_RETAIL: row_value("Its main.dol", "the retail one (USA, GYFEA4)"); break;
    case PORT_DOL_CHANGED: row_value("Its main.dol", "edited (%d of %d tables changed)", changed, (int)PDT_COUNT); break;
    default: row_value("Its main.dol", "not read"); break;
    }
    card_button_gap();
    ImGui::BeginDisabled(port_disc_change_pending() != 0);
    if (ImGui::Button("Change disc...")) {
        port_disc_change_begin(aurora_get_window());
    }
    ImGui::EndDisabled();
    tooltip("Choose another disc image (the USA disc). The game uses it from the next start.");
    port_disc_verify_status(&v);
    ImGui::SameLine();
    ImGui::BeginDisabled(v.state == PORT_DISC_VERIFY_RUNNING || port_disc_path()[0] == '\0');
    if (ImGui::Button("Verify disc")) {
        port_disc_verify_begin(port_disc_path());
    }
    ImGui::EndDisabled();
    tooltip("Reads the whole disc image (about 1.4 GB) in the background and compares it with the retail disc. Only a warning: the "
            "game runs either way.");
    if (!g_change_msg.empty()) {
        if (g_change_ok) {
            strong("%s", g_change_msg.c_str());
        } else {
            note("%s", g_change_msg.c_str());
        }
    }
    if (v.state == PORT_DISC_VERIFY_RUNNING) {
        char overlay[64];
        float f = v.total > 0 ? (float)((double)v.done / (double)v.total) : 0.0f;

        snprintf(overlay, sizeof(overlay), "%.0f%%", f * 100.0f);
        ImGui::ProgressBar(f, ImVec2(-1.0f, 0.0f), overlay);
    } else if (v.state == PORT_DISC_VERIFY_MATCH) {
        strong("%s", v.msg);
    } else if (v.state == PORT_DISC_VERIFY_DIFFERS || v.state == PORT_DISC_VERIFY_ERROR) {
        note("%s", v.msg);
    }
}

/* A label and a path under it, wrapped (paths are too long for a row). */
void path_line(const char* label, const char* path)
{
    ImGui::PushFont(font(FONT_STRONG));
    ImGui::TextUnformatted(label);
    ImGui::PopFont();
    paragraph("%s", display_path(path).c_str());
    ImGui::Dummy(ImVec2(0.0f, 2.0f * ui_scale()));
}

/* Where the game's own files are (port_paths.h, release blocker R7). */
void draw_help_files()
{
    char card[1100];
    const char* crash_dir = port_crash_report_dir();

    section("Files");
    paragraph(port_paths_mode() == PORT_PATHS_PORTABLE ? "Portable: everything the game writes is in the game's folder, unless moved by a "
                                                         "setting or flag."
              : port_paths_mode() == PORT_PATHS_DATA_DIR ? "Everything the game writes is in the folder named by --data-dir, unless moved by a "
                                                           "setting or flag."
                                                         : "The game's folder cannot be written: its files go to your user folder unless moved "
                                                           "by a setting or flag.");
    ImGui::Dummy(ImVec2(0.0f, 2.0f * ui_scale()));
    path_line("Settings file", port_settings_path());
    path_line("Mods folder", port_mods_ui_dir());
    if (port_card_slot_a_path(card, (int)sizeof(card))) {
        path_line("Saves (memory card slot A)", card);
        if (port_card_set_aside_summary()[0] != '\0') {
            paragraph("%s.", port_card_set_aside_summary());
        }
    } else {
        path_line("Saves (memory card)", port_card_user_folder());
    }
    path_line("Controller mappings", port_card_user_folder());
    path_line("Shader caches", port_paths_cache_dir());
    if (crash_dir != nullptr && crash_dir[0] != '\0') {
        path_line("Crash reports", crash_dir);
    }
    path_line("Versus replays", port_vs_replay_dir());
}

} // namespace

/* Every frame: the answer of a "Change disc..." dialog (it arrives asynchronously, also from a --menu-script disc=change). */
void help_disc_poll()
{
    char msg[1600];
    int r = port_disc_change_poll(msg, sizeof(msg));

    if (r != 0) {
        g_change_msg = msg;
        g_change_ok = r > 0;
        printf("[menu] Change disc: %s\n", msg);
        toast("%s", msg);
    }
}

void draw_help_tab()
{
    char key[64];

    section("About");
    row_value("Version", "%s", PORT_VERSION_STRING);
    row_value("Dear ImGui", "%s", IMGUI_VERSION);
    row_value("Graphics API", "%s", backend_name());

    draw_help_disc();
    draw_help_files();

    section("Keys");
    {
        const int sc = toggle_scancode();

        snprintf(key, sizeof(key), "%s", sc != 0 ? SDL_GetScancodeName((SDL_Scancode)sc) : "(none)");
    }
    row_value("Show or hide this menu", "%s", key);
    row_value("Fullscreen", "Alt+Enter or F11");
    row_value("Back, and close from the sidebar", "Esc");
    row_value("Previous or next category", "Ctrl+Tab");
    row_value("Search", "Ctrl+F, or start typing");
    if (port_developer_mode()) {
        row_value("Save the flight recorder", "%s", port_settings_get_string("dev.flight_key"));
    }
    row_value("Gamepad: show or hide this menu", "Hold Back for a second");
    row_value("Gamepad: back, close from the sidebar", "B");
    row_value("Gamepad: previous or next category", "LB, RB");
    if (port_settings_get_int("input.card_jumps")) {
        card_button_gap();
        paragraph("Monster grid (Team Make Up, challenge): Page Up / Page Down a screen, Home / End the first and last entry, type a number to "
                  "go to it (Enter or a short pause confirms, Esc cancels); gamepad: Z with the main stick pages ten times as far (up, "
                  "down) or goes to the first or last entry (left, right).");
    }
    card_button_gap();
    paragraph("The game keeps running behind the menu; its pad input is paused while the menu is open. Right-click a setting to reset it "
              "to its default.");

    section("Credits");
    paragraph("A native port built on a decompilation of the GameCube game (USA, GYFEA4). Aurora, a GameCube SDK reimplementation, provides "
              "the platform layer. Dear ImGui draws this menu, in Atkinson Hyperlegible Next (Braille Institute of America, SIL Open Font "
              "License) with Lucide icons (ISC License). HSD and Dolphin SDK source is adapted from the Super Smash Bros. Melee "
              "decompilation (doldecomp/melee); see CREDITS.md for the full list.");
}

/* ---- the categories ---------------------------------------------------------------------------------------------- */

namespace {

void open_tab(int tab)
{
    if (tab == TAB_DEVELOPER && !port_developer_mode()) {
        printf("[menu] the Developer tab needs --developer\n");
        return;
    }
    g_shared.panel = true;
    g_shared.request_tab = tab;
    g_shared.tab = tab;
    g_shared.request_focus = -1; /* the player's own choice: the navigation stays where it was */
    shell_set_search(""); /* a category chosen by a script or the program shows the category, not search results */
}

} // namespace

bool tab_visible(int tab)
{
    return tab != TAB_DEVELOPER || port_developer_mode(); /* only with --developer (release blocker R13) */
}

void draw_tab_body(int tab)
{
    switch (tab) {
    case TAB_GRAPHICS: draw_graphics_tab(); break;
    case TAB_AUDIO: draw_audio_tab(); break;
    case TAB_CONTROLS: draw_controls_tab(); break;
    case TAB_ENHANCEMENTS: draw_enhancements_tab(); break;
    case TAB_CHEATS: draw_cheats_tab(); break;
    case TAB_MODS: draw_mods_tab(); break;
    case TAB_VERSUS: draw_versus_tab(); break;
    case TAB_DEVELOPER: draw_developer_tab(); break;
    default: draw_help_tab(); break;
    }
}

namespace {
/* "Fast forward ×4" in the top left corner of the picture while hold-to-fast-forward is on (ff.indicator). It is drawn on the frames
 * that are shown, so it is on the screen for as long as the key is held and gone with the first normal frame after it. A card of the
 * menu's design over the game ("Overlays"). */
void draw_ff_indicator()
{
    if (!port_ff_active() || port_settings_get_int("ff.indicator") == 0 || dev_hide_menu_for_shot()) {
        return;
    }
    float s = ui_scale();
    char text[48];

    snprintf(text, sizeof(text), "Fast forward \xC3\x97%d", port_ff_speed());
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const ImVec2 ts = text_size(FONT_STRONG, text);
    const float pad_x = std::round(14.0f * s), pad_y = std::round(8.0f * s);
    const ImVec2 p0(std::round(shell_right_edge() + 12.0f * s), overlay_corner_y()); /* beside the panel when it is open, under the replay HUD */
    const ImVec2 p1(std::round(p0.x + ts.x + pad_x * 2.0f), std::round(p0.y + ts.y + pad_y * 2.0f));

    dl->AddRectFilled(p0, p1, u32a(pal().card, kOverlayAlpha), std::round(10.0f * s));
    draw_text(dl, FONT_STRONG, ImVec2(p0.x + pad_x, p0.y + pad_y), u32(pal().text), text);
}

/* "Preparing shaders 312 / 749" over a thin progress bar in the bottom right corner of the window while Aurora compiles pipelines
 * (port_shadermsg.c decides when; graphics.shader_message; pipeline-seed.md "The shader message"). The window's corner: in widescreen
 * that is the picture's corner, at 4:3 in a wider window the black bar's, where it covers nothing. */
float g_shader_msg_top; /* this frame's top of the shader message, 0 when it is not up: the toasts stack above it */

void draw_shader_message()
{
    PortShaderMsg m;

    g_shader_msg_top = 0.0f;
    port_shadermsg_frame(&m);
    if (!m.visible || m.alpha <= 0.0f || dev_hide_menu_for_shot()) {
        return;
    }
    ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    float s = ui_scale();
    char text[64];
    char widest[64];

    snprintf(text, sizeof(text), "Preparing shaders  %u / %u", m.done, m.total);
    snprintf(widest, sizeof(widest), "Preparing shaders  %u / %u", m.total, m.total); /* the box keeps its width as the count grows */
    const ImVec2 ts = text_size(FONT_SMALL, widest);
    /* One low line, text and bar side by side: it stays below the battle's corner status plates and attack names, which end at
     * about 95% of the window's height (the menu's size follows the window's height as the game's picture does). A card of the
     * menu's design over the game ("Overlays"); its fade is port_shadermsg.c's. */
    const float pad_x = std::round(10.0f * s), pad_y = std::round(4.0f * s), gap = std::round(10.0f * s), bar_w = std::round(90.0f * s);
    const float bar_h = std::max(2.0f, std::round(4.0f * s)), margin = std::round(8.0f * s); /* the corner column's margin */
    const ImVec2 p1(std::round(io.DisplaySize.x - margin), std::round(io.DisplaySize.y - margin));
    const ImVec2 p0(p1.x - pad_x - ts.x - gap - bar_w - pad_x, p1.y - ts.y - 2.0f * pad_y);
    const float frac = m.total > 0 ? (float)m.done / (float)m.total : 0.0f;

    dl->AddRectFilled(p0, p1, u32a(pal().card, kOverlayAlpha * m.alpha), std::round(10.0f * s));
    draw_text(dl, FONT_SMALL, ImVec2(p0.x + pad_x, p0.y + pad_y), u32a(pal().text, m.alpha), text);
    draw_progress(dl, ImVec2(p1.x - pad_x - bar_w, std::round((p0.y + p1.y - bar_h) * 0.5f)), bar_w, frac, m.alpha);
    g_shader_msg_top = p0.y;
}

/* 9986 -> "9,986" */
void group_digits(int v, char* out, size_t size)
{
    char raw[16];
    std::string s;

    snprintf(raw, sizeof(raw), "%d", v);
    const int n = (int)strlen(raw);
    for (int i = 0; i < n; i++) {
        if (i > 0 && raw[i - 1] != '-' && (n - i) % 3 == 0) {
            s += ',';
        }
        s += raw[i];
    }
    snprintf(out, size, "%s", s.c_str());
}

/* The card menu jumps (port_cardjump.c): the number prompt over the middle of the monster grid, and for a grid longer than the retail
 * one the entry under the cursor and the list's length under the game's scroll bar. Placed in the card menu's 4:3 picture (always in
 * the middle of the window, mouse.md) and sized with it. */
void draw_cardjump()
{
    PortCardJumpOverlay o;
    float ww = 0.0f, wh = 0.0f;

    port_cardjump_overlay(&o);
    if ((!o.prompt && !o.indicator) || dev_hide_menu_for_shot()) {
        return;
    }
    port_mouse_window_size(&ww, &wh);
    if (ww <= 0.0f || wh <= 0.0f) {
        return;
    }
    ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const float kx = io.DisplaySize.x / ww, ky = io.DisplaySize.y / wh;
    const int aspect = (int)port_display_aspect();
    /* a point of the game's 640 x 480 screen (y down) in ImGui's pixels */
    auto px = [&](float sx, float sy) {
        float wx = 0.0f, wy = 0.0f;

        port_mouse_view_to_window(sx - 320.0f, 240.0f - sy, ww, wh, aspect, &wx, &wy);
        return ImVec2(wx * kx, wy * ky);
    };
    /* placed in the game's picture, drawn in the menu's design at its size ("Overlays"): the number being typed as the search field
     * shows it while typing (a card with a 1.5 px accent outline), the position on a small card */
    const float s = ui_scale();

    if (o.prompt) {
        const ImVec2 ts = text_size(FONT_TITLE, o.text);
        const ImVec2 c = px(156.0f, 280.0f); /* the grid's middle (cells x 29..283, y 120..440) */
        const float pad_x = std::round(16.0f * s), pad_y = std::round(8.0f * s);
        const ImVec2 p0(std::round(c.x - ts.x * 0.5f - pad_x), std::round(c.y - ts.y * 0.5f - pad_y));
        const ImVec2 p1(std::round(c.x + ts.x * 0.5f + pad_x), std::round(c.y + ts.y * 0.5f + pad_y));
        const float r = std::round(8.0f * s);

        dl->AddRectFilled(p0, p1, u32a(pal().card, kOverlayAlpha), r);
        dl->AddRect(p0, p1, u32(accent()), r, 0, std::max(1.0f, 1.5f * s));
        draw_text(dl, FONT_TITLE, ImVec2(p0.x + pad_x, p0.y + pad_y), u32(pal().text), o.text);
    }
    if (o.indicator) {
        char a[16], b[16], text[48];

        group_digits(o.entry, a, sizeof(a));
        group_digits(o.count, b, sizeof(b));
        snprintf(text, sizeof(text), "%s / %s", a, b);
        const ImVec2 ts = text_size(FONT_SMALL, text);
        const ImVec2 r = px(283.0f, 465.0f); /* under the scroll bar (x 29..283, y 440..460) and the panel's frame, right-aligned with it */
        const float pad_x = std::round(8.0f * s), pad_y = std::round(2.0f * s);
        const ImVec2 p0(std::round(r.x - ts.x - pad_x * 2.0f), std::round(r.y));
        const ImVec2 p1(std::round(r.x), std::round(r.y + ts.y + pad_y * 2.0f));

        dl->AddRectFilled(p0, p1, u32a(pal().card, kOverlayAlpha), std::round(6.0f * s));
        draw_text(dl, FONT_SMALL, ImVec2(p0.x + pad_x, p0.y + pad_y), u32(pal().text), text);
    }
}

void draw_toasts()
{
    uint64_t now = now_ns();
    ImGuiIO& io = ImGui::GetIO();
    float s = ui_scale();
    /* the bottom right corner's column, with the shader message: one right edge 8 px in, 8 px between the cards */
    const float right = std::round(io.DisplaySize.x - 8.0f * s);
    float y = std::round(io.DisplaySize.y - 8.0f * s);
    if (g_shader_msg_top > 0.0f) {
        y = std::min(y, std::round(g_shader_msg_top - 8.0f * s)); /* above the shader message, not over it */
    }

    g_toasts.erase(std::remove_if(g_toasts.begin(), g_toasts.end(),
                                  [now](const Toast& t) { return t.expires_ns != 0 && t.expires_ns <= now; }),
                   g_toasts.end());
    if (dev_hide_menu_for_shot()) {
        return; /* the screenshot is the game alone; the toasts come back after it */
    }
    for (size_t i = 0; i < g_toasts.size(); i++) {
        char name[32];

        snprintf(name, sizeof(name), "##toast%zu", i);
        ImGui::SetNextWindowPos(ImVec2(right, y), ImGuiCond_Always, ImVec2(1.0f, 1.0f));
        ImGui::SetNextWindowBgAlpha(kOverlayAlpha);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, pal().card);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, std::round(10.0f * s)); /* a card over the game ("Overlays") */
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f * s, 10.0f * s));
        ImGui::Begin(name, nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_AlwaysAutoResize |
                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
        ImGui::TextUnformatted(g_toasts[i].text.c_str());
        if (g_toasts[i].expires_ns == 0) {
            g_toasts[i].expires_ns = now + g_toasts[i].duration_ns;
        }
        y -= ImGui::GetWindowHeight() + 8.0f * s;
        ImGui::End();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor();
    }
}

} // namespace

} // namespace menu

/* ============================================================================================================= */
/* C API, frame integration, input                                                                                 */
/* ============================================================================================================= */

using namespace menu;

namespace {

const PortSettingDef k_menu_settings[] = {
    { "menu.toggle_key", PORT_SETTING_STRING, "Menu", "Menu key", 0, 0, "F1", 0, 0, 0, 0, nullptr,
      "SDL key name that shows and hides the settings menu" },
    { "menu.scale", PORT_SETTING_FLOAT, "Menu", "Menu size", 0, 1.0f, nullptr, 0, 0, 0.6f, 2.5f, nullptr,
      "multiplies the automatic size of the menu, which follows the window's height" },
    { "menu.block_input", PORT_SETTING_BOOL, "Menu", "Pause the pad while the menu is open", 1, 0, nullptr, 0, 0, 0, 0, nullptr,
      "the game keeps running behind the menu but does not see the keyboard or gamepad while it is up (the mouse is for the menu)" },
    { "menu.gamepad_open", PORT_SETTING_BOOL, "Menu", "Open the menu from the gamepad", 1, 0, nullptr, 0, 0, 0, 0, nullptr,
      "hold the gamepad's Back (Select) button for one second to show or hide the menu; also lets the gamepad move around in it" },
    { "dev.overlay", PORT_SETTING_BOOL, "Developer", "Frame rate overlay", 0, 0, nullptr, 0, 0, 0, 0, nullptr,
      "game frames per second, frame time and a graph of the last two seconds in a corner of the screen" },
    { "dev.route_view", PORT_SETTING_BOOL, "Developer", "Show enemy routes", 0, 0, nullptr, 0, 0, 0, 0, nullptr,
      "draws the routes that mods give enemy teams over the map: every route grey, the one each team took yellow, its next point red" },
    { "dev.screenshot_dir", PORT_SETTING_STRING, "Developer", "Screenshot folder", 0, 0, "", 0, 0, 0, 0, nullptr,
      "where Take screenshot saves its PNG files; empty = a screenshots folder in the game's folder" },
};

/* ---- the toggle key -------------------------------------------------------------------------------------------- */

int g_toggle_scancode = -1; /* cached parse of menu.toggle_key */
unsigned g_toggle_generation;

} // namespace

int menu::toggle_scancode()
{
    unsigned gen = port_settings_generation();

    if (gen != g_toggle_generation || g_toggle_scancode < 0) {
        const char* name = port_settings_get_string("menu.toggle_key");
        SDL_Scancode sc = (name != nullptr && name[0] != '\0') ? SDL_GetScancodeFromName(name) : SDL_SCANCODE_UNKNOWN;

        g_toggle_scancode = (int)sc;
        g_toggle_generation = gen;
    }
    return g_toggle_scancode;
}

namespace {

/* ---- gamepad: hold Back to open ----------------------------------------------------------------------------------- */

constexpr double kBackHoldSeconds = 1.0;

struct BackHold {
    double held = 0.0;
    bool fired = false; /* toggled for this press; wait for the release */
};
BackHold g_back;

/* One step of the Back-button shortcut: returns true on the frame the hold reaches its time. */
bool back_hold_step(BackHold& b, bool pressed, double dt)
{
    if (!pressed) {
        b.held = 0.0;
        b.fired = false;
        return false;
    }
    b.held += dt;
    if (!b.fired && b.held >= kBackHoldSeconds) {
        b.fired = true;
        return true;
    }
    return false;
}

bool gamepad_back_pressed()
{
    int n = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&n);
    bool pressed = false;

    for (int i = 0; i < n && ids != nullptr; i++) {
        SDL_Gamepad* g = SDL_GetGamepadFromID(ids[i]);

        if (g != nullptr && SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_BACK)) {
            pressed = true;
        }
    }
    SDL_free(ids);
    return pressed;
}

uint64_t g_last_frame_ns;

/* ---- fonts, init ------------------------------------------------------------------------------------------------ */

bool file_exists(const char* path)
{
    SDL_PathInfo info;

    return SDL_GetPathInfo(path, &info) && info.type == SDL_PATHTYPE_FILE;
}

void imgui_init(const AuroraWindowSize* size)
{
    ImGuiIO& io = ImGui::GetIO();
    float h = size != nullptr && size->height != 0 ? (float)size->height : 960.0f;
    float density = size != nullptr && size->height != 0 && size->native_fb_height != 0 ? (float)size->native_fb_height / (float)size->height : 1.0f;

    io.IniFilename = nullptr; /* the layout of the windows is not kept; the settings file is the one store */
    io.LogFilename = nullptr;
    /* The menu is used with the mouse, and also with the keyboard (arrows, Enter or Space, Esc) and the gamepad (D-pad, A, B):
     * navigation is on for both. It only takes the keyboard while a menu window has the focus, so a closed menu leaves every
     * key to the game. The gamepad path is not verified with hardware. */
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    io.ConfigNavEscapeClearFocusItem = false; /* Esc and B go back a level (port_menu_shell.cpp); the focus stays visible */
    GImGui->ConfigNavWindowingKeyNext = 0;    /* Ctrl+Tab is the next category, not ImGui's window switcher */
    GImGui->ConfigNavWindowingKeyPrev = 0;
    theme_init(h, density); /* the shipped font at the exact pixel size, and the style (port_menu_theme.cpp) */
    g_ready = true;
}

} // namespace

/* ---- the script (test hook) ------------------------------------------------------------------------------------- */

namespace {

enum ScriptOp { OP_OPEN, OP_CLOSE, OP_TOGGLE, OP_TAB, OP_PANEL, OP_KEY_DOWN, OP_KEY_UP, OP_CAPTURE, OP_CANCEL, OP_TOAST, OP_SHOT, OP_VPAD, OP_CHEAT, OP_SCROLL, OP_DEBUGMENU, OP_DISC, OP_VSCHECK, OP_VERSUS, OP_SEARCH, OP_MOUSE };

struct ScriptItem {
    int frame;
    ScriptOp op;
    int a, b;
    char text[64];
    bool done;
};

std::vector<ScriptItem> g_script;

void push_key(SDL_Scancode sc, bool down)
{
    SDL_Event e;

    SDL_zero(e);
    e.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    e.key.timestamp = SDL_GetTicksNS();
    e.key.windowID = SDL_GetWindowID(aurora_get_window());
    e.key.scancode = sc;
    e.key.key = SDL_GetKeyFromScancode(sc, SDL_KMOD_NONE, false);
    e.key.down = down;
    SDL_PushEvent(&e);
}

/* A virtual SDL gamepad for runs without hardware (vpad=attach|detach|down:<button>|up:<button>): the same controller path as a real
 * device (Aurora's PAD layer, ImGui's gamepad navigation, the Back-button shortcut). Background events are allowed so that a test
 * window without the focus still gets them. */
SDL_JoystickID g_vpad_id;
SDL_Joystick* g_vpad;

void vpad_op(const char* text)
{
    if (strcmp(text, "attach") == 0) {
        SDL_VirtualJoystickDesc desc;

        if (g_vpad != nullptr) {
            return;
        }
        SDL_INIT_INTERFACE(&desc);
        desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
        desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
        desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
        desc.name = "Script gamepad";
        aurora_set_background_input(true);
        g_vpad_id = SDL_AttachVirtualJoystick(&desc);
        g_vpad = g_vpad_id != 0 ? SDL_OpenJoystick(g_vpad_id) : nullptr;
        printf("[menu] virtual gamepad %s\n", g_vpad != nullptr ? "attached" : "could not be attached");
    } else if (strcmp(text, "detach") == 0) {
        if (g_vpad != nullptr) {
            SDL_CloseJoystick(g_vpad);
            SDL_DetachVirtualJoystick(g_vpad_id);
            g_vpad = nullptr;
        }
    } else if (g_vpad != nullptr) {
        bool down = strncmp(text, "down:", 5) == 0;
        SDL_GamepadButton b = SDL_GetGamepadButtonFromString(text + (down ? 5 : 3));

        if (b != SDL_GAMEPAD_BUTTON_INVALID) {
            SDL_SetJoystickVirtualButton(g_vpad, (int)b, down);
        }
    }
}

void run_script(int frame)
{
    for (ScriptItem& it : g_script) {
        if (it.done || frame < it.frame) {
            continue;
        }
        it.done = true;
        switch (it.op) {
        case OP_OPEN: port_menu_set_open(1); break;
        case OP_CLOSE: port_menu_set_open(0); break;
        case OP_TOGGLE: port_menu_set_open(!port_menu_is_open()); break;
        case OP_TAB:
            port_menu_set_open(1);
            open_tab(it.a);
            break;
        case OP_PANEL: g_shared.panel = it.a != 0; break;
        case OP_VPAD: vpad_op(it.text); break;
        case OP_KEY_DOWN: push_key((SDL_Scancode)it.a, true); break;
        case OP_KEY_UP: push_key((SDL_Scancode)it.a, false); break;
        case OP_CAPTURE: controls_begin_capture(it.a, it.b != 0); break;
        case OP_CANCEL: controls_cancel_capture(); break;
        case OP_TOAST: toast("%s", it.text); break;
        case OP_SHOT: dev_request_screenshot(); break;
        case OP_SCROLL: g_shared.request_scroll = (float)it.a; break;
        case OP_SEARCH: shell_set_search(it.text); break;
        case OP_MOUSE: {
            SDL_Event e;

            SDL_zero(e);
            e.type = SDL_EVENT_MOUSE_MOTION;
            e.motion.timestamp = SDL_GetTicksNS();
            e.motion.windowID = SDL_GetWindowID(aurora_get_window());
            e.motion.x = (float)it.a;
            e.motion.y = (float)it.b;
            SDL_PushEvent(&e);
            break;
        }
        case OP_DEBUGMENU: port_debug_menu_request((PortDebugMenuRequest)it.a); break;
        case OP_DISC: /* the Help tab's buttons */
            if (it.a == 0) {
                if (getenv("PORT_DISC_DIALOG") == nullptr) {
                    printf("[menu] disc=change needs PORT_DISC_DIALOG (a script never opens a real file dialog)\n");
                } else {
                    port_disc_change_begin(aurora_get_window());
                }
            } else {
                port_disc_verify_begin(port_disc_path());
            }
            break;
        case OP_VERSUS: /* versus=start: the Versus tab's Start online versus (the program restarts into a session process); versus=back: its Back to the game */
            if (strcmp(it.text, "back") == 0) {
                port_vso_back_to_game();
            } else {
                port_vso_request_session_process();
            }
            break;
        case OP_VSCHECK: { /* the Developer tab's online versus game check, against a simulated other player */
            char err[200] = "";

            versus_check_script_op(it.text, true, err, (int)sizeof(err));
            break;
        }
        case OP_CHEAT: {
            char err[200] = "";

            if (cheats_script_op(it.text, true, err, (int)sizeof(err)) != 0) {
                printf("%s\n", err);
            }
            break;
        }
        }
    }
}

} // namespace

int port_menu_set_script(const char* text, char* err, int errlen)
{
    const char* p = text;

    g_script.clear();
    while (*p != '\0') {
        char item[160];
        size_t n = strcspn(p, ",");
        char* colon;
        char* eq;
        ScriptItem it;

        if (n >= sizeof(item)) {
            snprintf(err, (size_t)errlen, "menu script: item too long");
            return -1;
        }
        memcpy(item, p, n);
        item[n] = '\0';
        p += n + (p[n] == ',' ? 1 : 0);
        colon = strchr(item, ':');
        if (colon == nullptr) {
            snprintf(err, (size_t)errlen, "menu script: '%s' is not FRAME:op", item);
            return -1;
        }
        *colon = '\0';
        std::memset(&it, 0, sizeof(it));
        it.frame = atoi(item);
        eq = strchr(colon + 1, '=');
        if (eq != nullptr) {
            *eq++ = '\0';
        }
        const char* op = colon + 1;
        const char* arg = eq != nullptr ? eq : "";

        if (strcmp(op, "open") == 0) {
            it.op = OP_OPEN;
        } else if (strcmp(op, "close") == 0) {
            it.op = OP_CLOSE;
        } else if (strcmp(op, "toggle") == 0) {
            it.op = OP_TOGGLE;
        } else if (strcmp(op, "tab") == 0) {
            it.op = OP_TAB;
            it.a = -1;
            for (int i = 0; i < TAB_COUNT; i++) {
                if (strcmp(arg, kTabIds[i]) == 0) {
                    it.a = i;
                }
            }
            if (it.a < 0) {
                snprintf(err, (size_t)errlen, "menu script: unknown tab '%s' (graphics audio controls enhancements cheats mods developer help)", arg);
                return -1;
            }
        } else if (strcmp(op, "vpad") == 0) {
            it.op = OP_VPAD;
            snprintf(it.text, sizeof(it.text), "%s", arg);
            if (strcmp(arg, "attach") != 0 && strcmp(arg, "detach") != 0 && strncmp(arg, "down:", 5) != 0 &&
                strncmp(arg, "up:", 3) != 0) {
                snprintf(err, (size_t)errlen, "menu script: vpad expects attach, detach, down:<button> or up:<button> (SDL gamepad button names)");
                return -1;
            }
            if (arg[0] == 'd' && arg[1] == 'o' && SDL_GetGamepadButtonFromString(arg + 5) == SDL_GAMEPAD_BUTTON_INVALID) {
                snprintf(err, (size_t)errlen, "menu script: unknown gamepad button '%s'", arg + 5);
                return -1;
            }
        } else if (strcmp(op, "panel") == 0) {
            it.op = OP_PANEL;
            it.a = atoi(arg);
        } else if (strcmp(op, "key") == 0) {
            char name[48];
            char* suffix;
            bool down = true, up = true;

            snprintf(name, sizeof(name), "%s", arg);
            suffix = strchr(name, ':');
            if (suffix != nullptr) {
                *suffix++ = '\0';
                down = strcmp(suffix, "up") != 0;
                up = strcmp(suffix, "down") != 0;
            }
            SDL_Scancode sc = SDL_GetScancodeFromName(name);

            if (sc == SDL_SCANCODE_UNKNOWN) {
                snprintf(err, (size_t)errlen, "menu script: unknown key '%s'", name);
                return -1;
            }
            it.a = (int)sc;
            if (down) {
                it.op = OP_KEY_DOWN;
                g_script.push_back(it);
            }
            if (up) {
                it.op = OP_KEY_UP;
                it.frame += down ? 2 : 0;
                g_script.push_back(it);
            }
            continue;
        } else if (strcmp(op, "capture") == 0) {
            char slot[32];
            char* sep;

            it.op = OP_CAPTURE;
            snprintf(slot, sizeof(slot), "%s", arg);
            sep = strchr(slot, ':');
            if (sep == nullptr) {
                snprintf(err, (size_t)errlen, "menu script: capture expects SLOT:kb|pad (SLOT is a slot id like a, start, lstick_up, or menu)");
                return -1;
            }
            *sep++ = '\0';
            it.b = strcmp(sep, "kb") == 0 ? 1 : 0;
            it.a = -1;
            if (strcmp(slot, "menu") == 0) {
                it.a = kMenuKeySlot;
            }
            if (strcmp(slot, "ff") == 0) {
                it.a = kFastForwardSlot; /* the fast-forward key (kb) or gamepad button (pad) */
            }
            for (int i = 0; i < PORT_INPUT_SLOT_COUNT; i++) {
                if (strcmp(port_input_slot(i)->id, slot) == 0) {
                    it.a = i;
                }
            }
            if (it.a == -1) {
                snprintf(err, (size_t)errlen, "menu script: unknown slot '%s'", slot);
                return -1;
            }
        } else if (strcmp(op, "cancel") == 0) {
            it.op = OP_CANCEL;
        } else if (strcmp(op, "toast") == 0) {
            it.op = OP_TOAST;
            snprintf(it.text, sizeof(it.text), "%s", arg);
        } else if (strcmp(op, "shot") == 0) {
            it.op = OP_SHOT;
        } else if (strcmp(op, "mouse") == 0) {
            /* mouse=X:Y: a pointer movement to X, Y (window pixels) in the event queue, as the stall test hook pushes one (a hover) */
            it.op = OP_MOUSE;
            if (sscanf(arg, "%d:%d", &it.a, &it.b) != 2) {
                snprintf(err, (size_t)errlen, "menu script: mouse=X:Y");
                return -1;
            }
        } else if (strcmp(op, "search") == 0) {
            /* search=<text>: the panel's search field holds <text> (a script cannot type: pushed key events make no text) */
            it.op = OP_SEARCH;
            snprintf(it.text, sizeof(it.text), "%s", arg);
        } else if (strcmp(op, "scroll") == 0) {
            /* scroll=<pixels>: the open tab's content scrolled to this height (screenshots of long tabs) */
            it.op = OP_SCROLL;
            it.a = atoi(arg);
        } else if (strcmp(op, "debugmenu") == 0) {
            /* The original debug menu (Developer tab): open, leave, raw / rawleave (the console cheats' byte writes; docs/debug-menu.md). */
            it.op = OP_DEBUGMENU;
            if (strcmp(arg, "open") == 0) {
                it.a = PORT_DBGMENU_OPEN;
            } else if (strcmp(arg, "leave") == 0) {
                it.a = PORT_DBGMENU_LEAVE;
            } else if (strcmp(arg, "raw") == 0) {
                it.a = PORT_DBGMENU_OPEN_RAW;
            } else if (strcmp(arg, "rawleave") == 0) {
                it.a = PORT_DBGMENU_LEAVE_RAW;
            } else {
                snprintf(err, (size_t)errlen, "menu script: debugmenu=open|leave|raw|rawleave, not '%s'", arg);
                return -1;
            }
        } else if (strcmp(op, "disc") == 0) {
            /* disc=change | disc=verify: the Help tab's "Change disc..." and "Verify disc" (the dialog's answer from PORT_DISC_DIALOG) */
            it.op = OP_DISC;
            if (strcmp(arg, "change") == 0) {
                it.a = 0;
            } else if (strcmp(arg, "verify") == 0) {
                it.a = 1;
            } else {
                snprintf(err, (size_t)errlen, "menu script: disc=change|verify, not '%s'", arg);
                return -1;
            }
        } else if (strcmp(op, "versus") == 0) {
            if (strcmp(arg, "start") != 0 && strcmp(arg, "back") != 0) {
                snprintf(err, (size_t)errlen, "versus=start or versus=back");
                return -1;
            }
            it.op = OP_VERSUS;
            snprintf(it.text, sizeof(it.text), "%s", arg);
        } else if (strcmp(op, "vscheck") == 0) {
            /* vscheck=<case>: the Developer tab's online versus game check (port_menu_versus_check.cpp) */
            it.op = OP_VSCHECK;
            snprintf(it.text, sizeof(it.text), "%s", arg);
            if (versus_check_script_op(it.text, false, err, errlen) != 0) {
                return -1;
            }
        } else if (strcmp(op, "cheat") == 0) {
            /* The cheats' own op text is "name" or "name:arg:arg": the item separator is a comma and the first colon already split off the frame, so
             * the rest (colons included) is in `arg` up to the first '=' (there is none in a cheat op). */
            it.op = OP_CHEAT;
            snprintf(it.text, sizeof(it.text), "%s", arg);
            if (cheats_script_op(it.text, false, err, errlen) != 0) {
                return -1;
            }
        } else {
            snprintf(err, (size_t)errlen, "menu script: unknown op '%s'", op);
            return -1;
        }
        g_script.push_back(it);
    }
    return 0;
}

/* ---- C API -------------------------------------------------------------------------------------------------------- */

extern "C" void port_menu_define_settings(void)
{
    for (const PortSettingDef& d : k_menu_settings) {
        port_settings_define(&d);
    }
}

extern "C" void port_menu_configure_aurora(AuroraConfig* config)
{
    config->imGuiInitCallback = imgui_init;
}

extern "C" void port_menu_init(void)
{
    port_crash_set_version(PORT_VERSION_STRING); /* the crash report names the build */
    if (!g_ready) {
        return;
    }
    for (int i = 0; i < port_settings_count(); i++) {
        const PortSettingDef* d = port_settings_def_at(i);

        if ((d->flags & PORT_SETTING_RESTART) != 0) {
            g_startup_values.emplace_back(d->key, value_text(d));
        }
    }
    g_last_frame_ns = now_ns();
}

extern "C" int port_menu_is_open(void)
{
    return g_shared.open ? 1 : 0;
}

extern "C" int port_menu_text_input_wanted(void)
{
    return g_ready && ImGui::GetCurrentContext() != nullptr && ImGui::GetIO().WantTextInput ? 1 : 0;
}

static int g_open_tab_pending = -1;

extern "C" void port_menu_open_tab(const char* id)
{
    for (int i = 0; i < TAB_COUNT; i++) {
        if (strcmp(id, kTabIds[i]) == 0) {
            if (!g_ready) {
                g_open_tab_pending = i;
                return;
            }
            g_shared.request_tab = i;
            g_shared.request_focus = i; /* opened by the program: the tab's main item takes the navigation (take_open_focus) */
            g_shared.request_focus_frame = ImGui::GetCurrentContext() != nullptr ? ImGui::GetFrameCount() : -1;
            g_shared.panel = true;
            shell_set_search("");
            port_menu_set_open(1);
            return;
        }
    }
}

void menu::set_open(bool want, bool animate)
{
    if (want == g_shared.open || !g_ready) {
        return;
    }
    g_shared.open = want;
    if (want) {
        shell_opened(animate);
    } else {
        shell_closed(animate);
    }
    if (animate) {
        port_menu_sound(want ? PORT_MENU_SOUND_OPEN : PORT_MENU_SOUND_CLOSE); /* the player's own toggle (F1, Back held, Esc or B) */
    }
    if (!want) {
        g_shared.request_focus = -1;
        g_shared.focus_first = false;
        controls_cancel_capture();
        port_input_set_blocked(0);
        if (port_settings_dirty()) {
            port_settings_save(); /* what was changed in the menu is on disk when it closes */
        }
    } else {
        port_input_set_blocked(port_settings_get_int("menu.block_input"));
    }
}

extern "C" void port_menu_set_open(int open)
{
    set_open(open != 0, false); /* the program or a script: no slide */
}

extern "C" void port_menu_handle_event(const struct AuroraEvent* event)
{
    if (!g_ready || event->type != AURORA_SDL_EVENT) {
        return;
    }
    if (event->sdl.type == SDL_EVENT_KEY_DOWN && !event->sdl.key.repeat) {
        int sc = toggle_scancode();

        if (sc == 0 || (int)event->sdl.key.scancode != sc || controls_capturing()) {
            return; /* while a rebind waits, the key belongs to it */
        }
        if (ImGui::GetCurrentContext() != nullptr && ImGui::GetIO().WantTextInput) {
            return; /* typing in a field */
        }
        set_open(!g_shared.open, true);
    }
}

extern "C" void port_menu_frame_begin(int game_frame)
{
    if (!g_ready) {
        return;
    }
    g_shared.game_frame = game_frame;
    dev_frame_begin(game_frame);
}

extern "C" void port_menu_frame_draw(int game_frame)
{
    static unsigned saved_generation;
    static uint64_t changed_ns;

    if (!g_ready || ImGui::GetCurrentContext() == nullptr) {
        return;
    }
    g_shared.game_frame = game_frame;
    theme_sync();
    run_script(game_frame);
    help_disc_poll();
    {
        uint64_t t = now_ns();
        double dt = g_last_frame_ns != 0 ? (double)(t - g_last_frame_ns) * 1e-9 : 0.0;

        g_last_frame_ns = t;
        if (port_settings_get_int("menu.gamepad_open") && back_hold_step(g_back, gamepad_back_pressed(), dt)) {
            set_open(!g_shared.open, true);
            toast(g_shared.open ? "Menu opened (hold Back to close)" : "Menu closed");
        }
    }
    if (g_shared.open) {
        port_input_set_blocked(port_settings_get_int("menu.block_input")); /* follows the setting while the menu is up */
        /* Settings edited in the menu reach the file shortly after the last change (a crash must not lose them). */
        if (port_settings_generation() != saved_generation) {
            saved_generation = port_settings_generation();
            changed_ns = now_ns();
        } else if (changed_ns != 0 && now_ns() - changed_ns > 700000000ull) {
            changed_ns = 0;
            if (port_settings_dirty()) {
                port_settings_save();
            }
        }
    }
    controls_frame();
    dev_frame_hook(game_frame);
    port_vs_draw_backdrop(); /* versus: covers the debug-menu root the rounds start from (port_versus_ui.cpp) */
    port_vs_view_draw();     /* versus: the win screen after each round, on the backdrop (port_vs_view_ui.cpp, OV6) */
    port_vs_cam_draw_hint(); /* versus: the free camera's hint line (port_vs_cam_ui.cpp, VSCAM) */
    if (g_open_tab_pending >= 0) {
        g_shared.request_tab = g_open_tab_pending; /* port_menu_open_tab before the menu was ready */
        g_shared.request_focus = g_open_tab_pending;
        g_shared.request_focus_frame = -1;
        g_shared.panel = true;
        g_open_tab_pending = -1;
        port_menu_set_open(1);
    }
    if (!dev_hide_menu_for_shot()) {
        draw_shell(); /* the panel, also while it slides out after closing */
    }
    dev_draw_route_view();
    dev_draw_overlay();
    draw_versus_overlays(); /* online versus: the waiting notice, the hidden menu's note, the guest's banner */
    draw_ff_indicator();
    draw_shader_message();
    draw_cardjump();
    draw_toasts();
}

extern "C" void port_menu_frame_end(void)
{
    if (g_ready) {
        dev_frame_end();
        theme_frame_end(); /* a new menu size or window size has settled: the fonts at the new pixel size */
    }
}

extern "C" void port_menu_test_force_text_input(int on)
{
    if (ImGui::GetCurrentContext() != nullptr) {
        ImGui::GetIO().WantTextInput = on != 0;
    }
}

extern "C" void port_menu_test_force_capture_mouse(int on)
{
    if (ImGui::GetCurrentContext() != nullptr) {
        ImGui::GetIO().WantCaptureMouse = on != 0;
    }
}

extern "C" void port_menu_test_begin_capture(int slot, int keyboard)
{
    controls_begin_capture(slot, keyboard != 0);
}

extern "C" void port_menu_test_cancel_capture(void)
{
    controls_cancel_capture();
}

extern "C" int port_menu_test_capturing(void)
{
    return controls_capturing() ? 1 : 0;
}

extern "C" void port_menu_test_pump(void)
{
    controls_frame();
}

extern "C" int port_menu_test_back_hold(const int* pressed, const double* seconds, int steps)
{
    BackHold b;
    int fired = 0;

    for (int i = 0; i < steps; i++) {
        fired += back_hold_step(b, pressed[i] != 0, seconds[i]) ? 1 : 0;
    }
    return fired;
}

extern "C" int port_menu_test_gamepad_back(void)
{
    return gamepad_back_pressed() ? 1 : 0;
}

extern "C" int port_menu_test_toggle_scancode(void)
{
    return toggle_scancode();
}

extern "C" void port_menu_shutdown(void)
{
    if (g_ready && g_shared.open) {
        port_menu_set_open(0);
    }
}
