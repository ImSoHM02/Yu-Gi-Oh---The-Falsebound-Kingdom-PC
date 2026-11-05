/*
 * The settings menu's look: the palette, the fonts (built at the exact pixel size the menu is shown at), the style, and the
 * components every category draws with (cards, rows, switches, sliders, select boxes, icons) plus the widgets over the settings
 * store (setting_bool and friends). The panel itself (sidebar, search, footer, navigation) is port_menu_shell.cpp.
 * docs/settings-menu.md, "Layout" and "Font".
 */
#include "port_menu_internal.hpp"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_timer.h>
#include <aurora/aurora.h>
#include <imgui.h>
#include <imgui_internal.h>
#if __has_include(<misc/freetype/imgui_freetype.h>)
#include <misc/freetype/imgui_freetype.h>
#define MENU_HAVE_FREETYPE 1
#endif

#include "port_menu_sound.h"
#include "port_settings.h"

/* The fonts, compiled in from third_party/fonts by cmake/embed_files.cmake. */
extern "C" {
extern const unsigned char port_menu_font_regular[];
extern const unsigned int port_menu_font_regular_size;
extern const unsigned char port_menu_font_semibold[];
extern const unsigned int port_menu_font_semibold_size;
extern const unsigned char port_menu_font_icons[];
extern const unsigned int port_menu_font_icons_size;
}

/* Aurora renders a frame's ImGui draw data on its render thread after aurora_end_frame returns, with the font texture that ImGui's
 * WebGPU backend owns; rebuilding the atlas makes the backend release that texture at the next aurora_begin_frame. The rebuild waits
 * for the render thread to finish what it was given first (Aurora's lib/gfx/render_worker.hpp; the port already uses Aurora
 * internals for the flight recorder). */
namespace aurora::gfx::render_worker {
void synchronize();
}

namespace menu {

/* ---- palette ---------------------------------------------------------------------------------------------------------------------- */

namespace {

ImVec4 rgb(int r, int g, int b, float a = 1.0f)
{
    return ImVec4((float)r / 255.0f, (float)g / 255.0f, (float)b / 255.0f, a);
}

} // namespace

const Palette& pal()
{
    static const Palette p = {
        rgb(0x17, 0x18, 0x1C), /* ground */
        rgb(0x12, 0x13, 0x16), /* sidebar */
        rgb(0x23, 0x25, 0x2B), /* card */
        rgb(0x2E, 0x30, 0x38), /* well */
        rgb(0x38, 0x3B, 0x44), /* well_hover */
        rgb(0x43, 0x46, 0x50), /* well_active */
        rgb(0x2E, 0x30, 0x38), /* line */
        rgb(0xF2, 0xF2, 0xF2), /* text */
        rgb(0xA3, 0xA6, 0xAF), /* text2 */
        rgb(0x4C, 0x8D, 0xFF), /* accent */
        rgb(0x6E, 0xA3, 0xFF), /* accent_hover */
        rgb(0xE3, 0xB3, 0x41), /* note */
        rgb(0x3C, 0x3F, 0x49), /* border */
        rgb(0x0A, 0x12, 0x21), /* on_accent */
    };
    return p;
}

ImU32 u32(const ImVec4& c)
{
    return ImGui::GetColorU32(c);
}

ImU32 u32a(const ImVec4& c, float alpha)
{
    return ImGui::GetColorU32(ImVec4(c.x, c.y, c.z, c.w * alpha));
}

ImVec4 accent()
{
    return pal().accent;
}

ImVec4 note_colour()
{
    return pal().note;
}

ImVec4 strong_colour()
{
    return pal().text;
}

/* ---- scale ------------------------------------------------------------------------------------------------------------------------- */

namespace {

float auto_scale()
{
    AuroraWindowSize s = aurora_get_window_size();
    float h = s.height != 0 ? (float)s.height : 960.0f;
    float k = h / 900.0f;

    return k < 0.85f ? 0.85f : (k > 2.5f ? 2.5f : k);
}

} // namespace

float ui_scale()
{
    float user = port_settings_get_float("menu.scale");

    return auto_scale() * (user > 0.1f ? user : 1.0f);
}

/* ---- fonts ------------------------------------------------------------------------------------------------------------------------- */

namespace {

/* Design sizes at scale 1 (a 900 px high window at 100%): the em of the text (the size a designer means by "16 px"). ImGui sizes a
 * font by its ascent minus descent; Atkinson Hyperlegible Next's hhea is 984 / -316 per 1000 units, so a size is 1.3 ems. The Lucide
 * icons (ascent 1000, descent 0 per 1000) are sized as they are drawn. */
constexpr float kTextEmToSize = 1.3f;
constexpr float kBodyPx = 16.0f * kTextEmToSize;
constexpr float kSmallPx = 13.0f * kTextEmToSize;
constexpr float kTitlePx = 26.0f * kTextEmToSize;
constexpr float kFigurePx = 40.0f * kTextEmToSize; /* the versus win screen's scores */
constexpr float kIconPx = 20.0f;
constexpr float kIconSmallPx = 16.0f;

ImFont* g_fonts[FONT_COUNT];
float g_built_scale;   /* the scale the atlas was built at */
float g_built_density; /* and the framebuffer scale (pixels per point) */
float g_want_scale, g_want_density;
uint64_t g_want_since_ns;
float g_applied_style_scale;
ImGuiStyle g_base_style;

/* Latin-1 and the punctuation the copy and mod texts use (dashes, quotes, ellipsis, bullet, euro, trademark). */
const ImWchar kTextRanges[] = { 0x0020, 0x00FF, 0x2013, 0x2014, 0x2018, 0x201E, 0x2022, 0x2022, 0x2026, 0x2026, 0x20AC, 0x20AC, 0x2122, 0x2122, 0 };
const ImWchar kTitleRanges[] = { 0x0020, 0x007E, 0x00D7, 0x00D7, 0x2013, 0x2014, 0x2026, 0x2026, 0 };
const ImWchar kIconRanges[] = { 0xE000, 0xE2FF, 0 };
const ImWchar kFigureRanges[] = { 0x0020, 0x0020, 0x0030, 0x0039, 0 }; /* digits only: the largest size stays small in the atlas */

/* Device pixels of a design size: the font is rasterised at whole device pixels and used without stretching. */
float font_points(float design, float scale, float density)
{
    float px = std::max(6.0f, std::round(design * scale * density));

    return px / density;
}

ImFont* add_font(const unsigned char* data, unsigned int size, float points, float density, const ImWchar* ranges)
{
    ImFontConfig cfg;

    cfg.FontDataOwnedByAtlas = false; /* the arrays are the program's own */
    cfg.RasterizerDensity = density;
    cfg.OversampleH = 1;
    cfg.OversampleV = 1;
    cfg.PixelSnapH = true;
#ifdef MENU_HAVE_FREETYPE
    cfg.FontBuilderFlags = ImGuiFreeTypeBuilderFlags_LightHinting;
#endif
    return ImGui::GetIO().Fonts->AddFontFromMemoryTTF((void*)data, (int)size, points, &cfg, ranges);
}

void build_fonts(float scale, float density)
{
    ImFontAtlas* atlas = ImGui::GetIO().Fonts;

    atlas->Clear();
    atlas->Flags |= ImFontAtlasFlags_NoPowerOfTwoHeight;
    g_fonts[FONT_BODY] = add_font(port_menu_font_regular, port_menu_font_regular_size, font_points(kBodyPx, scale, density), density, kTextRanges);
    g_fonts[FONT_STRONG] = add_font(port_menu_font_semibold, port_menu_font_semibold_size, font_points(kBodyPx, scale, density), density, kTextRanges);
    g_fonts[FONT_SMALL] = add_font(port_menu_font_regular, port_menu_font_regular_size, font_points(kSmallPx, scale, density), density, kTextRanges);
    g_fonts[FONT_HEADING] = add_font(port_menu_font_semibold, port_menu_font_semibold_size, font_points(kSmallPx, scale, density), density, kTextRanges);
    g_fonts[FONT_TITLE] = add_font(port_menu_font_semibold, port_menu_font_semibold_size, font_points(kTitlePx, scale, density), density, kTitleRanges);
    g_fonts[FONT_ICON] = add_font(port_menu_font_icons, port_menu_font_icons_size, font_points(kIconPx, scale, density), density, kIconRanges);
    g_fonts[FONT_ICON_SMALL] = add_font(port_menu_font_icons, port_menu_font_icons_size, font_points(kIconSmallPx, scale, density), density, kIconRanges);
    g_fonts[FONT_FIGURE] = add_font(port_menu_font_semibold, port_menu_font_semibold_size, font_points(kFigurePx, scale, density), density, kFigureRanges);
    ImGui::GetIO().FontDefault = g_fonts[FONT_BODY];
    g_built_scale = scale;
    g_built_density = density;
    /* Aurora's frame start sees the atlas unbuilt and builds it with the texture (ImGui_ImplWGPU_CreateDeviceObjects). */
}

void build_style(ImGuiStyle& st)
{
    const Palette& p = pal();
    ImVec4* c = st.Colors;

    ImGui::StyleColorsDark(&st);
    st.WindowRounding = 0.0f;
    st.ChildRounding = 10.0f;
    st.FrameRounding = 8.0f;
    st.PopupRounding = 8.0f;
    st.GrabRounding = 9.0f;
    st.TabRounding = 6.0f;
    st.ScrollbarRounding = 6.0f;
    st.WindowBorderSize = 0.0f;
    st.ChildBorderSize = 0.0f;
    st.PopupBorderSize = 1.0f;
    st.FrameBorderSize = 0.0f;
    st.WindowPadding = ImVec2(14.0f, 12.0f);
    st.FramePadding = ImVec2(12.0f, 7.0f);
    st.ItemSpacing = ImVec2(8.0f, 8.0f);
    st.ItemInnerSpacing = ImVec2(8.0f, 6.0f);
    st.CellPadding = ImVec2(8.0f, 6.0f);
    st.IndentSpacing = 18.0f;
    st.ScrollbarSize = 10.0f;
    st.GrabMinSize = 18.0f;
    st.DisabledAlpha = 0.45f;
    st.SeparatorTextBorderSize = 1.0f;
    st.SeparatorTextPadding = ImVec2(10.0f, 3.0f);
    st.WindowTitleAlign = ImVec2(0.0f, 0.5f);
    st.SelectableTextAlign = ImVec2(0.0f, 0.5f);
    st.HoverFlagsForTooltipNav = ImGuiHoveredFlags_NoSharedDelay | ImGuiHoveredFlags_DelayNormal;

    c[ImGuiCol_Text] = p.text;
    c[ImGuiCol_TextDisabled] = p.text2; /* secondary copy, not greyed-out controls (those use DisabledAlpha) */
    c[ImGuiCol_WindowBg] = p.ground;
    c[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_PopupBg] = p.well;
    c[ImGuiCol_Border] = p.border;
    c[ImGuiCol_BorderShadow] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_FrameBg] = p.well;
    c[ImGuiCol_FrameBgHovered] = p.well_hover;
    c[ImGuiCol_FrameBgActive] = p.well_active;
    c[ImGuiCol_TitleBg] = p.sidebar;
    c[ImGuiCol_TitleBgActive] = p.sidebar;
    c[ImGuiCol_TitleBgCollapsed] = p.sidebar;
    c[ImGuiCol_MenuBarBg] = p.sidebar;
    c[ImGuiCol_CheckMark] = p.accent;
    c[ImGuiCol_SliderGrab] = p.text;
    c[ImGuiCol_SliderGrabActive] = p.accent;
    c[ImGuiCol_Button] = p.well;
    c[ImGuiCol_ButtonHovered] = p.well_hover;
    c[ImGuiCol_ButtonActive] = p.well_active;
    c[ImGuiCol_Header] = p.well_hover;
    c[ImGuiCol_HeaderHovered] = p.well_hover;
    c[ImGuiCol_HeaderActive] = p.well_active;
    c[ImGuiCol_Separator] = p.line;
    c[ImGuiCol_SeparatorHovered] = p.well_active;
    c[ImGuiCol_SeparatorActive] = p.accent;
    c[ImGuiCol_ResizeGrip] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ResizeGripHovered] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ResizeGripActive] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_Tab] = p.card;
    c[ImGuiCol_TabHovered] = p.well_hover;
    c[ImGuiCol_TabSelected] = p.well;
    c[ImGuiCol_TabSelectedOverline] = p.accent;
    c[ImGuiCol_TabDimmed] = p.card;
    c[ImGuiCol_TabDimmedSelected] = p.well;
    c[ImGuiCol_TableHeaderBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_TableBorderStrong] = p.line;
    c[ImGuiCol_TableBorderLight] = p.line;
    c[ImGuiCol_TableRowBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_TableRowBgAlt] = ImVec4(1, 1, 1, 0.025f);
    c[ImGuiCol_TextSelectedBg] = ImVec4(p.accent.x, p.accent.y, p.accent.z, 0.35f);
    c[ImGuiCol_NavCursor] = p.accent;
    c[ImGuiCol_NavWindowingHighlight] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_NavWindowingDimBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ModalWindowDimBg] = ImVec4(0, 0, 0, 0.45f);
    c[ImGuiCol_PlotLines] = p.accent;
    c[ImGuiCol_PlotLinesHovered] = p.accent_hover;
    c[ImGuiCol_PlotHistogram] = p.accent;
    c[ImGuiCol_PlotHistogramHovered] = p.accent_hover;
    c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ScrollbarGrab] = p.border;
    c[ImGuiCol_ScrollbarGrabHovered] = rgb(0x4A, 0x4E, 0x59);
    c[ImGuiCol_ScrollbarGrabActive] = rgb(0x5A, 0x5F, 0x6B);
    c[ImGuiCol_DragDropTarget] = p.accent;
}

