/*
 * The replays' part of the Versus tab (port_menu_replay.hpp). Everything comes from port_vs_replay.h; every button is one of its calls.
 */
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include <SDL3/SDL_timer.h>
#include <imgui.h>
#include <imgui_internal.h>

#include "port_menu_internal.hpp"
#include "port_menu_replay.hpp"
#include "port_screenshot.h"
#include "port_settings.h"
#include "port_vs_replay.h"

namespace menu {

namespace {

std::vector<PortVsrEntry> g_list;
Uint64 g_list_at = 0;      /* SDL_GetTicks of the last scan */
bool g_list_dirty = true;
char g_confirm[600];       /* the replay whose Delete waits for Yes */
char g_save_error[300];

void rescan()
{
    g_list.resize(200);
    int n = port_vs_replay_list(g_list.data(), (int)g_list.size());
    g_list.resize((size_t)n);
    g_list_at = SDL_GetTicks();
    g_list_dirty = false;
}

} // namespace

void draw_replay_list()
{
    ImGui::Spacing();
    section("Replays");
    if (g_list_dirty || SDL_GetTicks() - g_list_at > 5000) {
        rescan();
    }
    paragraph("Every online match is recorded. The last %d are kept; a saved replay is never deleted by itself.",
                       port_settings_get_int("versus.replays_kept"));
    setting_int("versus.replays_kept", "Replays kept");
    if (g_list.empty()) {
        paragraph("No replays yet. They are kept in %s", display_path(port_vs_replay_dir()).c_str());
        return;
    }
    {
        /* one row per replay, as the Mods list draws its mods: the players and the buttons on the first line, the date, the result
         * and the tags on a second line of small secondary text, a divider between rows; the whole line is the row's help */
        const float s = ui_scale();
        const float fh = ImGui::GetFrameHeight();
        const float w = ImGui::GetContentRegionAvail().x;
        const float gap = std::round(6.0f * s);
        const float fs = font_px(FONT_SMALL);
        ImGuiWindow* win = ImGui::GetCurrentWindow();

        for (size_t i = 0; i < g_list.size(); i++) {
            const PortVsrEntry& e = g_list[i];
            const bool confirm = strcmp(g_confirm, e.path) == 0;
            const char* b1 = confirm ? "Yes, delete" : "Watch";
            const char* b2 = confirm ? "No" : "Delete";
            const ImGuiStyle& st = ImGui::GetStyle();
            const float w1 = ImGui::CalcTextSize(b1).x + st.FramePadding.x * 2.0f;
            const float w2 = ImGui::CalcTextSize(b2).x + st.FramePadding.x * 2.0f;
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const float top = std::round(p.y + 8.0f * s);
            char title[160], meta[300];

            ImGui::PushID((int)i);
            if (i > 0) {
                win->DrawList->AddLine(p, ImVec2(p.x + w, p.y), u32(pal().line), std::max(1.0f, std::round(s)));
            }
            if (e.damaged) {
                snprintf(title, sizeof(title), "%s", e.file);
            } else {
                snprintf(title, sizeof(title), "%s vs %s", e.names[0], e.names[1]);
            }
            /* the separator stays with the item before it (no-break spaces), so a wrapped line never starts with a dot */
#define SEP "\xC2\xA0\xC2\xA0\xC2\xB7  "
            const std::string result = score_text(e.result); /* "Bob wins 2–0" */
            snprintf(meta, sizeof(meta), "%s" SEP "%s%s%s", e.date, result.c_str(), e.saved ? SEP "Saved" : "",
                     !e.damaged && !e.same_build ? SEP "Other build" : "");
#undef SEP
            /* the second line wraps (the row grows, as the settings' rows do) instead of cutting a word */
            const float meta_h = draw_text_wrapped(nullptr, FONT_SMALL, p.x, 0.0f, w, 0.0f, 0, meta);
            const float row_h = std::round(8.0f * s + fh + 2.0f * s + std::max(fs, meta_h) + 8.0f * s);
            {
                const float right = p.x + w - w1 - gap - w2 - std::round(12.0f * s);
                const ImVec2 t0(p.x, top + (fh - ImGui::GetFontSize()) * 0.5f);
                const ImVec2 t1(p.x, top + fh + 2.0f * s);

                ImGui::RenderTextEllipsis(win->DrawList, t0, ImVec2(right, t0.y + ImGui::GetFontSize()), right, right, title, nullptr, nullptr);
                draw_text_wrapped(win->DrawList, FONT_SMALL, t1.x, t1.y, w, 0.0f, u32(pal().text2), meta);
            }
            char help[600];
            snprintf(help, sizeof(help), "%s, %s. %s.%s%s", title, e.date, e.result, e.saved ? " Saved: never deleted by itself." : "",
                     !e.damaged && !e.same_build ? " Recorded with another build of the game: it plays back only on that build." : "");
            const bool row_hovered = ImGui::IsMouseHoveringRect(p, ImVec2(p.x + w, p.y + row_h));

            ImGui::SetCursorScreenPos(ImVec2(p.x + w - w1 - gap - w2, top));
            if (confirm) {
                if (ImGui::Button(b1)) {
                    port_vs_replay_delete(e.path);
                    g_confirm[0] = '\0';
                    g_list_dirty = true;
                }
                help_line_for_row(help, row_hovered);
                ImGui::SameLine(0.0f, gap);
                if (ImGui::Button(b2)) {
                    g_confirm[0] = '\0';
                }
                help_line_for_row(help, row_hovered);
            } else {
                ImGui::BeginDisabled(e.damaged != 0);
                if (ImGui::Button(b1)) {
                    port_vs_replay_watch(e.path);
                }
                help_line_for_row(help, row_hovered);
                ImGui::EndDisabled();
                ImGui::SameLine(0.0f, gap);
                if (ImGui::Button(b2)) {
                    snprintf(g_confirm, sizeof(g_confirm), "%s", e.path);
                }
                help_line_for_row(help, row_hovered);
            }
            ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + row_h));
            ImGui::Dummy(ImVec2(w, 0.0f));
            ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + row_h));
            ImGui::PopID();
        }
        ImGui::Dummy(ImVec2(0.0f, 2.0f * s));
    }
    paragraph("Kept in %s", display_path(port_vs_replay_dir()).c_str());
    paragraph("Watch restarts the game for the playback.");
    {
        /* test hook: PORT_REPLAY_LIST_SHOT=<png> takes an in-app screenshot of the list once it has been up for a moment */
        static int frames;
        static bool done;
        const char* shot = getenv("PORT_REPLAY_LIST_SHOT");

        if (shot != nullptr && shot[0] != '\0' && !done && ++frames == 90) {
            done = true;
            printf("[replay] list screenshot %s: %s\n", shot, port_screenshot_png(shot) ? "taken" : "failed");
        }
    }
}

