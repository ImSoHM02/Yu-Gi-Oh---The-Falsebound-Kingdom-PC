/*
 * The settings menu's panel: docked at the left over the running game, a sidebar of categories (Help pinned at its foot), a search
 * field over every category's settings, the category's cards, and a footer with the close key and the frame rate. It slides in and
 * out (the one animation) when the player toggles the menu. Navigation: the mouse, the keyboard (arrows, Enter or Space, Esc,
 * Ctrl+Tab, Ctrl+F, typing to search) and the gamepad (D-pad, A, B, the shoulder buttons). docs/settings-menu.md, "Layout".
 */
#include "port_menu.h"
#include "port_menu_internal.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_timer.h>
#include <imgui.h>
#include <imgui_internal.h>

#include "port_menu_sound.h"
#include "port_settings.h"

namespace menu {

/* Defined in port_menu.cpp. */
void draw_tab_body(int tab);
bool tab_visible(int tab);

namespace {

constexpr Icon kTabIcons[TAB_COUNT] = { ICON_GRAPHICS, ICON_AUDIO, ICON_CONTROLS, ICON_ENHANCEMENTS, ICON_CHEATS,
                                        ICON_MODS, ICON_VERSUS, ICON_DEVELOPER, ICON_HELP };
constexpr double kOpenSeconds = 0.18;
constexpr double kCloseSeconds = 0.15;

enum Zone { ZONE_NONE, ZONE_SIDEBAR, ZONE_CONTENT };

struct SearchEntry {
    int tab;
    std::string section;
    std::string label;
};

struct Jump {
    int tab = -1;
    std::string section, label;
    int frames = 0;       /* frames left to (re)apply the focus while the layout settles */
    bool focus_next = false; /* the row was drawn: its control (the next item) takes the focus */
};

struct ShellState {
    /* the slide */
    float shown = 0.0f;   /* 0 hidden .. 1 in place */
    int dir = 0;          /* +1 sliding in, -1 sliding out */
    uint64_t t0 = 0;
    float from = 0.0f;
    /* navigation */
    bool focus_sidebar = false;  /* put the navigation on the current category's row */
    bool cursor_on_open = false; /* show the focus ring at once (opened from the keyboard or gamepad) */
    bool enter_content = false;  /* move the navigation into the content */
    int verify_alive = 0;        /* frames until checking the restored content item still exists */
    ImGuiWindow* top = nullptr;
    ImGuiWindow* side = nullptr;
    Zone zone = ZONE_NONE;       /* where the navigation was at the end of the last frame */
    bool busy = false;           /* a popup open, an item active, a text field or a rebind: Esc and B belong to it */
    ImGuiID nav_last = 0;
    bool left_pending = false;
    ImGuiID left_from = 0;
    ImGuiID content_nav[TAB_COUNT] = {};
    ImGuiWindow* content_nav_win[TAB_COUNT] = {};
    float right_edge = 0.0f;
    bool pad = false; /* the gamepad was used last (the footer's prompts) */
    int help_lines = 0; /* lines of the footer's help band, from last frame's view (0: no row of the view has help) */
    /* the help line counts of the view's texts at help_cache_w and help_cache_fs (the panel width and the menu size) */
    std::unordered_map<std::string, int> help_cache;
    float help_cache_w = 0.0f, help_cache_fs = 0.0f;
    /* search */
    char query[128] = "";
    std::string last_query;
    bool search_focus = false;
    bool search_cursor_end = false;
    bool search_active = false;
    uint64_t indexed_ns = 0;
    std::vector<SearchEntry> index;
    Jump jump;
};
ShellState g_s;

bool g_panel_appearing; /* the panel's first frame: ImGui's own navigation start is still to be applied */
bool g_sound_claimed;   /* a widget played its own sound this frame (or took it silently): no general one */
int g_sound_quiet;      /* frames without the general sounds: the program put the focus somewhere (the menu opened) */
bool g_indexing;
int g_record_tab = -1;
std::string g_record_section;

uint64_t now_ns()
{
    return SDL_GetTicksNS();
}

float ease_out_expo(float t)
{
    return t >= 1.0f ? 1.0f : 1.0f - std::pow(2.0f, -10.0f * t);
}

std::string lower(const std::string& s)
{
    std::string r(s);

    for (char& c : r) {
        c = (char)std::tolower((unsigned char)c);
    }
    return r;
}

bool searching()
{
    return g_s.query[0] != '\0';
}

/* The categories in sidebar order, Help last (it is pinned at the foot). */
std::vector<int> visible_tabs()
{
    std::vector<int> v;

    for (int i = 0; i < TAB_COUNT; i++) {
        if (i != TAB_HELP && tab_visible(i)) {
            v.push_back(i);
        }
    }
    v.push_back(TAB_HELP);
    return v;
}

void select_tab(int tab)
{
    if (tab == shared().tab && !searching()) {
        return;
    }
    shared().tab = tab;
    shared().request_focus = -1; /* the player's own choice */
    g_s.query[0] = '\0';
}

/* ---- the search index -------------------------------------------------------------------------------------------------------------- */

void index_all(float width)
{
    ImGuiIO& io = ImGui::GetIO();

    g_s.index.clear();
    g_indexing = true;
    ImGui::SetNextWindowPos(ImVec2(-40000.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(width, io.DisplaySize.y));
    ImGui::Begin("##menu_index", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoBackground);
    for (int tab : visible_tabs()) {
        ImGui::PushID(tab);
        begin_tab_content(tab, width);
        draw_tab_body(tab);
        end_tab_content();
        ImGui::PopID();
    }
    ImGui::End();
    g_indexing = false;
    g_s.indexed_ns = now_ns();
}

bool matches(const SearchEntry& e, const std::vector<std::string>& words)
{
    std::string hay = lower(e.label + " " + e.section + " " + kTabNames[e.tab]);

    for (const std::string& w : words) {
        if (hay.find(w) == std::string::npos) {
            return false;
        }
    }
    return true;
}

/* One result: the setting's name, its group at the right; choosing it opens the category on that row. */
bool result_row(const SearchEntry& e, int n)
{
    ImGuiWindow* win = ImGui::GetCurrentWindow();
    const float s = ui_scale();
    const float h = 44.0f * s;
    ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    char id[32];

    snprintf(id, sizeof(id), "##result%d", n);
    if (n > 0) {
        p.y -= ImGui::GetStyle().ItemSpacing.y;
        ImGui::SetCursorScreenPos(p);
        win->DrawList->AddLine(p, ImVec2(p.x + w, p.y), u32(pal().line), std::max(1.0f, std::round(s)));
    }
    const ImRect bb(p, ImVec2(p.x + w, p.y + h));
    const ImGuiID gid = win->GetID(id);

    ImGui::ItemSize(bb);
    if (!ImGui::ItemAdd(bb, gid)) {
        return false;
    }
    bool hovered = false, held = false;
    bool pressed = ImGui::ButtonBehavior(bb, gid, &hovered, &held);
    const ImVec2 ls = ImGui::CalcTextSize(e.label.c_str());

    if (hovered || held) {
        win->DrawList->AddRectFilled(ImVec2(bb.Min.x - 8.0f * s, bb.Min.y + 2.0f * s), ImVec2(bb.Max.x + 8.0f * s, bb.Max.y - 2.0f * s),
                                     u32(held ? pal().well : pal().well_hover), 8.0f * s);
    }
    win->DrawList->AddText(ImVec2(bb.Min.x, bb.Min.y + (h - ls.y) * 0.5f), u32(pal().text), e.label.c_str());
    {
        ImFont* f = font(FONT_SMALL);
        const float fs = f->FontSize * ImGui::GetIO().FontGlobalScale;
        const float ic = icon_size(true);
        const ImVec2 ss = f->CalcTextSizeA(fs, 1e30f, 0.0f, e.section.c_str());
        const float right = bb.Max.x - ic - 8.0f * s;
        const float left = bb.Min.x + ls.x + 16.0f * s;

        if (right - ss.x > left) {
            win->DrawList->AddText(f, fs, ImVec2(right - ss.x, bb.Min.y + (h - ss.y) * 0.5f), u32(pal().text2), e.section.c_str());
        }
        draw_icon(win->DrawList, ICON_CHEVRON_RIGHT, ImVec2(bb.Max.x - ic * 0.5f, bb.Min.y + h * 0.5f), u32(pal().text2), true);
    }
    ImGui::RenderNavCursor(ImRect(ImVec2(bb.Min.x - 8.0f * s, bb.Min.y + 2.0f * s), ImVec2(bb.Max.x + 8.0f * s, bb.Max.y - 2.0f * s)), gid);
    return pressed;
}

void draw_results(float width)
{
    std::vector<std::string> words;
    std::string q = lower(g_s.query);
    size_t i = 0;

    while (i < q.size()) {
        size_t j = q.find(' ', i);

        if (j == std::string::npos) {
            j = q.size();
        }
        if (j > i) {
            words.push_back(q.substr(i, j - i));
        }
        i = j + 1;
    }
    begin_tab_content(-1, width);
    int total = 0;
    int n = 0;
    const SearchEntry* chosen = nullptr;

    for (int tab : visible_tabs()) {
        bool any = false;

        for (const SearchEntry& e : g_s.index) {
            if (e.tab != tab || !matches(e, words)) {
                continue;
            }
            if (!any) {
                section(kTabNames[tab]);
                any = true;
            }
            if (result_row(e, n++) && chosen == nullptr) {
                chosen = &e;
            }
            total++;
        }
        n = 0;
    }
    if (total == 0) {
        section("");
        strong("No setting matches \xE2\x80\x9C%s\xE2\x80\x9D.", g_s.query);
        paragraph("The search looks at the names of the settings and of their groups in every category. Esc clears it.");
    }
    end_tab_content();
    if (chosen != nullptr) {
        g_s.jump.tab = chosen->tab;
        g_s.jump.section = chosen->section;
        g_s.jump.label = chosen->label;
        g_s.jump.frames = 6;
        g_s.jump.focus_next = false;
        printf("[menu] search: %s > %s > %s\n", kTabNames[chosen->tab], chosen->section.c_str(), chosen->label.c_str());
        select_tab(chosen->tab);
    }
}

/* ---- pieces of the panel ----------------------------------------------------------------------------------------------------------- */

void side_row(int tab, float width, bool compact)
{
    ImGuiContext& g = *GImGui;
    ImGuiWindow* win = ImGui::GetCurrentWindow();
    const float s = ui_scale();
    const float h = 44.0f * s;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const ImRect bb(p, ImVec2(p.x + width, p.y + h));
    const ImGuiID id = win->GetID(kTabIds[tab]);

    ImGui::ItemSize(bb);
    if (!ImGui::ItemAdd(bb, id)) {
        return;
    }
    bool hovered = false, held = false;
    const bool pressed = ImGui::ButtonBehavior(bb, id, &hovered, &held);
    const bool by_nav = pressed && g.NavActivateId == id;
    const bool selected = shared().tab == tab && !searching();
    const Palette& pl = pal();

    if (selected || hovered || held) {
        win->DrawList->AddRectFilled(bb.Min, bb.Max, u32(selected ? pl.card : (held ? pl.card : ImVec4(0.11f, 0.114f, 0.133f, 1.0f))), 8.0f * s);
    }
    const float ic = icon_size(false);
    const float cx = compact ? (bb.Min.x + bb.Max.x) * 0.5f : bb.Min.x + 14.0f * s + ic * 0.5f;

    draw_icon(win->DrawList, kTabIcons[tab], ImVec2(cx, p.y + h * 0.5f), u32(selected ? pl.accent : (hovered ? pl.text : pl.text2)));
    if (!compact) {
        const ImVec2 ts = ImGui::CalcTextSize(kTabNames[tab]);

        win->DrawList->AddText(ImVec2(bb.Min.x + 26.0f * s + ic, p.y + (h - ts.y) * 0.5f), u32(selected || hovered ? pl.text : pl.text2),
                               kTabNames[tab]);
    } else if (hovered) {
        ImGui::SetTooltip("%s", kTabNames[tab]);
    }
    ImGui::RenderNavCursor(bb, id);
    if (g_s.focus_sidebar && tab == shared().tab) {
        ImGui::FocusItem();
        g.NavInitRequest = false; /* the panel's own navigation start would put it on the first row */
        g.NavInitResult.ID = 0;
        if (g_s.cursor_on_open) {
            ImGui::SetNavCursorVisible(true);
        }
        g_s.focus_sidebar = false;
        g_s.cursor_on_open = false;
    }
    if (pressed) {
        select_tab(tab);
        if (by_nav) {
            g_s.enter_content = true; /* Enter or A: into the category */
        }
    } else if (ImGui::IsItemFocused() && g.NavCursorVisible && g.NavId != g_s.nav_last && shared().tab != tab) {
        select_tab(tab); /* moving along the sidebar with the keyboard or gamepad shows each category */
    }
}

int search_callback(ImGuiInputTextCallbackData* data)
{
    if (g_s.search_cursor_end) {
        data->CursorPos = data->SelectionStart = data->SelectionEnd = data->BufTextLen;
        g_s.search_cursor_end = false;
    }
    return 0;
}

void search_field(ImVec2 p, float w)
{
    ImGuiContext& g = *GImGui;
    ImGuiWindow* win = ImGui::GetCurrentWindow();
    const float s = ui_scale();
    const float h = 40.0f * s;
    const Palette& pl = pal();
    const float ic = icon_size(true);
    const bool has_text = g_s.query[0] != '\0';
    const float clear_w = has_text ? h : 0.0f;

    win->DrawList->AddRectFilled(p, ImVec2(p.x + w, p.y + h), u32(pl.card), 8.0f * s);
    draw_icon(win->DrawList, ICON_SEARCH, ImVec2(p.x + 14.0f * s + ic * 0.5f, p.y + h * 0.5f), u32(pl.text2), true);
    ImGui::SetCursorScreenPos(ImVec2(p.x + 22.0f * s + ic, p.y));
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_NavCursor, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0.0f, (h - ImGui::GetFontSize()) * 0.5f));
    ImGui::SetNextItemWidth(w - (22.0f * s + ic) - 12.0f * s - clear_w);
    if (g_s.search_focus) {
        ImGui::SetKeyboardFocusHere();
        g_s.search_focus = false;
    }
    ImGui::InputTextWithHint("##search", "Search settings", g_s.query, sizeof(g_s.query),
                             ImGuiInputTextFlags_EscapeClearsAll | ImGuiInputTextFlags_CallbackAlways, search_callback);
    const bool focused = ImGui::IsItemFocused();
    g_s.search_active = ImGui::IsItemActive();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(4);
    if (g_s.search_active) {
        win->DrawList->AddRect(p, ImVec2(p.x + w, p.y + h), u32(pl.accent), 8.0f * s, 0, std::max(1.0f, 1.5f * s));
    } else if (focused && g.NavCursorVisible) {
        win->DrawList->AddRect(ImVec2(p.x - 3.0f * s, p.y - 3.0f * s), ImVec2(p.x + w + 3.0f * s, p.y + h + 3.0f * s), u32(pl.accent), 10.0f * s, 0,
                               std::max(2.0f, 2.0f * s));
    }
    if (has_text) {
        const ImRect bb(ImVec2(p.x + w - clear_w, p.y), ImVec2(p.x + w, p.y + h));
        const ImGuiID id = win->GetID("##search_clear");

        ImGui::SetCursorScreenPos(bb.Min);
        ImGui::ItemSize(bb);
        if (ImGui::ItemAdd(bb, id, nullptr, ImGuiItemFlags_NoNav)) {
            bool hovered = false, held = false;

            if (ImGui::ButtonBehavior(bb, id, &hovered, &held)) {
                g_s.query[0] = '\0';
            }
            draw_icon(win->DrawList, ICON_CLOSE, bb.GetCenter(), u32(hovered ? pl.text : pl.text2), true);
        }
    }
}

/* The footer's prompts for the device the player used last: drawn button glyphs for the gamepad, key names for the keyboard. */
/* The arrow glyphs (Left, Right): a round pill with a drawn triangle, not a character of the font. */
const char* const kArrowLeft = "\x01L";
const char* const kArrowRight = "\x01R";

float glyph(ImDrawList* dl, ImFont* fb, float fs, ImVec2 p, const char* label)
{
    const float s = ui_scale();
    const float h = fs + 4.0f * s;

    if (label[0] == '\x01') {
        /* a triangle 40% of the pill's height tall and 34% wide, pointing left or right, centred on its centroid */
        const ImVec2 c(p.x + h * 0.5f, p.y - 2.0f * s + h * 0.5f);
        const float th = h * 0.40f, tw = h * 0.34f;
        const float dir = label[1] == 'L' ? -1.0f : 1.0f;
        const float tip = c.x + dir * tw * (2.0f / 3.0f), base = c.x - dir * tw * (1.0f / 3.0f);

        dl->AddRectFilled(ImVec2(p.x, p.y - 2.0f * s), ImVec2(p.x + h, p.y - 2.0f * s + h), u32(pal().well_active), h * 0.5f);
        if (dir < 0.0f) {
            dl->AddTriangleFilled(ImVec2(tip, c.y), ImVec2(base, c.y + th * 0.5f), ImVec2(base, c.y - th * 0.5f), u32(pal().text));
        } else {
            dl->AddTriangleFilled(ImVec2(tip, c.y), ImVec2(base, c.y - th * 0.5f), ImVec2(base, c.y + th * 0.5f), u32(pal().text));
        }
        return h;
    }
    const ImVec2 ts = fb->CalcTextSizeA(fs, 1e30f, 0.0f, label);
    const float w = std::max(h, ts.x + 10.0f * s);

    dl->AddRectFilled(ImVec2(p.x, p.y - 2.0f * s), ImVec2(p.x + w, p.y - 2.0f * s + h), u32(pal().well_active), h * 0.5f);
    dl->AddText(fb, fs, ImVec2(p.x + (w - ts.x) * 0.5f, p.y), u32(pal().text), label);
    return w;
}

float prompt_text(ImDrawList* dl, ImFont* f, float fs, ImVec2 p, const char* text)
{
    dl->AddText(f, fs, p, u32(pal().text2), text);
    return f->CalcTextSizeA(fs, 1e30f, 0.0f, text).x;
}

float glyph_width(ImFont* fb, float fs, const char* label)
{
    const float s = ui_scale();

    if (label[0] == '\x01') {
        return fs + 4.0f * s;
    }
    return std::max(fs + 4.0f * s, fb->CalcTextSizeA(fs, 1e30f, 0.0f, label).x + 10.0f * s);
}

/* One prompt of the footer: one or two button glyphs and what they do. `drop`: 0 always stays; otherwise, when the prompts do not fit,
 * the prompt with the highest `drop` gives way first. `brk`: on two lines, the bottom line starts here (the way back and what
 * follows it). */
struct Prompt {
    const char* g1;
    const char* g2;
    const char* text;
    int drop;
    bool brk;
};

float prompt_width(ImFont* f, ImFont* fb, float fs, const Prompt& pr)
{
    const float gap = 5.0f * ui_scale();

    return glyph_width(fb, fs, pr.g1) + gap + (pr.g2 != nullptr ? glyph_width(fb, fs, pr.g2) + gap : 0.0f) +
           (pr.text != nullptr ? f->CalcTextSizeA(fs, 1e30f, 0.0f, pr.text).x : 0.0f);
}

/* The width of list[from, to) on one line. */
float prompts_width(ImFont* f, ImFont* fb, float fs, const std::vector<Prompt>& list, size_t from, size_t to)
{
    const float sep = 14.0f * ui_scale();
    float w = 0.0f;

    for (size_t i = from; i < to; i++) {
        w += (i > from ? sep : 0.0f) + prompt_width(f, fb, fs, list[i]);
    }
    return w;
}

/* The pitch of two prompt lines: a glyph's pill (the font size and 4 px) and 6 px between the pills. */
float prompt_pitch(float fs)
{
    return fs + 10.0f * ui_scale();
}

/* The prompts for the device in use, in their order. `close_key` keeps the bound close key's name alive while they are drawn. */
std::vector<Prompt> build_prompts(bool in_sidebar, bool change, bool reset, std::string& close_key)
{
    std::vector<Prompt> list;

    if (g_s.pad) {
        /* in the content B goes back, so the way to close is holding Back. A, B and the close hint always stay; when the prompts do
         * not fit the category prompt gives way first, then the reset, then the change */
        const bool hold = !in_sidebar && port_settings_get_int("menu.gamepad_open") != 0;

        list.push_back({ "A", nullptr, "Select", 0, false });
        if (change) {
            list.push_back({ kArrowLeft, kArrowRight, "Change", 1, false });
        }
        if (reset) {
            list.push_back({ "Y", nullptr, "Reset", 2, false });
        }
        list.push_back({ "B", nullptr, in_sidebar ? "Close" : "Back", 0, true });
        if (hold) {
            list.push_back({ "Hold Back", nullptr, "Close", 0, false });
        }
        list.push_back({ "LB", "RB", "Category", 3, false });
    } else {
        /* the close key and Esc always stay; the search prompt gives way first, then the reset, then the change */
        const int sc = toggle_scancode();
        char key[48];

        snprintf(key, sizeof(key), "%s", sc != 0 ? SDL_GetScancodeName((SDL_Scancode)sc) : "");
        close_key = key;
        if (!close_key.empty()) {
            list.push_back({ close_key.c_str(), nullptr, "Close", 0, false });
        }
        if (change) {
            list.push_back({ kArrowLeft, kArrowRight, "Change", 1, false });
        }
        if (reset) {
            list.push_back({ "Del", nullptr, "Reset", 2, false });
        }
        list.push_back({ "Esc", nullptr, in_sidebar ? "Close" : "Back", 0, true });
        list.push_back({ "Ctrl+F", nullptr, "Search", 3, false });
    }
    return list;
}

/* How many prompt lines the footer has (1 or 2): two when the content's whole list (as if the focused row offered both Change and
 * Reset) is longer than the bottom line's `room`. It depends only on the device and the panel's width, so the footer keeps its height
 * while the focus moves between rows and between the sidebar and the content. */
int prompt_lines(ImFont* f, ImFont* fb, float fs, float room)
{
    std::string close_key;
    const std::vector<Prompt> list = build_prompts(false, true, true, close_key);

    return prompts_width(f, fb, fs, list, 0, list.size()) <= room ? 1 : 2;
}

void draw_prompt_run(ImDrawList* dl, ImFont* f, ImFont* fb, float fs, ImVec2 p, const std::vector<Prompt>& list, size_t from,
                     size_t to)
{
    const float s = ui_scale();
    const float gap = 5.0f * s, sep = 14.0f * s;
    float x = p.x;

    for (size_t i = from; i < to; i++) {
        const Prompt& pr = list[i];

        x += glyph(dl, fb, fs, ImVec2(x, p.y), pr.g1) + gap;
        if (pr.g2 != nullptr) {
            x += glyph(dl, fb, fs, ImVec2(x, p.y), pr.g2) + gap;
        }
        if (pr.text != nullptr) {
            x += prompt_text(dl, f, fs, ImVec2(x, p.y), pr.text);
        }
        x += sep;
    }
}

/* The prompts in their order on `lines` lines: the bottom one at `p` with `room` (left of the frame rate), the top one
 * `prompt_pitch` above it with `room_top`. On two lines the bottom line starts at the way back when both halves fit, otherwise the top
 * line takes what fits in order and the bottom line the rest. Only when that is not enough do prompts give way by their `drop` rank
 * (the way to close the menu and the way back never do). */
void draw_prompt_lines(ImDrawList* dl, ImFont* f, ImFont* fb, float fs, ImVec2 p, float room, float room_top, int lines,
                       std::vector<Prompt> list)
{
    for (;;) {
        size_t split = 0; /* where the bottom line starts; the top line holds list[0, split) */
        bool fits;

        if (lines < 2) {
            fits = prompts_width(f, fb, fs, list, 0, list.size()) <= room;
        } else {
            size_t b = 0;

            while (b < list.size() && !list[b].brk) {
                b++;
            }
            if (b < list.size() && prompts_width(f, fb, fs, list, 0, b) <= room_top &&
                prompts_width(f, fb, fs, list, b, list.size()) <= room) {
                split = b;
                fits = true;
            } else {
                while (split < list.size() && prompts_width(f, fb, fs, list, 0, split + 1) <= room_top) {
                    split++;
                }
                fits = prompts_width(f, fb, fs, list, split, list.size()) <= room;
            }
        }
        size_t worst = list.size();

        for (size_t i = 0; i < list.size(); i++) {
            if (list[i].drop > 0 && (worst == list.size() || list[i].drop > list[worst].drop)) {
                worst = i;
            }
        }
        if (fits || worst == list.size()) {
            if (split > 0) {
                draw_prompt_run(dl, f, fb, fs, ImVec2(p.x, p.y - prompt_pitch(fs)), list, 0, split);
            }
            draw_prompt_run(dl, f, fb, fs, p, list, split, list.size());
            return;
        }
        list.erase(list.begin() + (std::ptrdiff_t)worst);
    }
}

void draw_prompts(ImDrawList* dl, ImFont* f, ImFont* fb, float fs, ImVec2 p, float room, float room_top, int lines)
{
    const bool in_sidebar = g_s.zone == ZONE_SIDEBAR;
    /* what the focused control offers (a select or a slider: Left and Right; a changed setting: its reset) */
    const bool change = !in_sidebar && focus_offer().change;
    const bool reset = !in_sidebar && focus_offer().reset;
    std::string close_key;

    draw_prompt_lines(dl, f, fb, fs, p, room, room_top, lines, build_prompts(in_sidebar, change, reset, close_key));
}

/* The help band's lines for `text` at `width` (0 for no text, at most 4): longer than four lines, `text` is cut to the whole sentences
 * that fit (never a sentence cut in the middle). */
int help_fit(ImFont* f, float fs, float width, std::string& text)
{
    if (text.empty()) {
        return 0;
    }
    if (f->CalcTextSizeA(fs, 1e30f, width, text.c_str()).y > fs * 4.0f + 1.0f) {
        for (size_t at = text.rfind(". "); at != std::string::npos; at = at > 0 ? text.rfind(". ", at - 1) : std::string::npos) {
            text.resize(at + 1);
            if (f->CalcTextSizeA(fs, 1e30f, width, text.c_str()).y <= fs * 4.0f + 1.0f) {
                break;
            }
        }
    }
    const float hh = f->CalcTextSizeA(fs, 1e30f, width, text.c_str()).y;

    return std::min(4, std::max(1, (int)std::ceil(hh / fs - 0.01f)));
}

/* The frame rate's width at the footer's right end: "000 fps" at least, in the glyphs' font. */
float footer_fps_width(float fs)
{
    return font(FONT_HEADING)->CalcTextSizeA(fs, 1e30f, 0.0f, "000 fps").x;
}

/* Which device the player used last: the gamepad, or the keyboard and mouse. */
void note_device()
{
    ImGuiIO& io = ImGui::GetIO();

    for (int k = ImGuiKey_GamepadStart; k <= ImGuiKey_GamepadRStickDown; k++) {
        if (ImGui::IsKeyPressed((ImGuiKey)k, false)) {
            g_s.pad = true;
        }
    }
    if (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f || ImGui::IsAnyMouseDown() || io.MouseWheel != 0.0f) {
        g_s.pad = false;
    }
    for (int k = ImGuiKey_NamedKey_BEGIN; k < ImGuiKey_GamepadStart; k++) {
        if (ImGui::IsKeyPressed((ImGuiKey)k, false)) {
            g_s.pad = false;
        }
    }
}

/* The keyboard and gamepad keys of the panel itself, with the state of the last frame (ImGui already used this frame's presses for
 * popups, active items and text fields). */
void panel_keys()
{
    ImGuiContext& g = *GImGui;
    const bool cancel = ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false);
    const bool in_menu = g_s.zone != ZONE_NONE;