float framebuffer_density()
{
    AuroraWindowSize s = aurora_get_window_size();

    return s.height > 0 && s.native_fb_height > 0 ? (float)s.native_fb_height / (float)s.height : 1.0f;
}

} // namespace

ImFont* font(FontRole role)
{
    ImFont* f = role >= 0 && role < FONT_COUNT ? g_fonts[role] : nullptr;

    return f != nullptr ? f : ImGui::GetFont();
}

float font_px(FontRole role)
{
    return font(role)->FontSize * ImGui::GetIO().FontGlobalScale;
}

void theme_init(float window_height, float density)
{
    float user = port_settings_get_float("menu.scale");
    float k = window_height > 0.0f ? window_height / 900.0f : 1.0f;
    float scale = std::clamp(k, 0.85f, 2.5f) * (user > 0.1f ? user : 1.0f);

    build_style(g_base_style);
    ImGui::GetStyle() = g_base_style;
    g_applied_style_scale = 1.0f; /* theme_sync scales the style to the real size on the first frame */
    build_fonts(scale, density > 0.0f ? density : 1.0f);
    g_want_scale = g_built_scale;
    g_want_density = g_built_density;
    ImGui::GetIO().FontGlobalScale = 1.0f;
    printf("[menu] fonts built for scale %.3f, %.2f pixels per point (body %.1f px, an em of %.1f px)\n", scale, g_built_density,
           font_points(kBodyPx, scale, g_built_density) * g_built_density,
           font_points(kBodyPx, scale, g_built_density) * g_built_density / kTextEmToSize);
}

namespace {

bool g_input_pad; /* the device used last: the gamepad (else the keyboard and mouse) */

/* As the panel's footer decides it (port_menu_shell.cpp note_device), but every frame, for the surfaces over the game. */
void note_input_device()
{
    ImGuiIO& io = ImGui::GetIO();

    for (int k = ImGuiKey_GamepadStart; k <= ImGuiKey_GamepadRStickDown; k++) {
        if (ImGui::IsKeyPressed((ImGuiKey)k, false)) {
            g_input_pad = true;
        }
    }
    if (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f || ImGui::IsAnyMouseDown() || io.MouseWheel != 0.0f) {
        g_input_pad = false;
    }
    for (int k = ImGuiKey_NamedKey_BEGIN; k < ImGuiKey_GamepadStart; k++) {
        if (ImGui::IsKeyPressed((ImGuiKey)k, false)) {
            g_input_pad = false;
        }
    }
}

} // namespace

bool input_is_pad()
{
    return g_input_pad;
}

float& overlay_corner_y()
{
    static float y;
    return y;
}

void theme_sync()
{
    ImGuiIO& io = ImGui::GetIO();
    float s = ui_scale();

    if (std::fabs(s - g_applied_style_scale) >= 0.001f) {
        ImGuiStyle& st = ImGui::GetStyle();

        st = g_base_style;
        st.ScaleAllSizes(s);
        g_applied_style_scale = s;
    }
    note_input_device();
    overlay_corner_y() = std::round(12.0f * s);
    /* Until the atlas is rebuilt for a new size (theme_frame_end), the built fonts are stretched to it. */
    io.FontGlobalScale = g_built_scale > 0.0f ? s / g_built_scale : 1.0f;
    if (std::fabs(io.FontGlobalScale - 1.0f) < 0.0005f) {
        io.FontGlobalScale = 1.0f;
    }
}