void draw_replay_save(bool closed)
{
    PortVsrView v;

    port_vs_replay_view(&v);
    if (v.phase != PORT_VSR_RECORDING && v.phase != PORT_VSR_RECORDED) {
        return;
    }
    if (closed || v.saved) {
        ImGui::Spacing();
    }
    if (v.saved) {
        ImGui::TextColored(menu::strong_colour(), "Replay saved:");
        ImGui::TextWrapped("%s", v.path);
    } else {
        if (!closed) {
            menu::flow("Save replay"); /* beside the screen's buttons when it fits, else on the next line */
        }
        if (ImGui::Button("Save replay")) {
            if (port_vs_replay_save(g_save_error, (int)sizeof(g_save_error))) {
                g_save_error[0] = '\0';
                g_list_dirty = true;
            }
        }
        tooltip("Keeps this match's replay out of the rotation (it is moved to replays/saved/).");
        if (closed || g_save_error[0] != '\0') {
            ImGui::TextDisabled("Replay: %s", v.path);
        }
    }
    if (g_save_error[0] != '\0') {
        ImGui::TextColored(menu::note_colour(), "%s", g_save_error);
    }
    if (v.report[0] != '\0') {
        ImGui::TextColored(menu::note_colour(), "Desync report:");
        ImGui::TextWrapped("%s", v.report);
    }
}