    if (g_s.left_pending) {
        g_s.left_pending = false;
        if (g_s.zone == ZONE_CONTENT && g.NavId == g_s.left_from && g.ActiveId == 0) {
            g_s.focus_sidebar = true; /* Left with nothing to its left: back to the sidebar */
            g_s.cursor_on_open = true;
        }
    }
    if (cancel && (in_menu || g_s.busy)) {
        ui_sound(PORT_MENU_SOUND_BACK); /* an open select, a rebind, the content or the search go back (closing plays its own) */
    }
    if (cancel && in_menu && !g_s.busy && !controls_capturing()) {
        if (g_s.zone == ZONE_SIDEBAR) {
            printf("[menu] closed with %s\n", ImGui::IsKeyPressed(ImGuiKey_Escape, false) ? "Esc" : "B");
            set_open(false, true); /* the player closed it: it slides out */
            return;
        }
        g_s.query[0] = '\0';
        g_s.focus_sidebar = true;
        g_s.cursor_on_open = true;
    }
    if (!in_menu || g_s.busy) {
        return;
    }
    /* the shoulder buttons, Ctrl+Tab and Ctrl+Page Up / Down: the previous or next category */
    int step = 0;

    if (ImGui::IsKeyPressed(ImGuiKey_GamepadL1, false) || ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Tab) ||
        ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_PageUp)) {
        step = -1;
    } else if (ImGui::IsKeyPressed(ImGuiKey_GamepadR1, false) || ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Tab) ||
               ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_PageDown)) {
        step = 1;
    }
    if (step != 0) {
        std::vector<int> tabs = visible_tabs();

        ui_sound(PORT_MENU_SOUND_PAGE);
        int at = 0;

        for (int i = 0; i < (int)tabs.size(); i++) {
            if (tabs[i] == shared().tab) {
                at = i;
            }
        }
        at = (at + step + (int)tabs.size()) % (int)tabs.size();
        select_tab(tabs[at]);
        if (g_s.zone == ZONE_CONTENT) {
            g_s.enter_content = true;
            g_s.content_nav[tabs[at]] = 0;
        } else {
            g_s.focus_sidebar = true;
        }
        g_s.cursor_on_open = true;
    }
    /* Right (or Enter / A, handled by the row) in the sidebar: into the category */
    if (g_s.zone == ZONE_SIDEBAR && (ImGui::IsKeyPressed(ImGuiKey_RightArrow) || ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight))) {
        g_s.enter_content = true;
    }
    /* Ctrl+F, or typing a letter or digit: the search field */
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_F)) {
        g_s.search_focus = true;
    } else if (!g.IO.KeyCtrl && !g.IO.KeyAlt && !g.IO.KeySuper) {
        for (int k = ImGuiKey_A; k <= ImGuiKey_Z && !g_s.search_focus; k++) {
            if (ImGui::IsKeyPressed((ImGuiKey)k, false)) {
                size_t n = strlen(g_s.query);

                if (n + 1 < sizeof(g_s.query)) {
                    g_s.query[n] = (char)((g.IO.KeyShift ? 'A' : 'a') + (k - ImGuiKey_A));
                    g_s.query[n + 1] = '\0';
                }
                g_s.search_focus = true;
                g_s.search_cursor_end = true;
                ui_sound_claim(); /* typing goes to the search field without a sound */
            }
        }
    }
}