void theme_frame_end()
{
    ImGuiIO& io = ImGui::GetIO();
    const float s = ui_scale();
    const float d = framebuffer_density();
    const uint64_t now = SDL_GetTicksNS();

    if (std::fabs(s - g_built_scale) < 0.0005f && std::fabs(d - g_built_density) < 0.001f) {
        g_want_since_ns = 0;
        return;
    }
    if (std::fabs(s - g_want_scale) >= 0.0005f || std::fabs(d - g_want_density) >= 0.001f || g_want_since_ns == 0) {
        g_want_scale = s; /* the size is still moving (a slider drag, a window being resized): wait for it to settle */
        g_want_density = d;
        g_want_since_ns = now;
        return;
    }
    bool dragging = ImGui::IsAnyMouseDown() || (SDL_GetGlobalMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK) != 0;

    if (dragging || now - g_want_since_ns < 250000000ull) {
        return;
    }
    /* Between aurora_end_frame and the next aurora_begin_frame the atlas is not locked. */
    if (io.Fonts->Locked) {
        return;
    }
    aurora::gfx::render_worker::synchronize();
    build_fonts(s, d);
    g_want_since_ns = 0;
    printf("[menu] fonts rebuilt for scale %.3f, %.2f pixels per point (body %.1f px)\n", s, d, font_points(kBodyPx, s, d) * d);
}

float fonts_built_scale()
{
    return g_built_scale;
}

/* ---- icons ------------------------------------------------------------------------------------------------------------------------- */

namespace {

/* Lucide (lucide-static 1.67.0, ISC; third_party/fonts/lucide-menu.ttf holds only these). */
constexpr unsigned kIconCodes[ICON_COUNT] = {
    0xE11D, /* monitor: Graphics */
    0xE1AB, /* volume-2: Audio */
    0xE0DF, /* gamepad-2: Controls */
    0xE1BF, /* gauge: Enhancements */
    0xE246, /* wand: Cheats */
    0xE29C, /* puzzle: Mods */
    0xE2B4, /* swords: Versus */
    0xE20A, /* square-terminal: Developer */
    0xE082, /* circle-help: Help */
    0xE151, /* search */
    0xE06D, /* chevron-down */
    0xE070, /* chevron-up */
    0xE06F, /* chevron-right */
    0xE1B2, /* x */
    0xE06C, /* check */
    0xE148, /* rotate-ccw: a row's reset to default */
};

} // namespace

void draw_icon(ImDrawList* dl, Icon icon, ImVec2 center, ImU32 col, bool small)
{
    ImFont* f = font(small ? FONT_ICON_SMALL : FONT_ICON);
    const unsigned code = icon >= 0 && icon < ICON_COUNT ? kIconCodes[icon] : 0;
    const ImFontGlyph* g = f != nullptr ? f->FindGlyphNoFallback((ImWchar)code) : nullptr;

    if (g == nullptr || dl == nullptr) {
        return;
    }
    const float k = ImGui::GetIO().FontGlobalScale;
    const float d = g_built_density > 0.0f ? g_built_density : 1.0f;
    ImVec2 p(center.x - (g->X0 + g->X1) * 0.5f * k, center.y - (g->Y0 + g->Y1) * 0.5f * k);
    char buf[5];

    p.x = std::round(p.x * d) / d; /* on the device pixel grid, as the atlas was drawn */
    p.y = std::round(p.y * d) / d;
    ImTextCharToUtf8(buf, code);
    dl->AddText(f, f->FontSize * k, p, col, buf);
}

float icon_size(bool small)
{
    return font(small ? FONT_ICON_SMALL : FONT_ICON)->FontSize * ImGui::GetIO().FontGlobalScale;
}

/* ---- surfaces over the game -------------------------------------------------------------------------------------------------------- */

std::string score_text(const char* text)
{
    std::string out;
    const size_t n = std::strlen(text);

    for (size_t i = 0; i < n; i++) {
        const char c = text[i];

        if (c == '-' && !out.empty()) {
            /* a digit, optional spaces, the dash, optional spaces, a digit: a score */
            size_t back = out.size();
            while (back > 0 && out[back - 1] == ' ') {
                back--;
            }
            size_t j = i + 1;
            while (j < n && text[j] == ' ') {
                j++;
            }
            if (back > 0 && out[back - 1] >= '0' && out[back - 1] <= '9' && j < n && text[j] >= '0' && text[j] <= '9') {
                out.resize(back);
                out += "\xE2\x80\x93";
                i = j - 1;
                continue;
            }
        }
        if (c == ' ' && !out.empty() && out.back() == ' ') {
            continue;
        }
        if (c == '.' && i + 2 < n && text[i + 1] == '.' && text[i + 2] == '.') {
            out += "\xE2\x80\xA6";
            i += 2;
            continue;
        }
        out += c;
    }
    return out;
}

ImVec2 text_size(FontRole role, const char* text, float wrap_w)
{
    return font(role)->CalcTextSizeA(font_px(role), 1.0e30f, wrap_w, text);
}

void draw_text(ImDrawList* dl, FontRole role, ImVec2 pos, ImU32 col, const char* text)
{
    dl->AddText(font(role), font_px(role), ImVec2(std::round(pos.x), std::round(pos.y)), col, text);
}

float draw_text_wrapped(ImDrawList* dl, FontRole role, float x, float y, float width, float align, ImU32 col, const char* text)
{
    ImFont* f = font(role);
    const float fs = font_px(role);
    const char* end = text + std::strlen(text);
    const char* s = text;
    float h = 0.0f;

    while (s < end) {
        const char* e = f->CalcWordWrapPositionA(fs / f->FontSize, s, end, width);
        if (e == s && *s != '\n') {
            e = s + 1; /* a word wider than the line: at least one character */
        }
        const char* t = e;
        while (t > s && (t[-1] == ' ' || t[-1] == '\n')) {
            t--;
        }
        if (dl != nullptr) {
            const float w = f->CalcTextSizeA(fs, 1.0e30f, 0.0f, s, t).x;
            dl->AddText(f, fs, ImVec2(std::round(x - w * align), std::round(y + h)), col, s, t);
        }
        h += fs;
        s = e;
        while (s < end && *s == ' ') {
            s++;
        }
        if (s < end && *s == '\n') {
            s++;
        }
    }
    return h;
}

float draw_prompt(ImDrawList* dl, float x, float cy, const char* glyph, const char* words)
{
    const float s = ui_scale();
    ImFont* fb = font(FONT_HEADING);
    ImFont* fw = font(FONT_SMALL);
    const float fs = font_px(FONT_HEADING), ws = font_px(FONT_SMALL);
    const float h = fs + 4.0f * s; /* the footer's pill (port_menu_shell.cpp glyph) */
    const ImVec2 ts = fb->CalcTextSizeA(fs, 1.0e30f, 0.0f, glyph);
    const float gw = std::max(h, ts.x + 10.0f * s);
    const ImVec2 wsz = fw->CalcTextSizeA(ws, 1.0e30f, 0.0f, words);
    const float gap = 5.0f * s;

    if (dl != nullptr) {
        const float top = std::round(cy - h * 0.5f);
        dl->AddRectFilled(ImVec2(x, top), ImVec2(x + gw, top + h), u32(pal().well_active), h * 0.5f);
        dl->AddText(fb, fs, ImVec2(std::round(x + (gw - ts.x) * 0.5f), top + 2.0f * s), u32(pal().text), glyph);
        dl->AddText(fw, ws, ImVec2(std::round(x + gw + gap), std::round(cy - wsz.y * 0.5f)), u32(pal().text2), words);
    }
    return gw + gap + wsz.x;
}

void draw_progress(ImDrawList* dl, ImVec2 p0, float width, float frac, float alpha)
{
    const float h = std::max(2.0f, std::round(4.0f * ui_scale()));
    const ImVec2 p(std::round(p0.x), std::round(p0.y));

    frac = std::clamp(frac, 0.0f, 1.0f);
    dl->AddRectFilled(p, ImVec2(p.x + width, p.y + h), u32a(pal().well_active, alpha), h * 0.5f);
    if (frac > 0.0f) {
        dl->AddRectFilled(p, ImVec2(p.x + std::max(h, width * frac), p.y + h), u32a(pal().text2, alpha), h * 0.5f);
    }
}