bool draw_replay_playback()
{
    PortVsrView v;

    if (!port_vs_replay_playing()) {
        return false;
    }
    port_vs_replay_view(&v);
    section("Replay");
    if (v.names[0][0] != '\0') {
        ImGui::Text("%s vs %s, %s", v.names[0], v.names[1], v.date);
    }
    ImGui::TextDisabled("%s", v.path);
    ImGui::Spacing();
    switch (v.phase) {
    case PORT_VSR_CHECKING: ImGui::TextUnformatted("Checking that this is the same game as the recording\xE2\x80\xA6"); break;
    case PORT_VSR_WAITING: ImGui::TextUnformatted("Starting\xE2\x80\xA6"); break;
    case PORT_VSR_PLAYING:
        ImGui::Text("Round %d. Tick %u of %u; %d hash checks equal.", v.round, (unsigned)v.tick, (unsigned)v.ticks, v.hash_checks);
        ImGui::TextDisabled("Close this menu to watch. Hold the fast-forward key (%s) to speed it up.", port_settings_get_string("ff.key"));
        break;
    case PORT_VSR_DONE:
        if (v.ok) {
            ImGui::TextColored(menu::strong_colour(), "%s", v.text);
        } else {
            ImGui::TextColored(menu::note_colour(), "%s", v.text);
        }
        break;
    case PORT_VSR_REFUSED:
        ImGui::TextColored(menu::note_colour(), "This replay cannot be played here.");
        ImGui::TextWrapped("%s", v.text);
        break;
    default: break;
    }
    ImGui::Spacing();
    if (v.phase == PORT_VSR_DONE || v.phase == PORT_VSR_PLAYING) {
        if (ImGui::Button("Watch again")) {
            port_vs_replay_watch(v.path);
        }
        ImGui::SameLine();
    }
    if (ImGui::Button("Back to the game")) {
        port_vs_replay_back_to_game();
    }
    return true;
}

void draw_replay_overlay()
{
    PortVsrView v;

    if (!port_vs_replay_playing() || dev_hide_menu_for_shot()) {
        return;
    }
    port_vs_replay_view(&v);
    if (v.phase != PORT_VSR_PLAYING) {
        return;
    }
    /* the menu's design over the game (docs/settings-menu.md "Overlays"): a card at the overlay alpha in the top left corner, "Replay"
     * in the strong weight, the rest in secondary text */
    char text[200];
    snprintf(text, sizeof(text), "%s vs %s, round %d, in step, checked %d time%s", v.names[0], v.names[1], v.round, v.hash_checks,
             v.hash_checks == 1 ? "" : "s");
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const float s = ui_scale();
    const char* label = "Replay";
    const float lw = text_size(FONT_STRONG, label).x, gap = std::round(8.0f * s);
    const ImVec2 t = text_size(FONT_BODY, text);
    const float pad_x = std::round(14.0f * s), pad_y = std::round(8.0f * s);
    const ImVec2 p0(std::round(shell_right_edge() + 12.0f * s), overlay_corner_y()); /* beside the menu's panel when it is open */
    const ImVec2 p1(std::round(p0.x + pad_x + lw + gap + t.x + pad_x), std::round(p0.y + pad_y + t.y + pad_y));

    dl->AddRectFilled(p0, p1, u32a(pal().card, kOverlayAlpha), std::round(10.0f * s));
    draw_text(dl, FONT_STRONG, ImVec2(p0.x + pad_x, p0.y + pad_y), u32(pal().text), label);
    draw_text(dl, FONT_BODY, ImVec2(p0.x + pad_x + lw + gap, p0.y + pad_y), u32(pal().text2), text);
    overlay_corner_y() = p1.y + std::round(8.0f * s); /* the fast-forward indicator goes under it */
}

} // namespace menu