/* The general sounds of this frame, unless a widget played its own (ui_sound): an item activated (A, Enter or Space, or a click),
 * else the keyboard or gamepad focus moved. Not while the program moves the focus (the menu opening, a screen the program opened). */
void frame_sounds()
{
    ImGuiContext& g = *GImGui;
    const bool claimed = g_sound_claimed;

    g_sound_claimed = false;
    if (g_sound_quiet > 0) {
        g_sound_quiet--;
        return;
    }
    if (claimed || !shared().open || g_panel_appearing) {
        return;
    }
    const bool text = g.ActiveId != 0 && g.ActiveId == g.InputTextState.ID;

    if ((g.NavActivatePressedId != 0 || (ImGui::IsMouseClicked(0) && g.ActiveId != 0 && g.ActiveIdIsJustActivated)) && !text) {
        port_menu_sound(PORT_MENU_SOUND_DECIDE);
        g_sound_quiet = 2; /* where the press moves the focus (into a category, a list that opens) makes no second sound */
    } else if (g.NavId != 0 && g.NavId != g_s.nav_last && g.NavCursorVisible) {
        port_menu_sound(PORT_MENU_SOUND_MOVE);
    }
}

/* Where the navigation is, for the next frame's keys. */
void note_zone()
{
    ImGuiContext& g = *GImGui;
    ImGuiWindow* nw = g.NavWindow;

    g_s.zone = ZONE_NONE;
    if (nw != nullptr && g_s.side != nullptr && nw->RootWindowForNav == g_s.side) {
        g_s.zone = ZONE_SIDEBAR;
    } else if (nw != nullptr && g_s.top != nullptr && nw->RootWindow == g_s.top) {
        g_s.zone = ZONE_CONTENT;
    }
    g_s.busy = g.ActiveId != 0 || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId) || controls_capturing() || g.IO.WantTextInput;
    if (g_s.zone == ZONE_CONTENT && !searching() && g.NavId != 0 && g.NavIdIsAlive) {
        g_s.content_nav[shared().tab] = g.NavId;
        g_s.content_nav_win[shared().tab] = nw;
    }
    if (g_s.verify_alive > 0 && --g_s.verify_alive == 0 && g_s.zone == ZONE_CONTENT && !g.NavIdIsAlive) {
        ImGui::FocusWindow(g_s.top);
        ImGui::NavInitWindow(g_s.top, true); /* the remembered item is gone: the first one */
    }
    /* Left this frame with nothing claiming it (a focused slider does): if the focus does not move, it goes back to the sidebar */
    if (g_s.zone == ZONE_CONTENT && g.ActiveId == 0 && !g_s.busy &&
        (ImGui::IsKeyPressed(ImGuiKey_LeftArrow) || ImGui::IsKeyPressed(ImGuiKey_GamepadDpadLeft)) &&
        ImGui::GetKeyOwner(ImGuiKey_LeftArrow) == ImGuiKeyOwner_NoOwner && ImGui::GetKeyOwner(ImGuiKey_GamepadDpadLeft) == ImGuiKeyOwner_NoOwner) {
        g_s.left_pending = true;
        g_s.left_from = g.NavId;
    }
    g_s.nav_last = g.NavId;
}

} // namespace

