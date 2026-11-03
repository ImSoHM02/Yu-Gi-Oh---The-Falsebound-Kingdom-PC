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
#include "port_mods.h"
#include "port_paths.h"
#include "port_settings.h"
#include "port_shadermsg.h"
#include "port_versus.h"
#include "port_vs_online.h"
#include "port_vs_view.h"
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
float g_font_scale_base = 1.0f; /* the scale the font atlas was built at */
float g_applied_scale;    /* the scale the style is at */
ImGuiStyle g_base_style;  /* the theme at scale 1 */
ImVec4 g_accent = ImVec4(0.96f, 0.76f, 0.26f, 1.0f);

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

namespace {
bool g_panel_appearing; /* the settings window's first frame: its own navigation start (the first tab) is still to be applied */
}

bool take_open_focus(const char* what)
{
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    ImGuiID id = ImGui::GetItemID();

    if (g_shared.request_focus < 0 || g_shared.request_focus != g_shared.tab || g_panel_appearing || id == 0 ||
        ImGui::GetFrameCount() <= g_shared.request_focus_frame) {
        return false; /* (asked in this frame: the old screen's button that was just pressed, drawn before the new screen) */
    }
    /* as a click on the item does (ButtonBehavior), with the navigation frame shown: Enter, Space or the pad's A press it */
    ImGui::FocusWindow(window);
    ImGui::SetFocusID(id, window);
    ImGui::SetNavCursorVisible(true);
    g_shared.request_focus = -1;
    g_shared.focus_first = false;
    printf("[menu] the %s tab opened by itself: the navigation is on %s\n", kTabNames[g_shared.tab], what);
    return true;
}

ImVec4 accent()
{
    return g_accent;
}

/* ---- scale and theme ---------------------------------------------------------------------------------------- */

namespace {

float window_height_points()
{
    AuroraWindowSize s = aurora_get_window_size();

    return s.height != 0 ? (float)s.height : 960.0f;
}

float auto_scale()
{
    float h = window_height_points();
    float s = h / 900.0f;

    return s < 0.85f ? 0.85f : (s > 2.5f ? 2.5f : s);
}

void build_theme(ImGuiStyle& st)
{
    ImVec4* c = st.Colors;
    const ImVec4 acc = g_accent;
    const ImVec4 acc_dim(0.78f, 0.60f, 0.16f, 1.0f);

    ImGui::StyleColorsDark(&st);
    st.WindowRounding = 6.0f;
    st.ChildRounding = 4.0f;
    st.FrameRounding = 4.0f;
    st.PopupRounding = 5.0f;
    st.GrabRounding = 4.0f;
    st.TabRounding = 4.0f;
    st.ScrollbarRounding = 6.0f;
    st.WindowBorderSize = 1.0f;
    st.FrameBorderSize = 0.0f;
    st.PopupBorderSize = 1.0f;
    st.WindowPadding = ImVec2(12.0f, 10.0f);
    st.FramePadding = ImVec2(8.0f, 4.0f);
    st.ItemSpacing = ImVec2(8.0f, 7.0f);
    st.ItemInnerSpacing = ImVec2(6.0f, 4.0f);
    st.IndentSpacing = 18.0f;
    st.GrabMinSize = 12.0f;
    st.WindowTitleAlign = ImVec2(0.0f, 0.5f);
    st.SeparatorTextBorderSize = 1.0f;
    st.SeparatorTextPadding = ImVec2(10.0f, 3.0f);

    c[ImGuiCol_Text] = ImVec4(0.92f, 0.93f, 0.95f, 1.0f);
    c[ImGuiCol_TextDisabled] = ImVec4(0.52f, 0.54f, 0.60f, 1.0f);
    c[ImGuiCol_WindowBg] = ImVec4(0.075f, 0.080f, 0.105f, 0.96f);
    c[ImGuiCol_ChildBg] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
    c[ImGuiCol_PopupBg] = ImVec4(0.090f, 0.095f, 0.125f, 0.98f);
    c[ImGuiCol_Border] = ImVec4(0.24f, 0.25f, 0.32f, 0.9f);
    c[ImGuiCol_FrameBg] = ImVec4(0.135f, 0.145f, 0.190f, 1.0f);
    c[ImGuiCol_FrameBgHovered] = ImVec4(0.185f, 0.195f, 0.255f, 1.0f);
    c[ImGuiCol_FrameBgActive] = ImVec4(0.225f, 0.235f, 0.305f, 1.0f);
    c[ImGuiCol_TitleBg] = ImVec4(0.060f, 0.064f, 0.085f, 1.0f);
    c[ImGuiCol_TitleBgActive] = ImVec4(0.100f, 0.105f, 0.140f, 1.0f);
    c[ImGuiCol_MenuBarBg] = ImVec4(0.065f, 0.070f, 0.095f, 0.97f);
    c[ImGuiCol_CheckMark] = acc;
    c[ImGuiCol_SliderGrab] = acc_dim;
    c[ImGuiCol_SliderGrabActive] = acc;
    c[ImGuiCol_Button] = ImVec4(0.17f, 0.18f, 0.24f, 1.0f);
    c[ImGuiCol_ButtonHovered] = ImVec4(0.24f, 0.25f, 0.33f, 1.0f);
    c[ImGuiCol_ButtonActive] = ImVec4(0.30f, 0.31f, 0.41f, 1.0f);
    c[ImGuiCol_Header] = ImVec4(0.18f, 0.19f, 0.26f, 1.0f);
    c[ImGuiCol_HeaderHovered] = ImVec4(0.25f, 0.26f, 0.35f, 1.0f);
    c[ImGuiCol_HeaderActive] = ImVec4(0.30f, 0.31f, 0.42f, 1.0f);
    c[ImGuiCol_Separator] = ImVec4(0.24f, 0.25f, 0.32f, 1.0f);
    c[ImGuiCol_Tab] = ImVec4(0.11f, 0.12f, 0.16f, 1.0f);
    c[ImGuiCol_TabHovered] = ImVec4(0.30f, 0.27f, 0.14f, 1.0f);
    c[ImGuiCol_TabSelected] = ImVec4(0.26f, 0.23f, 0.11f, 1.0f);
    c[ImGuiCol_TabSelectedOverline] = acc;
    c[ImGuiCol_TabDimmed] = ImVec4(0.09f, 0.10f, 0.13f, 1.0f);
    c[ImGuiCol_TabDimmedSelected] = ImVec4(0.20f, 0.18f, 0.09f, 1.0f);
    c[ImGuiCol_TextSelectedBg] = ImVec4(acc.x, acc.y, acc.z, 0.30f);
    c[ImGuiCol_NavCursor] = acc;
    c[ImGuiCol_PlotLines] = ImVec4(0.55f, 0.72f, 0.95f, 1.0f);
    c[ImGuiCol_PlotHistogram] = acc_dim;
    c[ImGuiCol_ScrollbarBg] = ImVec4(0.05f, 0.055f, 0.075f, 0.6f);
    c[ImGuiCol_ScrollbarGrab] = ImVec4(0.22f, 0.23f, 0.30f, 1.0f);
}

} // namespace