/* ---- cards and rows ---------------------------------------------------------------------------------------------------------------- */

namespace {

struct CardState {
    bool open = false;
    ImGuiWindow* window = nullptr;
    float last_row_end = -1.0f; /* the bottom of the last row (rows abut, with a divider between them) */
    int disabled_at_begin = 0;
    int carry_disabled = 0;     /* BeginDisabled scopes of the tab's code that span a card boundary */
    std::vector<std::pair<std::string, int>> seen; /* titles used in this tab (for unique card ids) */
};
CardState g_card;
bool g_in_content;
float g_content_w = -1.0f;
std::string g_section;

struct RowState {
    bool valid = false;
    ImGuiWindow* window = nullptr;
    float x0 = 0, x1 = 0, y0 = 0, y1 = 0, ctrl_w = 0, ctrl_y = 0;
    bool marker = false;      /* a setting row that differs from its default */
    float mark_x = 0, mark_y = 0; /* the end of the label's last line, the middle of that line */
};
RowState g_row;

void end_card()
{
    ImGuiContext& g = *GImGui;
    ImGuiWindow* w = ImGui::GetCurrentWindow();

    if (!g_card.open) {
        return;
    }
    if (w != g_card.window) {
        return; /* a section() inside a window of the tab's own (a table, a child): left alone */
    }
    if (g_card.last_row_end > w->DC.CursorMaxPos.y) {
        w->DC.CursorMaxPos.y = g_card.last_row_end; /* the last row's full height */
    }
    int extra = g.DisabledStackSize - g_card.disabled_at_begin;

    for (int i = 0; i < extra; i++) {
        ImGui::EndDisabled();
    }
    g_card.carry_disabled = std::max(0, extra);
    w->DC.TextWrapPos = -1.0f; /* (the wrap begin_card set) */
    ImGui::EndChild();
    g_card.open = false;
    g_card.window = nullptr;
    g_row.valid = false;
}

void begin_card(const char* title)
{
    ImGuiContext& g = *GImGui;
    const float s = ui_scale();
    int n = 0;

    for (auto& kv : g_card.seen) {
        if (kv.first == title) {
            n = ++kv.second;
        }
    }
    if (n == 0) {
        g_card.seen.emplace_back(title, 0);
    }
    float w = g_content_w > 0.0f ? g_content_w : ImGui::GetContentRegionAvail().x;

    /* the id of the card's child window: its title and which time that title came in this tab (the id stack is per window) */
    search_card_begin(title); /* a search jump into a card scrolled out of view brings it in first */
    const ImGuiID cid = ImHashData(&n, sizeof(n), ImGui::GetID(title));

    ImGui::PushStyleColor(ImGuiCol_ChildBg, pal().card);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f * s, 10.0f * s));
    ImGui::BeginChild(cid, ImVec2(w, 0.0f),
                      ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_NavFlattened,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    g_card.open = true;
    g_card.window = ImGui::GetCurrentWindow();
    g_card.last_row_end = -1.0f;
    g_card.disabled_at_begin = g.DisabledStackSize;
    for (int i = 0; i < g_card.carry_disabled; i++) {
        ImGui::BeginDisabled();
    }
    g_card.carry_disabled = 0;
    g_row.valid = false;
    ImGui::GetCurrentWindow()->DC.TextWrapPos = 0.0f; /* text in a card wraps at its edge */
    if (title[0] != '\0') {
        ImGui::PushFont(font(FONT_HEADING));
        ImGui::PushStyleColor(ImGuiCol_Text, pal().text2);
        ImGui::TextUnformatted(title, ImGui::FindRenderedTextEnd(title));
        ImGui::PopStyleColor();
        ImGui::PopFont();
        ImGui::Dummy(ImVec2(0.0f, 0.0f));
    }
}

} // namespace

void begin_tab_content(int tab, float width)
{
    g_in_content = true;
    g_content_w = width;
    g_card = CardState();
    g_section.clear();
    g_row.valid = false;
    search_begin_tab(tab);
}

void end_tab_content()
{
    ImGuiContext& g = *GImGui;

    end_card();
    /* a BeginDisabled of the tab's code still open at its end (none today) goes back to the content window */
    for (int i = 0; i < g_card.carry_disabled; i++) {
        ImGui::BeginDisabled();
    }
    (void)g;
    g_card = CardState();
    g_in_content = false;
    g_content_w = -1.0f;
    g_row.valid = false;
    search_end_tab();
}

void section(const char* title)
{
    const float s = ui_scale();

    if (!g_in_content) {
        ImGui::Spacing();
        ImGui::SeparatorText(title);
        return;
    }
    if (g_card.open) {
        end_card();
        ImGui::Dummy(ImVec2(0.0f, std::max(0.0f, 14.0f * s - ImGui::GetStyle().ItemSpacing.y * 2.0f)));
    }
    begin_card(title);
    g_section = title;
    search_set_section(title);
}

const char* current_section()
{
    return g_section.c_str();
}

namespace {
/* The next row's control: its natural width and the narrowest it can be without cutting anything (row_next_control); -1: the
 * default (a custom row: about 9.5 ems, at most half the row). */
float g_next_natural = -1.0f;
float g_next_min = -1.0f;
int g_next_marker = -1; /* row_next_marker: -1 not a setting row, 0 a setting at its default, 1 changed */
FocusOffer g_offer;
int g_combo_step; /* Left or Right on the select begin_combo just drew: -1, 0 or 1 (combo_step) */
}

FocusOffer& focus_offer()
{
    return g_offer;
}

void row_next_marker(bool changed)
{
    g_next_marker = changed ? 1 : 0;
}

void row_next_control(float natural, float min_w)
{
    g_next_natural = natural;
    g_next_min = min_w;
}

void row_extend_to(float y)
{
    if (g_row.valid && y > g_row.y1) {
        g_row.y1 = y;
        if (g_card.open && g_card.window == g_row.window && y > g_card.last_row_end) {
            g_card.last_row_end = y;
        }
    }
}

void row_next_switch()
{
    row_next_control(42.0f * ui_scale(), 42.0f * ui_scale());
}

float row_select_width(const char* const* names, int count)
{
    const ImGuiStyle& st = ImGui::GetStyle();
    float w = 0.0f;

    for (int i = 0; names != nullptr && (count < 0 ? names[i] != nullptr : i < count); i++) {
        w = std::max(w, ImGui::CalcTextSize(names[i]).x);
    }
    return w + st.FramePadding.x * 2.0f + icon_size(true) + 10.0f * ui_scale();
}