void ui_sound(int kind)
{
    port_menu_sound((PortMenuSound)kind);
    g_sound_claimed = true;
    if (kind != PORT_MENU_SOUND_MOVE && kind != PORT_MENU_SOUND_CHANGE) {
        g_sound_quiet = std::max(g_sound_quiet, 2); /* the focus that follows (back to the sidebar, a new category) makes no second sound */
    }
}

void ui_sound_claim()
{
    g_sound_claimed = true;
}

/* ---- the search index's recording (called by row_label and section) --------------------------------------------------------------- */

void search_begin_tab(int tab)
{
    g_record_tab = tab;
    g_record_section.clear();
}

void search_end_tab()
{
    if (g_s.jump.focus_next && g_record_tab == g_s.jump.tab) {
        ImGui::FocusItem(); /* a custom row was the tab's last: its last item */
        ImGui::ScrollToItem(ImGuiScrollFlags_AlwaysCenterY);
        ImGui::SetNavCursorVisible(true);
        g_s.jump.focus_next = false;
    }
    g_record_tab = -1;
}

void search_set_section(const char* title)
{
    if (g_s.jump.focus_next && g_record_tab == g_s.jump.tab) {
        ImGui::FocusItem();
        ImGui::ScrollToItem(ImGuiScrollFlags_AlwaysCenterY);
        ImGui::SetNavCursorVisible(true);
        g_s.jump.focus_next = false;
    }
    g_record_section = title;
}