float ui_scale()
{
    float user = port_settings_get_float("menu.scale");

    return auto_scale() * (user > 0.1f ? user : 1.0f);
}

namespace {

/* Applies the scale: the style from the scale-1 theme, the font by the global scale (the atlas stays at the size it was built at). */
void sync_scale()
{
    float s = ui_scale();

    if (std::fabs(s - g_applied_scale) < 0.005f) {
        return;
    }
    ImGuiStyle& st = ImGui::GetStyle();

    st = g_base_style;
    st.ScaleAllSizes(s);
    ImGui::GetIO().FontGlobalScale = s / g_font_scale_base;
    g_applied_scale = s;
}

} // namespace

/* ---- widgets over the settings store ---------------------------------------------------------------------------- */

namespace {

void show_tooltip(const char* text)
{
    ImGui::BeginTooltip();
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0f);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}

} // namespace

void tooltip(const char* text)
{
    if (text == nullptr || text[0] == '\0') {
        return;
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayShort)) {
        show_tooltip(text);
    }
}

void section(const char* title)
{
    ImGui::Spacing();
    ImGui::SeparatorText(title);
}

/* A row of a tab: the label on the left, the widget at a fixed column on the right. Returns whether the label is hovered. */
bool row_label(const char* text)
{
    float x0 = ImGui::GetCursorPosX();
    float avail = ImGui::GetContentRegionAvail().x;
    float col = std::min(avail * 0.40f, ImGui::GetFontSize() * 15.0f);

    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(text);
    bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayShort);

    ImGui::SameLine(x0 + col);
    ImGui::SetNextItemWidth(std::max(ImGui::GetFontSize() * 6.0f, std::min(avail - col, ImGui::GetFontSize() * 18.0f)));
    return hovered;
}

namespace {

struct Row {
    const PortSettingDef* def = nullptr;
    bool forced = false;
    bool label_hovered = false;
    char id[128];
};

bool begin_row(const char* key, const char* label, Row& r)
{
    r.def = port_settings_find(key);
    if (r.def == nullptr) {
        ImGui::TextDisabled("(setting %s is not registered)", key);
        return false;
    }
    r.forced = port_settings_overridden(key) != 0;
    snprintf(r.id, sizeof(r.id), "##%s", key);
    if (r.forced) {
        ImGui::BeginDisabled();
    }
    r.label_hovered = row_label(label != nullptr ? label : r.def->label);
    return true;
}

void end_row(const Row& r)
{
    const PortSettingDef* d = r.def;
    std::string tip = d->help != nullptr ? d->help : "";
    bool widget_hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayShort);

    if (r.forced) {
        ImGui::EndDisabled();
        char env[96];

        port_settings_env_name(d->key, env, sizeof(env));
        tip += tip.empty() ? "" : "\n\n";
        tip += port_settings_source(d->key) == PORT_SETTING_FROM_ENV
                   ? std::string("Forced for this run by the environment variable ") + env + "."
                   : std::string("Forced for this run by a command-line flag.");
        tip += "\nThe value in the settings file is not changed.";
    } else if ((d->flags & PORT_SETTING_RESTART) != 0) {
        tip += tip.empty() ? "" : "\n\n";
        tip += "Read once when the game starts: a change applies after the next start.";
    }
    if ((widget_hovered || r.label_hovered) && !tip.empty()) {
        show_tooltip(tip.c_str());
    }
    if (!r.forced && ImGui::BeginPopupContextItem()) {
        if (ImGui::MenuItem("Reset to default")) {
            port_settings_reset(d->key);
        }
        ImGui::EndPopup();
    }
    if (restart_pending(d)) {
        ImGui::SameLine();
        ImGui::TextColored(g_accent, "restart to apply");
    }
}

} // namespace