bool row_label_ex(const char* text, const char* hint, ImVec4 hint_col)
{
    ImGuiWindow* win = ImGui::GetCurrentWindow();
    const ImGuiStyle& st = ImGui::GetStyle();
    const float s = ui_scale();
    const float fh = ImGui::GetFrameHeight();
    const float row_h = 44.0f * s;
    const bool in_card = g_card.open && g_card.window == win;
    ImVec2 p = ImGui::GetCursorScreenPos();
    const float x0 = p.x;
    const float x1 = p.x + ImGui::GetContentRegionAvail().x;
    const char* end = ImGui::FindRenderedTextEnd(text);
    bool divider = false;

    search_record(text, end);
    if (in_card && g_card.last_row_end >= 0.0f && p.y <= g_card.last_row_end + st.ItemSpacing.y + 1.0f) {
        p.y = g_card.last_row_end; /* rows abut */
        divider = true;
    }
    /* The split from the row's content: the control takes its natural width (a select's widest choice, a slider's design width, a
     * switch), at most 55% of the row; if the label then fits on one line with a slider's slack, the slider gives it that room. The
     * label gets the rest, with a gap of 12 design px. When the control cannot be as narrow as it must (a select would cut its
     * choice) or the label's longest word does not fit beside it (a large menu size), the row stacks: the label on top, the control
     * under it. */
    const float row_w = x1 - x0;
    const float gap = 12.0f * s;
    const float natural = g_next_natural > 0.0f ? g_next_natural : std::min(ImGui::GetFontSize() * 9.5f, row_w * 0.5f);
    const float min_w = g_next_min > 0.0f ? std::min(g_next_min, natural) : natural;
    const float cap = row_w * 0.55f;
    const float full_w = ImGui::CalcTextSize(text, end).x;
    float word_w = 0.0f;

    /* a setting row keeps room after its label for the changed-from-default marker (and the reset button that takes its place),
     * changed or not, so that a change does not move the label */
    const int marker = g_next_marker;
    const float mk = marker >= 0 ? 22.0f * s : 0.0f;

    g_next_natural = g_next_min = -1.0f;
    g_next_marker = -1;
    for (const char* w0 = text; w0 < end;) {
        const char* w1 = w0;

        while (w1 < end && *w1 != ' ') {
            w1++;
        }
        word_w = std::max(word_w, ImGui::CalcTextSize(w0, w1).x);
        w0 = w1 < end ? w1 + 1 : end;
    }
    float ctrl_w = std::min(natural, cap);

    if (full_w + mk + gap + ctrl_w > row_w && full_w + mk + gap + min_w <= row_w) {
        ctrl_w = row_w - gap - full_w - mk; /* the label on one line: the control uses its slack */
    }
    const bool stacked = ctrl_w + 0.5f < min_w || word_w + gap + ctrl_w > row_w;

    if (stacked) {
        ctrl_w = std::min(row_w, std::max(natural, row_w * 0.6f));
    }
    const float label_w = stacked ? row_w : std::max(1.0f, row_w - ctrl_w - gap);
    const float text_w = std::max(1.0f, label_w - mk); /* the label's own wrap width: the marker's room after it */
    const ImVec2 ls = ImGui::CalcTextSize(text, end, false, text_w);
    ImVec2 hs(0, 0);

    if (hint != nullptr && hint[0] != '\0') {
        ImGui::PushFont(font(FONT_SMALL));
        hs = ImGui::CalcTextSize(hint, nullptr, false, label_w);
        ImGui::PopFont();
    }
    const float content_h = ls.y + (hs.y > 0.0f ? 2.0f * s + hs.y : 0.0f);
    const float h = stacked ? content_h + fh + 26.0f * s : std::max(row_h, content_h + 20.0f * s);
    const float label_y = stacked ? p.y + 10.0f * s : p.y + (h - content_h) * 0.5f;

    if (divider) {
        win->DrawList->AddLine(ImVec2(x0, p.y), ImVec2(x1, p.y), u32(pal().line), std::max(1.0f, std::round(s)));
    }
    ImGui::SetCursorScreenPos(ImVec2(x0, label_y));
    ImGui::PushTextWrapPos(x0 - win->Pos.x + win->Scroll.x + text_w);
    ImGui::TextUnformatted(text, end);
    ImGui::PopTextWrapPos();
    ImGui::PushTextWrapPos(x0 - win->Pos.x + win->Scroll.x + label_w);
    bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayShort);
    g_row.marker = marker == 1;
    if (marker == 1) {
        /* where the marker goes: after the end of the label's last line, in the middle of that line */
        ImFont* f = ImGui::GetFont();
        const float fsz = ImGui::GetFontSize();
        const char* s0 = text;
        float last_w = 0.0f;
        int lines = 0;

        while (s0 < end) {
            const char* e = f->CalcWordWrapPositionA(fsz / f->FontSize, s0, end, text_w);
            const char* m = e;

            if (e <= s0) {
                e = m = s0 + 1;
            }
            while (m > s0 && (m[-1] == ' ' || m[-1] == '\n')) {
                m--;
            }
            last_w = f->CalcTextSizeA(fsz, FLT_MAX, 0.0f, s0, m).x;
            lines++;
            s0 = e;
            while (s0 < end && (*s0 == ' ' || *s0 == '\n')) {
                s0++;
            }
        }
        g_row.mark_x = x0 + last_w;
        g_row.mark_y = label_y + (float)std::max(0, lines - 1) * fsz + fsz * 0.5f;
    }
    if (hs.y > 0.0f) {
        ImGui::SetCursorScreenPos(ImVec2(x0, label_y + ls.y + 2.0f * s));
        ImGuiContext& g = *GImGui;
        const bool disabled = (g.CurrentItemFlags & ImGuiItemFlags_Disabled) != 0;
        const float alpha = g.Style.Alpha;

        if (disabled) {
            g.Style.Alpha = g.DisabledAlphaBackup; /* the reason a row is greyed out stays readable: only its label and control dim */
        }
        ImGui::PushFont(font(FONT_SMALL));
        ImGui::PushStyleColor(ImGuiCol_Text, hint_col);
        ImGui::TextUnformatted(hint);
        hovered |= ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayShort);
        ImGui::PopStyleColor();
        ImGui::PopFont();
        g.Style.Alpha = alpha;
    }
    ImGui::PopTextWrapPos();
    g_row.valid = true;
    g_row.window = win;
    g_row.x0 = x0;
    g_row.x1 = x1;
    g_row.y0 = p.y;
    g_row.y1 = p.y + h;
    g_row.ctrl_w = ctrl_w;
    g_row.ctrl_y = stacked ? label_y + content_h + 6.0f * s : p.y + (h - fh) * 0.5f;
    if (in_card) {
        g_card.last_row_end = p.y + h;
    }
    ImGui::SetCursorScreenPos(ImVec2(x1 - ctrl_w, g_row.ctrl_y));
    ImGui::SetNextItemWidth(ctrl_w);
    return hovered;
}

bool row_label(const char* text)
{
    return row_label_ex(text, nullptr, pal().text2);
}

/* A control placed at the right end of the row that row_label just started (a switch is narrower than the column). */
void row_align_right(float width)
{
    ImGuiWindow* win = ImGui::GetCurrentWindow();

    if (g_row.valid && g_row.window == win && std::fabs(ImGui::GetCursorScreenPos().y - g_row.ctrl_y) < 0.5f) {
        ImGui::SetCursorScreenPos(ImVec2(g_row.x1 - width, g_row.ctrl_y));
    }
}

/* Whether an item lies in the row row_label started: its focus ring is the row's (row_focus_ring), not ImGui's around the item. */
bool row_owns(const ImRect& bb)
{
    return g_row.valid && g_row.window == ImGui::GetCurrentWindow() && bb.Min.y >= g_row.y0 - 1.0f && bb.Max.y <= g_row.y1 + 1.0f;
}

/* The focus ring of a setting row: around the whole row, not only its control. */
void row_focus_ring()
{
    ImGuiContext& g = *GImGui;
    ImGuiWindow* win = ImGui::GetCurrentWindow();
    const float s = ui_scale();

    if (!g_row.valid || g_row.window != win) {
        return;
    }
    const float pad = 8.0f * s;
    ImVec2 a(g_row.x0 - pad, g_row.y0 + 2.0f * s), b(g_row.x1 + pad, g_row.y1 - 2.0f * s);

    if (!g.NavCursorVisible && ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
        ImGui::IsMouseHoveringRect(a, b, false)) {
        /* the row under the pointer: a faint wash over the whole row (its control shows its own hover too) */
        win->DrawList->AddRectFilled(a, b, IM_COL32(255, 255, 255, 9), 8.0f * s);
    }
    if (!ImGui::IsItemFocused() || !g.NavCursorVisible) {
        return;
    }

    win->DrawList->PushClipRect(win->ClipRect.Min, win->ClipRect.Max, false);
    win->DrawList->AddRect(a, b, u32(pal().accent), 8.0f * s, 0, std::max(2.0f, 2.0f * s));
    win->DrawList->PopClipRect();
}

/* The changed-from-default marker of a setting row: a 6 px dot in the secondary colour 8 px after the label's last line. While the
 * row is under the pointer, or its control has the mouse's focus, a 22 px reset button (the rotate-ccw icon, 16 px, secondary;
 * Well Hover and the primary text colour under the pointer, Well Pressed while pressed) takes its place. The button is not a
 * navigation stop: the keyboard and the gamepad reset with Delete and Y (end_row). */