void search_record(const char* label, const char* label_end)
{
    if (g_record_tab < 0) {
        return;
    }
    if (g_s.jump.focus_next && g_record_tab == g_s.jump.tab) {
        ImGui::FocusItem(); /* the previous row's last item */
        ImGui::ScrollToItem(ImGuiScrollFlags_AlwaysCenterY);
        ImGui::SetNavCursorVisible(true);
        g_s.jump.focus_next = false;
    }
    std::string text(label, label_end != nullptr ? label_end : label + strlen(label));

    if (g_indexing) {
        for (const SearchEntry& e : g_s.index) {
            if (e.tab == g_record_tab && e.label == text && e.section == g_record_section) {
                return;
            }
        }
        g_s.index.push_back({ g_record_tab, g_record_section, text });
        return;
    }
    if (g_s.jump.frames > 0 && g_record_tab == g_s.jump.tab && text == g_s.jump.label && g_record_section == g_s.jump.section) {
        g_s.jump.focus_next = true;
    }
}

void search_card_begin(const char* title)
{
    /* the card that holds the chosen row: scrolled to the top part of the content first, because a card scrolled out of view
     * submits no items (the row could not take the focus); the row is centred once it is drawn */
    if (!g_indexing && g_s.jump.frames > 0 && g_record_tab == g_s.jump.tab && g_s.jump.section == title) {
        ImGui::SetScrollHereY(0.15f);
    }
}