bool setting_bool(const char* key, const char* label)
{
    Row r;
    bool changed = false;

    if (!begin_row(key, label, r)) {
        return false;
    }
    bool v = port_settings_get_int(key) != 0;

    if (ImGui::Checkbox(r.id, &v)) {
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

    if (!begin_row(key, label, r)) {
        return false;
    }
    int cur = port_settings_get_int(key);
    const char* const* names = r.def->names;
    const char* preview = names != nullptr && cur >= 0 ? names[cur] : "";

    if (ImGui::BeginCombo(r.id, preview)) {
        for (int i = 0; names != nullptr && names[i] != nullptr; i++) {
            if (ImGui::Selectable(names[i], i == cur)) {
                port_settings_set_int(key, i);
                changed = true;
            }
            if (i == cur) {
                ImGui::SetItemDefaultFocus();
            }
        }
        ImGui::EndCombo();
    }
    end_row(r);
    return changed;
}

bool setting_int(const char* key, const char* label, const char* format)
{
    Row r;
    bool changed = false;

    if (!begin_row(key, label, r)) {
        return false;
    }
    int v = port_settings_get_int(key);

    if (ImGui::SliderInt(r.id, &v, r.def->min, r.def->max, format, ImGuiSliderFlags_AlwaysClamp)) {
        changed = port_settings_set_int(key, v) != 0;
    }
    end_row(r);
    return changed;
}

bool setting_float(const char* key, const char* label, const char* format, float display_scale)
{
    Row r;
    bool changed = false;

    if (!begin_row(key, label, r)) {
        return false;
    }
    float v = port_settings_get_float(key) * display_scale;

    if (ImGui::SliderFloat(r.id, &v, r.def->fmin * display_scale, r.def->fmax * display_scale, format,
                           ImGuiSliderFlags_AlwaysClamp)) {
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
    const char* custom = "custom";

    snprintf(preview, sizeof(preview), "%dx%d", w, h);
    for (const Preset& p : kPresets) {
        if (p.w == w && p.h == h) {
            custom = nullptr;
        }
    }
    if (fullscreen || forced) {
        ImGui::BeginDisabled();
    }
    row_label("Window size");
    if (ImGui::BeginCombo("##preset", custom != nullptr ? custom : preview)) {
        for (const Preset& p : kPresets) {
            char label[32];

            snprintf(label, sizeof(label), "%dx%d%s", p.w, p.h, p.w * 3 == p.h * 4 ? "  (4:3)" : (p.w * 9 == p.h * 16 ? "  (16:9)" : ""));
            if (ImGui::Selectable(label, p.w == w && p.h == h)) {
                port_settings_set_int("display.width", p.w);
                port_settings_set_int("display.height", p.h);
            }
        }
        ImGui::EndCombo();
    }
    if (fullscreen || forced) {
        ImGui::EndDisabled();
    }
    tooltip(forced ? "Forced for this run by a command-line flag or PORT_DISPLAY_WIDTH / PORT_DISPLAY_HEIGHT."
                   : (fullscreen ? "Not used while fullscreen." : "Size of the window's drawing area when not fullscreen. Dragging the window's edge works too; the size is remembered when the game exits."));
    {
        /* exact values: Enter applies (typing a number must not resize the window at every digit) */
        if (fullscreen || forced) {
            ImGui::BeginDisabled();
        }
        row_label("Exact size");
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
        bool apply = ImGui::InputInt("##width", &w, 0, 0, ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::SameLine();
        ImGui::TextUnformatted("x");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
        apply |= ImGui::InputInt("##height", &h, 0, 0, ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::SameLine();
        ImGui::TextDisabled("press Enter to apply");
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

} // namespace

void draw_graphics_tab()
{
    section("Display");
    setting_enum("display.aspect");
    {
        bool wide = port_settings_get_int("display.aspect") == PORT_ASPECT_WIDE;

        if (!wide) {
            ImGui::BeginDisabled();
        }
        setting_enum("display.hud_anchor");
        if (!wide) {
            ImGui::EndDisabled();
            tooltip("Only used with the aspect ratio set to wide.");
        }
    }
    setting_bool("display.fullscreen");
    ImGui::SameLine();
    ImGui::TextDisabled("Alt+Enter, F11");
    window_size_controls();
    setting_bool("display.remember_window");

    section("Rendering");
    setting_enum("graphics.resolution");
    {
        bool native = port_settings_get_int("graphics.resolution") == 0;

        if (native) {
            ImGui::BeginDisabled();
        }
        setting_enum("graphics.filter");
        if (native) {
            ImGui::EndDisabled();
            tooltip("Only used with a fixed internal resolution (1x to 4x).");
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

        AuroraGetRenderSize(&rw, &rh);
        ImGui::TextDisabled("Window %ux%u  |  rendering %ux%u  |  %s%s", s.native_fb_width, s.native_fb_height, rw, rh,
                            backend_name(),
                            (SDL_GetWindowFlags(aurora_get_window()) & SDL_WINDOW_FULLSCREEN) != 0 ? "  |  fullscreen" : "");
    }
    ImGui::Spacing();
    if (ImGui::Button("Reset graphics to defaults")) {
        static const char* const keys[] = { "display.aspect", "display.hud_anchor", "display.fullscreen", "display.width",
                                            "display.height", "display.remember_window", "graphics.resolution",
                                            "graphics.filter", "graphics.vsync", "graphics.msaa", "graphics.backend",
                                            "graphics.shader_message", "menu.scale" };

        for (const char* k : keys) {
            if (!port_settings_overridden(k)) {
                port_settings_reset(k);
            }
        }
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
    ImGui::Spacing();
    if (port_audio_output_disabled()) {
        ImGui::TextColored(g_accent, "Audio output is off for this run (--mute, PORT_AUDIO=0 or PORT_TURBO).");
        ImGui::TextDisabled("The levels still apply to a WAV dump (--audio-wav).");
        ImGui::Spacing();
    }
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("Music is the sound driver's streamed sounds (the title jingle, map and battle music, fanfares); sound "
                        "effects are its one-shot sounds (menu sounds, attacks, hits, monster cries). The two are told apart by the "
                        "driver's own voice flags. The game's own sound options (stereo, mono) are separate and unchanged.");
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    if (ImGui::Button("Reset audio to defaults")) {
        static const char* const keys[] = { "audio.master", "audio.music", "audio.sfx", "audio.mute" };

        for (const char* k : keys) {
            if (!port_settings_overridden(k)) {
                port_settings_reset(k);
            }
        }
    }
}

/* ---- Enhancements, Mods ------------------------------------------------------------------------------------- */

void draw_enhancements_tab()
{
    section("Frame rate");
    setting_enum("graphics.fps");
    {
        bool fast = port_settings_get_int("graphics.fps") != 0;

        if (!fast) {
            ImGui::BeginDisabled();
        }
        setting_bool("graphics.interpolation");
        if (!fast) {
            ImGui::EndDisabled();
            tooltip("Only used with a frame rate above 30.");
        }
    }
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("The game's logic, sound and timing always run at the original 30 ticks per second. Above 30, the frames "
                        "between two ticks are the last tick drawn again with the movement interpolated, so the picture is smooth "
                        "but one tick (33 ms) behind the game. With interpolation off they are exact repeats of the latest tick. "
                        "Display follows the monitor (VSync is turned on for it); unlimited draws as fast as the machine allows.");
    ImGui::PopTextWrapPos();
    {
        PortMenuFrameStats st;

        port_menu_frame_stats(&st);
        ImGui::TextDisabled("Showing %.1f frames per second; the game runs 30 ticks per second.", st.fps);
    }

    section("Battle effects");
    setting_enum("effects.mode");
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("The attack and magic effects of a battle are code in the game's effect modules. Those that have been decompiled "
                        "run; the others finish at once (no picture, no hit sound). \"stub\" turns all of them off. The choice is made "
                        "when a battle loads an effect, so it applies from the next effect on. See docs/effects.md.");
    ImGui::PopTextWrapPos();

    section("Fast forward");
    {
        const char* key = port_settings_get_string("ff.key");
        const char* pad = port_settings_get_string("ff.pad");

        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextWrapped("Hold %s%s%s to run the game %dx faster: the game's own ticks run %d times as fast, only the last of every %d is drawn, "
                           "and the sound is off while it runs. Let go and it is back at the normal speed at once. It does not act during "
                           "movies or on the pause screen; frame generation is off while it is held. The key, the gamepad button and the speed "
                           "are in the Controls tab.",
                           key[0] != '\0' ? key : "(no key bound)", pad[0] != '\0' ? " or the gamepad's " : "", pad[0] != '\0' ? pad : "",
                           port_settings_get_int("ff.speed"), port_settings_get_int("ff.speed"), port_settings_get_int("ff.speed"));
        ImGui::PopTextWrapPos();
    }

    section("Cheats");
    ImGui::BulletText("Gold, monster and marshal levels, an invincible side and one-hit wins: see the Cheats tab (all off by default).");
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
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextWrapped("Disc image: %s", port_disc_path()[0] != '\0' ? port_disc_path() : "(none)");
    ImGui::TextDisabled("Chosen by: %s", port_disc_source_name(port_disc_source()));
    port_doldata_counts(&changed);
    switch (port_doldata_source()) {
    case PORT_DOL_RETAIL: ImGui::TextDisabled("Its main.dol: the retail one (USA, GYFEA4)"); break;
    case PORT_DOL_CHANGED:
        ImGui::TextDisabled("Its main.dol: edited (%d of %d tables changed from the retail game; every table passed its check)", changed,
                            (int)PDT_COUNT);
        break;
    default: ImGui::TextDisabled("Its main.dol: not read"); break;
    }
    ImGui::BeginDisabled(port_disc_change_pending() != 0);
    if (ImGui::Button("Change disc...")) {
        port_disc_change_begin(aurora_get_window());
    }
    ImGui::EndDisabled();
    tooltip("Choose another disc image (USA, GYFEA4). It is saved as disc.path and used from the next start; --disc and YUGIOH_DISC "
            "still come first.");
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
            ImGui::TextColored(g_accent, "%s", g_change_msg.c_str());
        } else {
            ImGui::TextWrapped("%s", g_change_msg.c_str());
        }
    }
    if (v.state == PORT_DISC_VERIFY_RUNNING) {
        char overlay[64];
        float f = v.total > 0 ? (float)((double)v.done / (double)v.total) : 0.0f;

        snprintf(overlay, sizeof(overlay), "%.0f%%", f * 100.0f);
        ImGui::ProgressBar(f, ImVec2(-1.0f, 0.0f), overlay);
    } else if (v.state == PORT_DISC_VERIFY_MATCH) {
        ImGui::TextColored(g_accent, "%s", v.msg);
    } else if (v.state == PORT_DISC_VERIFY_DIFFERS || v.state == PORT_DISC_VERIFY_ERROR) {
        ImGui::TextWrapped("%s", v.msg);
    }
    ImGui::PopTextWrapPos();
}

/* Where the game's own files are (port_paths.h, release blocker R7). */
void draw_help_files()
{
    char card[1100];
    const char* crash_dir = port_crash_report_dir();

    section("Files");
    ImGui::PushTextWrapPos(0.0f);
    if (port_paths_portable()) {
        ImGui::TextDisabled("Portable: the settings and mods go next to the game's executable unless moved by a setting or flag.");
    } else {
        ImGui::TextDisabled("The game's folder cannot be written: the settings and mods go to your user folder unless moved by a setting or flag.");
    }
    ImGui::TextWrapped("Settings file: %s", port_settings_path());
    ImGui::TextWrapped("Mods folder: %s", port_mods_ui_dir());
    if (port_card_slot_a_path(card, (int)sizeof(card))) {
        ImGui::TextWrapped("Saves (memory card slot A): %s", card);
        if (port_card_set_aside_summary()[0] != '\0') {
            ImGui::TextWrapped("%s.", port_card_set_aside_summary());
        }
    } else {
        ImGui::TextWrapped("Saves (memory card): %s", port_card_directory()[0] != '\0' ? port_card_directory() : port_paths_user_dir());
    }
    if (crash_dir != nullptr && crash_dir[0] != '\0') {
        ImGui::TextWrapped("If the game crashes, a report is written to: %s", crash_dir);
    }
    ImGui::PopTextWrapPos();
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
    ImGui::TextColored(g_accent, "Yu-Gi-Oh! The Falsebound Kingdom, PC port");
    ImGui::Text("Version %s", PORT_VERSION_STRING);
    ImGui::TextDisabled("Dear ImGui %s   |   %s", IMGUI_VERSION, backend_name());

    draw_help_disc();
    draw_help_files();

    section("Keys");
    {
        const int sc = toggle_scancode();

        snprintf(key, sizeof(key), "%s", sc != 0 ? SDL_GetScancodeName((SDL_Scancode)sc) : "(none)");
    }
    ImGui::BulletText("%s: show or hide this menu (rebind it in Controls)", key);
    ImGui::BulletText("Alt+Enter or F11: fullscreen");
    if (port_settings_get_int("input.card_jumps")) {
        ImGui::BulletText("Monster grid (Team Make Up, challenge): Page Up / Page Down a screen, Home / End the first and last entry, type a "
                          "number to go to it (Enter or a short pause confirms, Esc cancels); gamepad: Z with the main stick pages ten "
                          "times as far (up, down) or goes to the first or last entry (left, right)");
    }
    if (port_developer_mode()) {
        ImGui::BulletText("%s: save the flight recorder's last seconds of frames to a folder (Developer tab; off by default, it keeps frames in memory)",
                          port_settings_get_string("dev.flight_key"));
    }
    ImGui::BulletText("Gamepad: hold Back (Select) for one second to show or hide this menu");
    ImGui::BulletText("The game keeps running behind the menu; its pad input is paused while the menu is open");
    ImGui::BulletText("Right-click a setting to reset it to its default");

    section("Credits");
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextWrapped("A native port built on a decompilation of the GameCube game (USA, GYFEA4). Aurora, a GameCube SDK "
                       "reimplementation, provides the platform layer. Dear ImGui draws this menu. HSD and Dolphin SDK source "
                       "is adapted from the Super Smash Bros. Melee decompilation (doldecomp/melee); see CREDITS.md for the full "
                       "list.");
    ImGui::PopTextWrapPos();
}

/* ---- panel and bar ---------------------------------------------------------------------------------------------- */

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
}

void draw_bar()
{
    if (!ImGui::BeginMainMenuBar()) {
        return;
    }
    ImGui::TextColored(g_accent, "Yu-Gi-Oh! FK");
    ImGui::TextDisabled("|");
    if (ImGui::BeginMenu("Settings")) {
        if (ImGui::MenuItem("Graphics")) open_tab(TAB_GRAPHICS);
        if (ImGui::MenuItem("Audio")) open_tab(TAB_AUDIO);
        if (ImGui::MenuItem("Controls")) open_tab(TAB_CONTROLS);
        ImGui::Separator();
        if (ImGui::MenuItem("Save settings now")) {
            if (port_settings_save()) {
                toast("Settings saved to %s", port_settings_path());
            }
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Enhancements")) {
        ImGui::MenuItem("Frame rate, battle effects, fast forward", nullptr, false, false);
        ImGui::Separator();
        if (ImGui::MenuItem("Open page")) open_tab(TAB_ENHANCEMENTS);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Cheats")) {
        bool on = port_cheats_enabled() != 0;

        if (ImGui::MenuItem(port_cheats_locked() ? "Enable cheats (off in online versus)" : "Enable cheats (this run only)", nullptr, on,
                            !port_cheats_locked())) {
            port_cheats_set_enabled(!on);
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Open page")) open_tab(TAB_CHEATS);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Mods")) {
        PortModIndexInfo live;
        char text[96];

        if (port_mods_ui_installed(&live) && live.active_mods > 0) {
            snprintf(text, sizeof(text), "%d mod(s) loaded", live.active_mods);
        } else {
            snprintf(text, sizeof(text), "No mods loaded");
        }
        ImGui::MenuItem(text, nullptr, false, false);
        ImGui::Separator();
        if (ImGui::MenuItem("Open page")) open_tab(TAB_MODS);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Versus")) { /* online versus (port_menu_versus.cpp) */
        if (ImGui::MenuItem("Open page")) open_tab(TAB_VERSUS);
        ImGui::EndMenu();
    }
    if (port_developer_mode() && ImGui::BeginMenu("Developer")) { /* only with --developer (release blocker R13) */
        bool overlay = port_settings_get_int("dev.overlay") != 0;

        if (ImGui::MenuItem("Frame rate overlay", nullptr, overlay)) {
            port_settings_set_int("dev.overlay", overlay ? 0 : 1);
        }
        if (ImGui::MenuItem("Take screenshot")) {
            dev_request_screenshot();
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Open page")) open_tab(TAB_DEVELOPER);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Help")) {
        if (ImGui::MenuItem("About")) open_tab(TAB_HELP);
        ImGui::EndMenu();
    }
    {
        PortMenuFrameStats st;
        char right[96];
        const int sc = toggle_scancode();

        port_menu_frame_stats(&st);
        snprintf(right, sizeof(right), "%.0f fps    %s closes this menu", st.fps, sc != 0 ? SDL_GetScancodeName((SDL_Scancode)sc) : "(unbound)");
        ImGui::SameLine(ImGui::GetWindowWidth() - ImGui::CalcTextSize(right).x - ImGui::GetStyle().WindowPadding.x * 2.0f);
        ImGui::TextDisabled("%s", right);
    }
    ImGui::EndMainMenuBar();
}

void draw_panel()
{
    ImGuiIO& io = ImGui::GetIO();
    float s = ui_scale();
    float bar_h = ImGui::GetFrameHeight();

    if (!g_shared.panel) {
        return;
    }
    ImGui::SetNextWindowPos(ImVec2(10.0f * s, bar_h + 10.0f * s), ImGuiCond_Appearing);
    ImGui::SetNextWindowSize(ImVec2(std::min(700.0f * s, io.DisplaySize.x - 20.0f * s),
                                    std::min(610.0f * s, io.DisplaySize.y - bar_h - 20.0f * s)),
                             ImGuiCond_Appearing);
    ImGui::SetNextWindowSizeConstraints(ImVec2(420.0f * s, 260.0f * s), ImVec2(io.DisplaySize.x, io.DisplaySize.y));
    if (ImGui::Begin("Settings", &g_shared.panel, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) {
        g_panel_appearing = ImGui::IsWindowAppearing();
        if (ImGui::BeginTabBar("##tabs", ImGuiTabBarFlags_FittingPolicyScroll)) {
            for (int i = 0; i < TAB_COUNT; i++) {
                ImGuiTabItemFlags flags = g_shared.request_tab == i ? ImGuiTabItemFlags_SetSelected : 0;

                if (i == TAB_DEVELOPER && !port_developer_mode()) {
                    continue; /* only with --developer (release blocker R13) */
                }

                if (ImGui::BeginTabItem(kTabNames[i], nullptr, flags)) {
                    g_shared.tab = i;
                    ImGui::BeginChild("##content", ImVec2(0, 0), ImGuiChildFlags_NavFlattened); /* keyboard and gamepad navigation go straight into it */
                    if (g_shared.request_scroll >= 0.0f) {
                        ImGui::SetScrollY(g_shared.request_scroll); /* --menu-script scroll=<pixels> */
                        g_shared.request_scroll = -1.0f;
                    }
                    if (g_shared.focus_first) {
                        g_shared.focus_first = false;
                        ImGui::SetKeyboardFocusHere(); /* take_open_focus: the tab named no main item */
                        ImGui::SetNavCursorVisible(true);
                        printf("[menu] the %s tab opened by itself: the navigation is on its first item\n", kTabNames[i]);
                    }
                    switch (i) {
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
                    if (g_shared.request_focus == i && !g_panel_appearing && g_shared.request_tab < 0 &&
                        ImGui::GetFrameCount() > g_shared.request_focus_frame) {
                        g_shared.request_focus = -1; /* no take_open_focus item this frame */
                        g_shared.focus_first = true;
                    } else if (g_shared.request_focus >= 0 && g_shared.request_focus != i && g_shared.request_tab < 0) {
                        g_shared.request_focus = -1; /* the player went to another tab first */
                    }
                    ImGui::EndChild();
                    ImGui::EndTabItem();
                }
            }
            ImGui::EndTabBar();
        }
        g_shared.request_tab = -1;
    }
    ImGui::End();
}

/* "FAST FORWARD x4" in the top left corner of the picture while hold-to-fast-forward is on (ff.indicator). It is drawn on the frames
 * that are shown, so it is on the screen for as long as the key is held and gone with the first normal frame after it. */
void draw_ff_indicator()
{
    if (!port_ff_active() || port_settings_get_int("ff.indicator") == 0 || dev_hide_menu_for_shot()) {
        return;
    }
    float s = ui_scale();
    char text[48];

    snprintf(text, sizeof(text), ">> FAST FORWARD x%d", port_ff_speed());
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    ImVec2 ts = ImGui::CalcTextSize(text);
    float top = g_shared.open ? ImGui::GetFrameHeight() + 8.0f * s : 10.0f * s;
    ImVec2 p0(12.0f * s, top);
    ImVec2 p1(p0.x + ts.x + 16.0f * s, p0.y + ts.y + 8.0f * s);

    dl->AddRectFilled(p0, p1, IM_COL32(0, 0, 0, 150), 4.0f * s);
    dl->AddText(ImVec2(p0.x + 8.0f * s, p0.y + 4.0f * s), ImGui::GetColorU32(g_accent), text);
}

/* "Preparing shaders 312 / 749" over a thin progress bar in the bottom right corner of the window while Aurora compiles pipelines
 * (port_shadermsg.c decides when; graphics.shader_message; pipeline-seed.md "The shader message"). The window's corner: in widescreen
 * that is the picture's corner, at 4:3 in a wider window the black bar's, where it covers nothing. */
void draw_shader_message()
{
    PortShaderMsg m;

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
    ImVec2 ts = ImGui::CalcTextSize(widest);
    /* One low line, text and bar side by side: it stays below the battle's corner status plates and attack names, which end at
     * about 95% of the window's height (the menu's size follows the window's height as the game's picture does). */
    float pad_x = 8.0f * s, pad_y = 3.0f * s, gap = 10.0f * s, bar_w = 90.0f * s, bar_h = 4.0f * s, margin = 6.0f * s;
    ImVec2 p1(io.DisplaySize.x - margin, io.DisplaySize.y - margin);
    ImVec2 p0(p1.x - pad_x - ts.x - gap - bar_w - pad_x, p1.y - ts.y - 2.0f * pad_y);
    ImVec2 b0(p1.x - pad_x - bar_w, (p0.y + p1.y - bar_h) * 0.5f);
    ImVec2 b1(p1.x - pad_x, b0.y + bar_h);
    float pad = pad_x;
    float frac = m.total > 0 ? (float)m.done / (float)m.total : 0.0f;
    ImVec4 text_col = ImGui::GetStyleColorVec4(ImGuiCol_Text);
    ImVec4 bar_col = g_accent;

    text_col.w *= m.alpha;
    bar_col.w *= m.alpha;
    dl->AddRectFilled(p0, p1, IM_COL32(0, 0, 0, (int)(150.0f * m.alpha)), 4.0f * s);
    dl->AddText(ImVec2(p0.x + pad, p0.y + pad_y), ImGui::GetColorU32(text_col), text);
    dl->AddRectFilled(b0, b1, IM_COL32(255, 255, 255, (int)(40.0f * m.alpha)), bar_h * 0.5f);
    if (frac > 0.0f) {
        dl->AddRectFilled(b0, ImVec2(b0.x + (b1.x - b0.x) * (frac < 1.0f ? frac : 1.0f), b1.y), ImGui::GetColorU32(bar_col),
                          bar_h * 0.5f);
    }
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
    ImFont* font = ImGui::GetFont();
    const float kx = io.DisplaySize.x / ww, ky = io.DisplaySize.y / wh;
    const int aspect = (int)port_display_aspect();
    /* a point of the game's 640 x 480 screen (y down) in ImGui's pixels */
    auto px = [&](float sx, float sy) {
        float wx = 0.0f, wy = 0.0f;

        port_mouse_view_to_window(sx - 320.0f, 240.0f - sy, ww, wh, aspect, &wx, &wy);
        return ImVec2(wx * kx, wy * ky);
    };
    const float unit = (px(0.0f, 480.0f).y - px(0.0f, 0.0f).y) / 480.0f; /* pixels per screen unit */

    if (o.prompt) {
        const float size = 24.0f * unit;
        const ImVec2 ts = font->CalcTextSizeA(size, 1.0e30f, 0.0f, o.text);
        const ImVec2 c = px(156.0f, 280.0f); /* the grid's middle (cells x 29..283, y 120..440) */
        const ImVec2 p0(c.x - ts.x * 0.5f - 14.0f * unit, c.y - ts.y * 0.5f - 9.0f * unit);
        const ImVec2 p1(c.x + ts.x * 0.5f + 14.0f * unit, c.y + ts.y * 0.5f + 9.0f * unit);

        dl->AddRectFilled(p0, p1, IM_COL32(0, 0, 0, 210), 6.0f * unit);
        dl->AddRect(p0, p1, ImGui::GetColorU32(g_accent), 6.0f * unit, 0, 2.0f * unit);
        dl->AddText(font, size, ImVec2(c.x - ts.x * 0.5f, c.y - ts.y * 0.5f), IM_COL32(255, 255, 255, 255), o.text);
    }
    if (o.indicator) {
        char a[16], b[16], text[48];
        const float size = 15.0f * unit;

        group_digits(o.entry, a, sizeof(a));
        group_digits(o.count, b, sizeof(b));
        snprintf(text, sizeof(text), "%s / %s", a, b);
        const ImVec2 ts = font->CalcTextSizeA(size, 1.0e30f, 0.0f, text);
        const ImVec2 r = px(283.0f, 465.0f); /* under the scroll bar (x 29..283, y 440..460) and the panel's frame, right-aligned with it */
        const ImVec2 p0(r.x - ts.x - 10.0f * unit, r.y);
        const ImVec2 p1(r.x, r.y + ts.y + 2.0f * unit);

        dl->AddRectFilled(p0, p1, IM_COL32(0, 0, 0, 150), 3.0f * unit);
        dl->AddText(font, size, ImVec2(p0.x + 5.0f * unit, p0.y + 1.0f * unit), IM_COL32(255, 255, 255, 230), text);
    }
}

void draw_toasts()
{
    uint64_t now = now_ns();
    ImGuiIO& io = ImGui::GetIO();
    float s = ui_scale();
    float y = io.DisplaySize.y - 16.0f * s;

    g_toasts.erase(std::remove_if(g_toasts.begin(), g_toasts.end(),
                                  [now](const Toast& t) { return t.expires_ns != 0 && t.expires_ns <= now; }),
                   g_toasts.end());
    if (dev_hide_menu_for_shot()) {
        return; /* the screenshot is the game alone; the toasts come back after it */
    }
    for (size_t i = 0; i < g_toasts.size(); i++) {
        char name[32];

        snprintf(name, sizeof(name), "##toast%zu", i);
        ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, y), ImGuiCond_Always, ImVec2(0.5f, 1.0f));
        ImGui::SetNextWindowBgAlpha(0.88f);
        ImGui::Begin(name, nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_AlwaysAutoResize |
                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
        ImGui::TextUnformatted(g_toasts[i].text.c_str());
        if (g_toasts[i].expires_ns == 0) {
            g_toasts[i].expires_ns = now + g_toasts[i].duration_ns;
        }
        y -= ImGui::GetWindowHeight() + 6.0f * s;
        ImGui::End();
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
      "where Take screenshot saves its PNG files; empty = a screenshots folder next to the game's executable" },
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
    float s = h / 900.0f;

    s = s < 0.85f ? 0.85f : (s > 2.5f ? 2.5f : s);
    g_font_scale_base = s;
    io.IniFilename = nullptr; /* the layout of the windows is not kept; the settings file is the one store */
    io.LogFilename = nullptr;
    /* The menu is used with the mouse, and also with the keyboard (arrows, Enter or Space, Esc) and the gamepad (D-pad, A, B):
     * navigation is on for both. It only takes the keyboard while a menu window has the focus, so a closed menu leaves every
     * key to the game. The gamepad path is not verified with hardware. */
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;

    ImFont* font = nullptr;
    char path[512] = "";
    const char* windir = getenv("WINDIR");

    if (windir != nullptr) {
        snprintf(path, sizeof(path), "%s/Fonts/segoeui.ttf", windir);
        if (file_exists(path)) {
            font = io.Fonts->AddFontFromFileTTF(path, 17.0f * s);
        }
    }
    if (font == nullptr) {
        ImFontConfig cfg;

        cfg.SizePixels = 15.0f * s;
        font = io.Fonts->AddFontDefault(&cfg);
    }
    ImGui::StyleColorsDark(&g_base_style);
    build_theme(g_base_style);
    ImGui::GetStyle() = g_base_style;
    g_applied_scale = 1.0f; /* the style is at scale 1; sync_scale scales it to the real size on the first frame */
    ImGui::GetIO().FontGlobalScale = 1.0f;
    g_ready = true;
}

} // namespace

/* ---- the script (test hook) ------------------------------------------------------------------------------------- */

namespace {

enum ScriptOp { OP_OPEN, OP_CLOSE, OP_TOGGLE, OP_TAB, OP_PANEL, OP_KEY_DOWN, OP_KEY_UP, OP_CAPTURE, OP_CANCEL, OP_TOAST, OP_SHOT, OP_VPAD, OP_CHEAT, OP_SCROLL, OP_DEBUGMENU, OP_DISC, OP_VSCHECK, OP_VERSUS };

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
            port_menu_set_open(1);
            return;
        }
    }
}

extern "C" void port_menu_set_open(int open)
{
    bool want = open != 0;

    if (want == g_shared.open || !g_ready) {
        return;
    }
    g_shared.open = want;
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
        port_menu_set_open(!g_shared.open);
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
    sync_scale();
    run_script(game_frame);
    help_disc_poll();
    {
        uint64_t t = now_ns();
        double dt = g_last_frame_ns != 0 ? (double)(t - g_last_frame_ns) * 1e-9 : 0.0;

        g_last_frame_ns = t;
        if (port_settings_get_int("menu.gamepad_open") && back_hold_step(g_back, gamepad_back_pressed(), dt)) {
            port_menu_set_open(!g_shared.open);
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
    if (g_open_tab_pending >= 0) {
        g_shared.request_tab = g_open_tab_pending; /* port_menu_open_tab before the menu was ready */
        g_shared.request_focus = g_open_tab_pending;
        g_shared.request_focus_frame = -1;
        g_shared.panel = true;
        g_open_tab_pending = -1;
        port_menu_set_open(1);
    }
    if (g_shared.open && !dev_hide_menu_for_shot()) {
        draw_bar();
        draw_panel();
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