bool row_marker(const char* str_id, bool control_focused)
{
    ImGuiContext& g = *GImGui;
    ImGuiWindow* win = ImGui::GetCurrentWindow();
    const float s = ui_scale();

    if (!g_row.valid || g_row.window != win || !g_row.marker || win->SkipItems) {
        return false;
    }
    const float pad = 8.0f * s;
    const bool row_hovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
                             ImGui::IsMouseHoveringRect(ImVec2(g_row.x0 - pad, g_row.y0), ImVec2(g_row.x1 + pad, g_row.y1), false);
    const bool show = row_hovered || (control_focused && !g.NavCursorVisible);
    const Palette& pl = pal();

    if (!show) {
        win->DrawList->AddCircleFilled(ImVec2(std::round(g_row.mark_x + 11.0f * s), std::round(g_row.mark_y)), 3.0f * s, u32(pl.text2), 16);
        return false;
    }
    const float bs = 22.0f * s;
    const ImRect bb(ImVec2(std::round(g_row.mark_x + 3.0f * s), std::round(g_row.mark_y - bs * 0.5f)),
                    ImVec2(std::round(g_row.mark_x + 3.0f * s + bs), std::round(g_row.mark_y + bs * 0.5f)));
    const ImGuiID id = win->GetID(str_id);

    if (!ImGui::ItemAdd(bb, id, nullptr, ImGuiItemFlags_NoNav)) {
        return false;
    }
    bool hovered = false, held = false;
    const bool pressed = ImGui::ButtonBehavior(bb, id, &hovered, &held, ImGuiButtonFlags_NoNavFocus);

    if (hovered || held) {
        win->DrawList->AddRectFilled(bb.Min, bb.Max, u32(held ? pl.well_active : pl.well_hover), 6.0f * s);
    }
    draw_icon(win->DrawList, ICON_RESET, bb.GetCenter(), u32(hovered ? pl.text : pl.text2), true);
    return pressed;
}

/* ---- text ------------------------------------------------------------------------------------------------------------------------- */

namespace {

void wrapped(const ImVec4& col, const char* fmt, va_list ap)
{
    char buf[2048];

    vsnprintf(buf, sizeof(buf), fmt, ap);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::PushStyleColor(ImGuiCol_Text, col);
    ImGui::TextUnformatted(buf);
    ImGui::PopStyleColor();
    ImGui::PopTextWrapPos();
}

} // namespace

void paragraph(const char* fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    wrapped(pal().text2, fmt, ap);
    va_end(ap);
}

void note(const char* fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    wrapped(pal().note, fmt, ap);
    va_end(ap);
}

void bullet(const char* fmt, ...)
{
    char buf[2048];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    ImGui::Bullet();
    ImGui::SameLine(0.0f, 10.0f * ui_scale());
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(buf); /* wrapped, the next lines under the first (ImGui's BulletText does not wrap) */
    ImGui::PopTextWrapPos();
}

void strong(const char* fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    wrapped(pal().text, fmt, ap);
    va_end(ap);
}

/* ---- controls ---------------------------------------------------------------------------------------------------------------------- */

bool toggle(const char* str_id, bool* v)
{
    ImGuiWindow* win = ImGui::GetCurrentWindow();
    const float s = ui_scale();
    const float fh = ImGui::GetFrameHeight();
    const float tw = 42.0f * s, th = 24.0f * s;

    row_align_right(tw);
    if (win->SkipItems) {
        return false;
    }
    const ImGuiID id = win->GetID(str_id);
    const ImVec2 p = win->DC.CursorPos;
    const ImRect bb(p, ImVec2(p.x + tw, p.y + fh));

    ImGui::ItemSize(bb, ImGui::GetStyle().FramePadding.y);
    if (!ImGui::ItemAdd(bb, id)) {
        return false;
    }
    bool hovered = false, held = false;
    bool pressed = ImGui::ButtonBehavior(bb, id, &hovered, &held);

    if (pressed) {
        *v = !*v;
        ImGui::MarkItemEdited(id);
        ui_sound(PORT_MENU_SOUND_TOGGLE);
    }
    const Palette& pl = pal();
    const ImVec2 t0(p.x, p.y + (fh - th) * 0.5f), t1(p.x + tw, t0.y + th);
    ImVec4 track = *v ? (hovered ? pl.accent_hover : pl.accent) : (held ? pl.well_active : (hovered ? pl.well_active : pl.well_hover));
    const float r = th * 0.5f;
    const float knob_r = r - 3.0f * s;
    const float kx = *v ? t1.x - r : t0.x + r;

    win->DrawList->AddRectFilled(t0, t1, u32(track), r);
    win->DrawList->AddCircleFilled(ImVec2(kx, t0.y + r), held ? knob_r + 0.5f * s : knob_r, u32(*v ? ImVec4(1, 1, 1, 1) : pl.text), 24);
    if (!row_owns(bb)) {
        ImGui::RenderNavCursor(ImRect(t0, t1), id);
    }
    return pressed;
}

namespace {

bool slider_scalar(const char* str_id, ImGuiDataType type, void* v, const void* vmin, const void* vmax, const char* format, const void* step)
{
    ImGuiContext& g = *GImGui;
    ImGuiWindow* win = ImGui::GetCurrentWindow();

    if (win->SkipItems) {
        return false;
    }
    const ImGuiStyle& st = ImGui::GetStyle();
    const float s = ui_scale();
    const ImGuiID id = win->GetID(str_id);
    const float w = ImGui::CalcItemWidth();
    const float fh = ImGui::GetFrameHeight();
    char a[64], b[64], cur[64];

    ImGui::DataTypeFormatString(a, sizeof(a), type, vmin, format);
    ImGui::DataTypeFormatString(b, sizeof(b), type, vmax, format);
    const float value_w = std::max(ImGui::CalcTextSize(a).x, ImGui::CalcTextSize(b).x);
    const ImVec2 p = win->DC.CursorPos;
    const ImRect total(p, ImVec2(p.x + w, p.y + fh));
    /* the track ends a handle radius before the value, so the handle never covers it */
    const ImRect track_bb(p, ImVec2(std::max(p.x + 28.0f * s, p.x + w - value_w - 10.0f * s - 10.0f * s), p.y + fh));

    ImGui::ItemSize(total, st.FramePadding.y);
    if (!ImGui::ItemAdd(total, id, &total)) {
        return false;
    }
    const bool hovered = ImGui::ItemHoverable(track_bb, id, g.LastItemData.ItemFlags);
    const bool clicked = hovered && ImGui::IsMouseClicked(0, ImGuiInputFlags_None, id);
    const bool make_active = clicked || g.NavActivateId == id;

    if (make_active && clicked) {
        ImGui::SetKeyOwner(ImGuiKey_MouseLeft, id);
        ui_sound_claim(); /* grabbing a slider with the mouse makes no sound */
    }
    if (make_active) {
        ImGui::SetActiveID(id, win);
        ImGui::SetFocusID(id, win);
        ImGui::FocusWindow(win);
        g.ActiveIdUsingNavDirMask |= (1 << ImGuiDir_Left) | (1 << ImGuiDir_Right);
    }
    ImRect grab_bb;
    bool changed = ImGui::SliderBehavior(track_bb, id, type, v, vmin, vmax, format, ImGuiSliderFlags_AlwaysClamp, &grab_bb);

    /* Focused (not being dragged): Left and Right change the value at once, a step at a time, for the keyboard and the gamepad. */
    if (g.NavId == id && g.ActiveId != id && !(g.LastItemData.ItemFlags & ImGuiItemFlags_Disabled)) {
        static const ImGuiKey dec[] = { ImGuiKey_LeftArrow, ImGuiKey_GamepadDpadLeft, ImGuiKey_GamepadLStickLeft };
        static const ImGuiKey inc[] = { ImGuiKey_RightArrow, ImGuiKey_GamepadDpadRight, ImGuiKey_GamepadLStickRight };
        int dir = 0;
        const bool was_changed = changed;

        g_offer.change = true;
        for (ImGuiKey k : dec) {
            ImGui::SetKeyOwner(k, id);
            dir -= ImGui::IsKeyPressed(k, ImGuiInputFlags_Repeat, id) ? 1 : 0;
        }
        for (ImGuiKey k : inc) {
            ImGui::SetKeyOwner(k, id);
            dir += ImGui::IsKeyPressed(k, ImGuiInputFlags_Repeat, id) ? 1 : 0;
        }
        if (dir != 0) {
            if (type == ImGuiDataType_S32) {
                int nv = std::clamp(*(int*)v + dir * *(const int*)step, *(const int*)vmin, *(const int*)vmax);

                changed |= nv != *(int*)v;
                *(int*)v = nv;
            } else {
                float nv = std::clamp(*(float*)v + (float)dir * *(const float*)step, *(const float*)vmin, *(const float*)vmax);

                changed |= nv != *(float*)v;
                *(float*)v = nv;
            }
            g.NavCursorVisible = true;
            if (changed && !was_changed) {
                ui_sound(PORT_MENU_SOUND_CHANGE);
            } else {
                ui_sound_claim(); /* at an end: no sound */
            }
        }
    }
    if (changed) {
        ImGui::MarkItemEdited(id);
    }
    const Palette& pl = pal();
    const bool active = g.ActiveId == id;
    const float cy = p.y + fh * 0.5f;
    const float line_h = 4.0f * s;
    const float hx = (grab_bb.Min.x + grab_bb.Max.x) * 0.5f;
    const float r = 9.0f * s;
    const float lx0 = track_bb.Min.x + r * 0.5f, lx1 = track_bb.Max.x - r * 0.5f;

    win->DrawList->AddRectFilled(ImVec2(lx0, cy - line_h * 0.5f), ImVec2(lx1, cy + line_h * 0.5f), u32(pl.well_active), line_h * 0.5f);
    if (grab_bb.Max.x > grab_bb.Min.x) {
        win->DrawList->AddRectFilled(ImVec2(lx0, cy - line_h * 0.5f), ImVec2(hx, cy + line_h * 0.5f), u32(pl.accent), line_h * 0.5f);
        if (active) {
            win->DrawList->AddCircleFilled(ImVec2(hx, cy), r + 4.0f * s, u32(ImVec4(pl.accent.x, pl.accent.y, pl.accent.z, 0.30f)), 32);
        }
        win->DrawList->AddCircleFilled(ImVec2(hx, cy), hovered || active ? r + 1.0f * s : r, u32(ImVec4(1, 1, 1, 1)), 32);
    }
    ImGui::DataTypeFormatString(cur, sizeof(cur), type, v, format);
    const ImVec2 cs = ImGui::CalcTextSize(cur);

    win->DrawList->AddText(ImVec2(total.Max.x - cs.x, cy - cs.y * 0.5f), ImGui::GetColorU32(ImGuiCol_Text), cur);
    if (!row_owns(total)) {
        ImGui::RenderNavCursor(total, id);
    }
    return changed;
}

} // namespace