bool search_indexing()
{
    return g_indexing;
}

/* After a setting row's control: the search's jump puts the focus on it. */
void search_row_done()
{
    if (g_s.jump.focus_next) {
        ImGui::FocusItem();
        ImGui::ScrollToItem(ImGuiScrollFlags_AlwaysCenterY);
        ImGui::SetNavCursorVisible(true);
        g_s.jump.focus_next = false;
    }
}

bool take_open_focus(const char* what)
{
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    ImGuiID id = ImGui::GetItemID();

    if (g_indexing || shared().request_focus < 0 || shared().request_focus != shared().tab || g_panel_appearing || id == 0 ||
        ImGui::GetFrameCount() <= shared().request_focus_frame) {
        return false; /* (asked in this frame: the old screen's button that was just pressed, drawn before the new screen) */
    }
    /* as a click on the item does (ButtonBehavior), with the navigation frame shown: Enter, Space or the pad's A press it */
    ImGui::FocusWindow(window);
    ImGui::SetFocusID(id, window);
    ImGui::SetNavCursorVisible(true);
    shared().request_focus = -1;
    shared().focus_first = false;
    g_sound_quiet = 2; /* the program moved the focus: no sound */
    printf("[menu] the %s tab opened by itself: the navigation is on %s\n", kTabNames[shared().tab], what);
    return true;
}

