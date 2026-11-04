/*
 * The versus backdrop (port_versus.h): while a versus session runs and no battle is on the screen, an opaque layer covers the whole
 * window, so the debug-menu root the rounds start from is never seen. It is ImGui's background list: the settings menu and its
 * windows still draw over it. The lobby and the result screens (OV4, OV6) will draw their panels on it. Its look is the settings
 * menu's (docs/settings-menu.md "Overlays"): the sidebar's black, a title and a line of secondary text, centred on the part of the
 * window right of the menu's panel (the lobby's screens open the panel over it).
 */
#include <algorithm>
#include <cstdio>
#include <string>

#include <imgui.h>

#include "port_menu_internal.hpp"
#include "port_versus.h"

extern "C" void port_vs_draw_backdrop(void)
{
    if (!port_vs_backdrop_visible() || ImGui::GetCurrentContext() == nullptr) {
        return;
    }
    using namespace menu;
    char title[96];
    char detail[96];
    ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const Palette& pl = pal();
    const float s = ui_scale();
    const float left = shell_right_edge();
    const float W = io.DisplaySize.x, h = io.DisplaySize.y;
    const float width = std::min((W - left) * 0.9f, 640.0f * s);
    const float cx = (left + W) * 0.5f;

    port_vs_backdrop_text(title, (int)sizeof(title), detail, (int)sizeof(detail));
    const std::string t = score_text(title), d = score_text(detail); /* "Alice 1–0 Bob", "Getting ready…" */
    dl->AddRectFilled(ImVec2(0.0f, 0.0f), io.DisplaySize, u32(pl.sidebar));
    if (d.empty()) {
        /* after a forfeit: the verdict alone, the end screen's heading (port_vs_forfeit_verdict), no score */
        const float th = draw_text_wrapped(nullptr, FONT_TITLE, cx, 0.0f, width, 0.5f, 0, t.c_str());
        draw_text_wrapped(dl, FONT_TITLE, cx, h * 0.42f - th, width, 0.5f, u32(pl.text), t.c_str());
        return;
    }
    const float th = draw_text_wrapped(nullptr, FONT_TITLE, cx, 0.0f, width, 0.5f, 0, t.c_str());
    draw_text_wrapped(dl, FONT_TITLE, cx, h * 0.42f - th, width, 0.5f, u32(pl.text), t.c_str());
    draw_text_wrapped(dl, FONT_BODY, cx, h * 0.42f + 6.0f * s, width, 0.5f, u32(pl.text2), d.c_str());
}