bool slider_int_widget(const char* str_id, int* v, int vmin, int vmax, const char* format, int step)
{
    return slider_scalar(str_id, ImGuiDataType_S32, v, &vmin, &vmax, format, &step);
}

bool slider_float_widget(const char* str_id, float* v, float vmin, float vmax, const char* format, float step)
{
    if (step <= 0.0f) {
        step = (vmax - vmin) / 50.0f;
    }
    return slider_scalar(str_id, ImGuiDataType_Float, v, &vmin, &vmax, format, &step);
}

bool begin_combo(const char* str_id, const char* preview)
{
    ImGuiWindow* win = ImGui::GetCurrentWindow();
    ImDrawList* dl = win->DrawList;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::CalcItemWidth();
    const float fh = ImGui::GetFrameHeight();
    const ImGuiStyle& st = ImGui::GetStyle();
    const bool skip = win->SkipItems;

    const bool owned = row_owns(ImRect(p, ImVec2(p.x + w, p.y + fh)));

    if (owned) {
        ImGui::PushStyleColor(ImGuiCol_NavCursor, ImVec4(0, 0, 0, 0)); /* the row draws the ring */
    }
    ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 1.0f);
    bool open = ImGui::BeginCombo(str_id, "", ImGuiComboFlags_CustomPreview | ImGuiComboFlags_NoArrowButton | ImGuiComboFlags_HeightLarge);
    ImGui::PopStyleVar();
    if (owned) {
        ImGui::PopStyleColor();
    }
    g_combo_step = 0;
    if (skip) {
        return open;
    }
    {
        /* Focused and closed: Left and Right step through the choices (combo_step applies it), for the keyboard and the gamepad, as a
         * focused slider changes its value. The keys belong to the select while it has the focus. */
        ImGuiContext& g = *GImGui;
        const ImGuiID id = g.LastItemData.ID;

        if (!open && id != 0 && g.NavId == id && !(g.LastItemData.ItemFlags & ImGuiItemFlags_Disabled)) {
            static const ImGuiKey dec[] = { ImGuiKey_LeftArrow, ImGuiKey_GamepadDpadLeft, ImGuiKey_GamepadLStickLeft };
            static const ImGuiKey inc[] = { ImGuiKey_RightArrow, ImGuiKey_GamepadDpadRight, ImGuiKey_GamepadLStickRight };

            for (ImGuiKey k : dec) {
                ImGui::SetKeyOwner(k, id);
                g_combo_step -= ImGui::IsKeyPressed(k, ImGuiInputFlags_Repeat, id) ? 1 : 0;
            }
            for (ImGuiKey k : inc) {
                ImGui::SetKeyOwner(k, id);
                g_combo_step += ImGui::IsKeyPressed(k, ImGuiInputFlags_Repeat, id) ? 1 : 0;
            }
            g_combo_step = std::clamp(g_combo_step, -1, 1);
            if (g_combo_step != 0) {
                g.NavCursorVisible = true;
            }
            g_offer.change = true;
        }
    }
    const float ic = icon_size(true);
    const ImVec2 a(p.x + st.FramePadding.x, p.y + st.FramePadding.y), b(p.x + w - st.FramePadding.x - ic - 6.0f, p.y + fh - st.FramePadding.y);

    dl->PushClipRect(ImVec2(p.x, p.y), ImVec2(p.x + w, p.y + fh), true);
    ImGui::RenderTextEllipsis(dl, a, b, b.x, b.x, preview, nullptr, nullptr);
    draw_icon(dl, ICON_CHEVRON_DOWN, ImVec2(p.x + w - st.FramePadding.x - ic * 0.5f, p.y + fh * 0.5f), u32(open ? pal().text : pal().text2), true);
    dl->PopClipRect();
    return open;
}

bool combo_item(const char* label, bool selected)
{
    const float fh = ImGui::GetFrameHeight();

    if (selected) {
        ImGui::PushStyleColor(ImGuiCol_Text, pal().accent_hover);
    }
    bool r = ImGui::Selectable(label, selected, 0, ImVec2(0.0f, fh));
    if (selected) {
        ImGui::PopStyleColor();
        ImGui::SetItemDefaultFocus();
    }
    return r;
}

int combo_step(int cur, int count)
{
    const int step = g_combo_step;

    g_combo_step = 0;
    if (step == 0 || count <= 0) {
        return cur;
    }
    const int next = std::clamp(cur + step, 0, count - 1); /* it stops at the ends (a held key does not run round) */

    if (next == cur) {
        ui_sound_claim();
        return cur;
    }
    ui_sound(PORT_MENU_SOUND_CHANGE);
    return next;
}