void shell_opened(bool animate)
{
    g_s.from = g_s.shown;
    g_s.dir = 1;
    g_s.t0 = now_ns();
    if (!animate) {
        g_s.shown = 1.0f;
        g_s.dir = 0;
    }
    g_s.query[0] = '\0';
    g_s.jump = Jump();
    g_s.left_pending = false;
    g_s.indexed_ns = 0;
    g_sound_quiet = 3; /* the focus the menu starts with makes no sound (opening plays its own) */
    if (shared().request_focus < 0) {
        g_s.focus_sidebar = true; /* the navigation starts on the current category */
        g_s.cursor_on_open = animate;
    }
}

void shell_closed(bool animate)
{
    g_s.from = g_s.shown;
    g_s.dir = -1;
    g_s.t0 = now_ns();
    if (!animate) {
        g_s.shown = 0.0f;
        g_s.dir = 0;
    }
    g_s.focus_sidebar = false;
    g_s.enter_content = false;
}

void shell_set_search(const char* text)
{
    snprintf(g_s.query, sizeof(g_s.query), "%s", text);
    if (text[0] != '\0') {
        printf("[menu] search: \"%s\"\n", g_s.query);
    }
}

float shell_right_edge()
{
    return g_s.right_edge;
}

void draw_shell()
{
    ImGuiContext& g = *GImGui;
    ImGuiIO& io = ImGui::GetIO();
    const float s = ui_scale();
    const bool open = shared().open && shared().panel;

    /* the slide: in over 180 ms, out over 150 ms, exponential ease-out */
    if (g_s.dir != 0) {
        const double dur = g_s.dir > 0 ? kOpenSeconds : kCloseSeconds;
        const float t = (float)std::min(1.0, (double)(now_ns() - g_s.t0) * 1e-9 / dur);
        const float e = ease_out_expo(t);

        g_s.shown = g_s.from + ((g_s.dir > 0 ? 1.0f : 0.0f) - g_s.from) * e;
        if (t >= 1.0f) {
            g_s.shown = g_s.dir > 0 ? 1.0f : 0.0f;
            g_s.dir = 0;
        }
    } else if (open && g_s.shown <= 0.0f) {
        g_s.shown = 1.0f; /* panel=1 after panel=0 */
    }
    if (!open && g_s.dir == 0) {
        g_s.shown = 0.0f;
    }
    if (shared().request_tab >= 0 && shared().request_tab < TAB_COUNT && tab_visible(shared().request_tab)) {
        shared().tab = shared().request_tab; /* port_menu_open_tab, tab=: shown from this frame on (request_tab is cleared at its end) */
    }
    if (g_s.shown <= 0.0f) {
        g_s.right_edge = 0.0f;
        g_s.zone = ZONE_NONE;
        g_sound_claimed = false;
        return;
    }
    focus_offer() = FocusOffer(); /* the widgets say again this frame what the focused one offers */
    note_device();
    if (open) {
        panel_keys();
        if (!shared().open) {
            return; /* closed by Esc or B: the slide out starts next frame */
        }
    }

    /* geometry: 620 x 900 at scale 1 (43% of a 1440 x 900 window). The game stays visible: the panel is never wider than 62% of the
     * window, and once the full panel would be wider than that (a large menu size, a narrow window) the sidebar keeps only its icons,
     * which leaves the content its width. */
    const float W_disp = io.DisplaySize.x, H = io.DisplaySize.y;
    const float pad = 22.0f * s;
    const float cap = W_disp * 0.62f;
    const float panel_w = std::min(620.0f * s, cap);
    float side_w = 178.0f * s;
    bool compact = 620.0f * s > cap || panel_w - side_w - 2.0f * pad < 300.0f * s;

    if (compact) {
        side_w = 64.0f * s; /* the icon rail */
    }
    const float content_w = std::max(120.0f * s, panel_w - side_w - 2.0f * pad);
    const float gutter = pad * 0.8f;
    const float x_off = std::round(-(1.0f - g_s.shown) * panel_w);
    const float small_h = font(FONT_SMALL)->FontSize * io.FontGlobalScale;
    /* the prompts' room left of the frame rate (kept for "000 fps" at least, so a changing rate moves nothing), their lines (one, or
     * two when the content's whole list is longer: prompt_lines), and above them the help band: as many lines (at most four) as the
     * last frame's help had, none without help */
    const float prompt_room = content_w - footer_fps_width(small_h) - 16.0f * s;
    const int n_prompt_lines = prompt_lines(font(FONT_SMALL), font(FONT_HEADING), small_h, prompt_room);
    const float footer_h = small_h + 24.0f * s + (n_prompt_lines > 1 ? prompt_pitch(small_h) : 0.0f) +
                           (g_s.help_lines > 0 ? small_h * (float)g_s.help_lines + 12.0f * s : 0.0f);
    const float search_y = 18.0f * s;
    const float title_y = search_y + 40.0f * s + 20.0f * s;
    const float title_h = font(FONT_TITLE)->FontSize * io.FontGlobalScale;
    const float top = title_y + title_h + 16.0f * s;

    g_s.right_edge = x_off + panel_w;
    if (searching() && (g_s.last_query != g_s.query || g_s.indexed_ns == 0) && now_ns() - g_s.indexed_ns > 1000000000ull) {
        index_all(content_w);
    }
    g_s.last_query = g_s.query;

    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                             ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoScrollbar;
    if (!open) {
        flags |= ImGuiWindowFlags_NoInputs; /* sliding out */
    }
    ImGui::SetNextWindowPos(ImVec2(x_off, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(panel_w, H));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, pal().ground);
    ImGui::Begin("##settings_menu", nullptr, flags);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(3);
    g_s.top = ImGui::GetCurrentWindow();
    g_panel_appearing = ImGui::IsWindowAppearing();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 origin = ImGui::GetWindowPos();

    /* the sidebar */
    {
        const float sp = 10.0f * s;

        ImGui::SetCursorPos(ImVec2(0.0f, 0.0f));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, pal().sidebar);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(sp, 14.0f * s));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 2.0f * s));
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.0f);
        ImGui::BeginChild("##sidebar", ImVec2(side_w, H), ImGuiChildFlags_AlwaysUseWindowPadding,
                          ImGuiWindowFlags_NoScrollbar); /* scrolls (wheel, navigation) when the categories do not fit: a large menu size in a low window */
        ImGui::PopStyleVar(3);
        ImGui::PopStyleColor();
        g_s.side = ImGui::GetCurrentWindow();
        const float row_w = side_w - 2.0f * sp;

        for (int tab : visible_tabs()) {
            if (tab == TAB_HELP) {
                const float foot = H - 14.0f * s - 44.0f * s;

                if (ImGui::GetCursorPosY() < foot) {
                    ImGui::SetCursorPosY(foot); /* Help pinned at the foot */
                }
            }
            side_row(tab, row_w, compact);
        }
        ImGui::EndChild();
    }

    /* the category's content (submitted before the search field: the navigation's first item is the content's) */
    const float cx = side_w + pad;
    {
        ImGui::SetCursorPos(ImVec2(cx, top));
        if (g_s.enter_content) {
            g_s.enter_content = false;
            ImGuiID last = searching() ? 0 : g_s.content_nav[shared().tab];

            if (last != 0 && g_s.content_nav_win[shared().tab] != nullptr) {
                ImGui::FocusWindow(g_s.content_nav_win[shared().tab]);
                ImGui::SetFocusID(last, g_s.content_nav_win[shared().tab]);
                g_s.verify_alive = 2;
            } else {
                ImGui::FocusWindow(g_s.top);
                ImGui::NavInitWindow(g_s.top, true);
            }
            ImGui::SetNavCursorVisible(true);
        }
        if (shared().focus_first) {
            shared().focus_first = false; /* take_open_focus: the tab named no main item */
            ImGui::FocusWindow(g_s.top);
            ImGui::NavInitWindow(g_s.top, true);
            ImGui::SetNavCursorVisible(true);
            printf("[menu] the %s tab opened by itself: the navigation is on its first item\n", kTabNames[shared().tab]);
        }
        char id[48];

        snprintf(id, sizeof(id), "##content_%s", searching() ? "search" : kTabIds[shared().tab]);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        ImGui::BeginChild(id, ImVec2(content_w + gutter, H - top - footer_h), ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_None);
        ImGui::PopStyleVar();
        if (shared().request_scroll >= 0.0f) {
            ImGui::SetScrollY(shared().request_scroll); /* --menu-script scroll=<pixels> */
            shared().request_scroll = -1.0f;
        }
        help_collect_begin(); /* every row's help, scrolled into view or not: the help band's height (the footer) */
        if (searching()) {
            draw_results(content_w);
        } else {
            const int tab = shared().tab;

            begin_tab_content(tab, content_w);
            draw_tab_body(tab);
            end_tab_content();
            if (g_s.jump.frames > 0) {
                g_s.jump.frames--;
            }
            if (shared().request_focus == tab && !g_panel_appearing && shared().request_tab < 0 &&
                ImGui::GetFrameCount() > shared().request_focus_frame) {
                shared().request_focus = -1; /* no take_open_focus item this frame */
                shared().focus_first = true;
            } else if (shared().request_focus >= 0 && shared().request_focus != tab && shared().request_tab < 0) {
                shared().request_focus = -1; /* the player went to another tab first */
            }
        }
        help_collect_end();
        ImGui::Dummy(ImVec2(0.0f, 16.0f * s));
        ImGui::EndChild();
    }

    /* search and title */
    search_field(ImVec2(origin.x + cx, origin.y + search_y), content_w);
    {
        const char* title = searching() ? "Search" : kTabNames[shared().tab];
        ImFont* f = font(FONT_TITLE);

        dl->AddText(f, f->FontSize * io.FontGlobalScale, ImVec2(origin.x + cx, origin.y + title_y), u32(pal().text), title);
    }

    /* the footer: the help line, then the prompts for the device in use and the frame rate */
    {
        ImFont* f = font(FONT_SMALL);
        ImFont* fb = font(FONT_HEADING);
        const float fs = f->FontSize * io.FontGlobalScale;
        const float y0 = origin.y + H - footer_h;
        const float py = origin.y + H - 12.0f * s - fs;
        const char* help = help_frame_text();
        char right[32];
        PortMenuFrameStats st;

        dl->AddLine(ImVec2(origin.x + cx, y0), ImVec2(origin.x + cx + content_w, y0), u32(pal().line), std::max(1.0f, std::round(s)));
        std::string fit = help;
        const int shown_lines = help_fit(f, fs, content_w, fit);

        help = fit.c_str();
        /* next frame's band: the longest help of the view (every row this frame, also those scrolled away), so the band keeps its
         * height while the focus moves and while the content scrolls; at least the help shown now, so nothing overlaps */
        if (g_s.help_cache_w != content_w || g_s.help_cache_fs != fs) {
            g_s.help_cache.clear();
            g_s.help_cache_w = content_w;
            g_s.help_cache_fs = fs;
        }
        int band = shown_lines;

        for (const std::string& t : help_collected()) {
            auto it = g_s.help_cache.find(t);

            if (it == g_s.help_cache.end()) {
                std::string c = clean_text(t.c_str());

                it = g_s.help_cache.emplace(t, help_fit(f, fs, content_w, c)).first;
            }
            band = std::max(band, it->second);
        }
        if (g_s.help_cache.size() > 4096) {
            g_s.help_cache.clear(); /* texts with numbers in them (paths, counts) never repeat: keep the cache small */
        }
        g_s.help_lines = band;
        if (help[0] != '\0') {
            const ImVec2 h0(origin.x + cx, y0 + 10.0f * s);

            dl->PushClipRect(h0, ImVec2(h0.x + content_w, h0.y + fs * 4.0f + 2.0f * s), true); /* four lines at most */
            dl->AddText(f, fs, h0, u32(pal().text2), help, nullptr, content_w);
            dl->PopClipRect();
        }
        port_menu_frame_stats(&st);
        snprintf(right, sizeof(right), "%.0f fps", st.fps);
        const ImVec2 rs = fb->CalcTextSizeA(fs, 1e30f, 0.0f, right);

        dl->AddText(fb, fs, ImVec2(origin.x + cx + content_w - rs.x, py), u32(pal().text), right);
        draw_prompts(dl, f, fb, fs, ImVec2(origin.x + cx, py), std::min(prompt_room, content_w - rs.x - 16.0f * s), content_w,
                     n_prompt_lines);
    }
    ImGui::End();

    if (shared().request_tab >= 0) {
        shared().request_tab = -1;
    }
    (void)g;
    frame_sounds();
    note_zone();
}

} // namespace menu