bool combo_widget(const char* str_id, int* cur, const char* const items[], int count)
{
    bool changed = false;
    const char* preview = *cur >= 0 && *cur < count ? items[*cur] : "";

    if (begin_combo(str_id, preview)) {
        for (int i = 0; i < count; i++) {
            ImGui::PushID(i);
            if (combo_item(items[i], i == *cur)) {
                changed = i != *cur;
                *cur = i;
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    const int next = combo_step(*cur, count);

    if (next != *cur) {
        *cur = next;
        changed = true;
    }
    return changed;
}

/* ---- drop-in versions of ImGui's widgets with a label (the other tabs' rows) --------------------------------------------------------- */

namespace {

/* "Label##id": a row with the label, or (a "##id" only label) just the control at the cursor. */
bool labelled_row(const char* label)
{
    const char* end = ImGui::FindRenderedTextEnd(label);

    if (end == label) {
        return false;
    }
    std::string text(label, end);

    row_label(text.c_str());
    return true;
}

} // namespace

bool checkbox(const char* label, bool* v)
{
    if (ImGui::FindRenderedTextEnd(label) != label) {
        row_next_switch(); /* only for the row this call starts ("##id": the row was started by row_label) */
    }
    labelled_row(label);
    bool r = toggle(label, v);

    row_focus_ring();
    return r;
}

bool slider_int(const char* label, int* v, int vmin, int vmax, const char* format)
{
    if (ImGui::FindRenderedTextEnd(label) != label) {
        row_next_control(180.0f * ui_scale(), 110.0f * ui_scale());
    }
    labelled_row(label);
    int range = vmax - vmin;
    bool r = slider_int_widget(label, v, vmin, vmax, format, range > 200 ? std::max(1, range / 100) : 1);

    row_focus_ring();
    return r;
}

bool combo(const char* label, int* cur, const char* const items[], int count)
{
    if (ImGui::FindRenderedTextEnd(label) != label) {
        const float w = row_select_width(items, count);

        row_next_control(w, w);
    }
    labelled_row(label);
    bool r = combo_widget(label, cur, items, count);

    row_focus_ring();
    return r;
}

bool icon_button(const char* str_id, Icon icon)
{
    const float fh = ImGui::GetFrameHeight();
    bool r = ImGui::Button(str_id, ImVec2(fh, fh));
    ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();

    draw_icon(ImGui::GetWindowDrawList(), icon, ImVec2((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f), ImGui::GetColorU32(ImGuiCol_Text), true);
    return r;
}

/* A table in a card: its cells do not take the card's text wrapping (an auto-sized column would shrink to a letter). */
bool begin_table(const char* str_id, int columns, ImGuiTableFlags flags)
{
    ImGui::PushTextWrapPos(-1.0f);
    if (!ImGui::BeginTable(str_id, columns, flags)) {
        ImGui::PopTextWrapPos();
        return false;
    }
    return true;
}

void end_table()
{
    ImGui::EndTable();
    ImGui::PopTextWrapPos();
}

bool chip(const char* label, bool* v)
{
    ImGuiWindow* win = ImGui::GetCurrentWindow();

    if (win->SkipItems) {
        return false;
    }
    const ImGuiStyle& st = ImGui::GetStyle();
    const float fh = ImGui::GetFrameHeight();
    const ImGuiID id = win->GetID(label);
    const ImVec2 ts = ImGui::CalcTextSize(label, nullptr, true);
    const ImVec2 p = win->DC.CursorPos;
    const ImRect bb(p, ImVec2(p.x + std::max(fh, ts.x + st.FramePadding.x * 2.0f), p.y + fh));

    ImGui::ItemSize(bb, st.FramePadding.y);
    if (!ImGui::ItemAdd(bb, id)) {
        return false;
    }
    bool hovered = false, held = false;
    bool pressed = ImGui::ButtonBehavior(bb, id, &hovered, &held);

    if (pressed) {
        *v = !*v;
        ui_sound(PORT_MENU_SOUND_TOGGLE);
        ImGui::MarkItemEdited(id);
    }
    const Palette& pl = pal();
    ImVec4 bg = *v ? (hovered ? pl.accent_hover : pl.accent) : (held ? pl.well_active : (hovered ? pl.well_hover : pl.well));

    win->DrawList->AddRectFilled(bb.Min, bb.Max, u32(bg), st.FrameRounding);
    ImGui::PushStyleColor(ImGuiCol_Text, *v ? ImVec4(0.04f, 0.07f, 0.13f, 1.0f) : pl.text);
    ImGui::RenderTextClipped(bb.Min, bb.Max, label, nullptr, &ts, ImVec2(0.5f, 0.5f), &bb);
    ImGui::PopStyleColor();
    ImGui::RenderNavCursor(bb, id);
    return pressed;
}

void flow(const char* next_button_label)
{
    const ImGuiStyle& st = ImGui::GetStyle();
    const float next_w = ImGui::CalcTextSize(next_button_label, nullptr, true).x + st.FramePadding.x * 2.0f;
    ImGuiWindow* win = ImGui::GetCurrentWindow();
    const float after = ImGui::GetItemRectMax().x + st.ItemSpacing.x;
    const float right = ImGui::GetCurrentTable() != nullptr ? win->WorkRect.Max.x : win->ContentRegionRect.Max.x;

    if (after + next_w <= right + 0.5f) {
        ImGui::SameLine();
    }
}

/* ---- tooltips --------------------------------------------------------------------------------------------------------------------- */

void show_tooltip(const char* text)
{
    const float s = ui_scale();

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f * s, 9.0f * s));
    ImGui::BeginTooltip();
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 24.0f);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
    ImGui::PopStyleVar();
}

/* ---- the footer's help line: the explanation of the row under the pointer, else of the focused one ------------------------------- */

namespace {

std::string g_help_hovered, g_help_focused, g_help_shown;
std::vector<std::string> g_help_all; /* every help text of the view this frame (help_collect_begin) */
bool g_help_collect;

/* Player language for text that comes from the settings' definitions and the mod loader: no references to the port's documents,
 * "Experimental" instead of the capitals, "1 mod" and "2 mods" instead of "mod(s)". */
std::string player_text(const char* in)
{
    std::string s(in);
    size_t at;

    while ((at = s.find("docs/")) != std::string::npos) {
        size_t open = s.rfind('(', at);
        size_t close = s.find(')', at);

        if (open != std::string::npos && close != std::string::npos) {
            size_t from = open > 0 && s[open - 1] == ' ' ? open - 1 : open;
            std::string inside = s.substr(open + 1, close - open - 1);
            size_t semi = inside.rfind(';', at - open - 1);

            if (semi != std::string::npos && inside.find("docs/") > semi) {
                s.erase(open + 1 + semi, close - (open + 1 + semi)); /* "(text; docs/x.md)" -> "(text)" */
            } else {
                s.erase(from, close + 1 - from);
            }
        } else {
            size_t end = s.find_first_of(" ,;)", at);

            s.erase(at, (end == std::string::npos ? s.size() : end) - at);
        }
    }
    while ((at = s.find("EXPERIMENTAL")) != std::string::npos) {
        s.replace(at, 12, "Experimental");
    }
    while ((at = s.find("(s)")) != std::string::npos) {
        /* the count is the number just before the word, or one word earlier ("1 table edit(s)") */
        bool one = false;
        size_t w = s.rfind(' ', at);

        for (int words = 0; words < 2 && w != std::string::npos && w > 0; words++) {
            size_t n_end = w;
            size_t n_begin = n_end;

            while (n_begin > 0 && s[n_begin - 1] >= '0' && s[n_begin - 1] <= '9') {
                n_begin--;
            }
            if (n_end > n_begin && (n_begin == 0 || s[n_begin - 1] == ' ' || s[n_begin - 1] == '(')) {
                one = s.substr(n_begin, n_end - n_begin) == "1";
                break;
            }
            w = s.rfind(' ', w - 1);
        }

        s.replace(at, 3, one ? "" : "s");
    }
    if (!s.empty() && s[0] >= 'a' && s[0] <= 'z') {
        s[0] = (char)(s[0] - 'a' + 'A'); /* the definitions' one-line help starts in lowercase */
    }
    if (!s.empty() && s.back() != '.' && s.back() != '!' && s.back() != '?' && s.back() != ')') {
        s += '.';
    }
    return s;
}

} // namespace

void help_line(const char* text)
{
    if (text == nullptr || text[0] == '\0') {
        return;
    }
    if (g_help_collect && (g_help_all.empty() || g_help_all.back() != text)) {
        g_help_all.push_back(text);
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) && !GImGui->NavCursorVisible) {
        g_help_hovered = text;
    } else if (ImGui::IsItemFocused() && GImGui->NavCursorVisible) {
        g_help_focused = text;
    }
}

void help_line_for_row(const char* text, bool row_hovered)
{
    if (text == nullptr || text[0] == '\0') {
        return;
    }
    if (row_hovered && !GImGui->NavCursorVisible) {
        g_help_hovered = text;
    }
    help_line(text);
}

const char* help_frame_text()
{
    g_help_shown = player_text(!g_help_hovered.empty() ? g_help_hovered.c_str() : g_help_focused.c_str());
    g_help_hovered.clear();
    g_help_focused.clear();
    return g_help_shown.c_str();
}

void help_collect_begin()
{
    g_help_all.clear();
    g_help_collect = true;
}

void help_collect_end()
{
    g_help_collect = false;
}

void help_measure(const char* text)
{
    if (g_help_collect && text != nullptr && text[0] != ' ') {
        g_help_all.push_back(text);
    }
}

const std::vector<std::string>& help_collected()
{
    return g_help_all;
}

std::string clean_text(const char* text)
{
    return player_text(text);
}

void key_words(const char* name, char* out, size_t size)
{
    static const struct {
        const char* key;
        const char* words;
    } k[] = {
        { "`", "Backquote" }, { "-", "Minus" }, { "=", "Equals" }, { "[", "Left bracket" }, { "]", "Right bracket" },
        { "\\", "Backslash" }, { ";", "Semicolon" }, { "'", "Apostrophe" }, { ",", "Comma" }, { ".", "Period" }, { "/", "Slash" },
        { "none", "None" }, { "(none)", "None" },
    };

    for (const auto& e : k) {
        if (strcmp(name, e.key) == 0) {
            snprintf(out, size, "%s", e.words);
            return;
        }
    }
    snprintf(out, size, "%s", name);
}

std::string display_path(const char* path)
{
    std::string s(path != nullptr ? path : "");
#ifdef _WIN32
    std::replace(s.begin(), s.end(), '/', '\\'); /* one slash style: the system's */
#endif
    return s;
}

void tooltip(const char* text)
{
    help_line(text); /* the explanation goes to the footer's help line */
}

} // namespace menu
