/*
 * The versus backdrop (port_versus.h): while a versus session runs and no battle is on the screen, an opaque layer covers the whole
 * window, so the debug-menu root the rounds start from is never seen. It is ImGui's background list: the settings menu and its
 * windows still draw over it. The lobby and the result screens (OV4, OV6) will draw their panels on it. Its look is the settings
 * menu's (docs/settings-menu.md "Overlays"): the sidebar's black, a title and a line of secondary text.
 */
#include <algorithm>
#include <cstdio>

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
    const float W = io.DisplaySize.x, h = io.DisplaySize.y;
    const float width = std::min(W * 0.9f, 640.0f * ui_scale());
    const float cx = W * 0.5f;

    port_vs_backdrop_text(title, (int)sizeof(title), detail, (int)sizeof(detail));
    dl->AddRectFilled(ImVec2(0.0f, 0.0f), io.DisplaySize, u32(pl.sidebar));
    const float th = draw_text_wrapped(nullptr, FONT_TITLE, cx, 0.0f, width, 0.5f, 0, title);
    draw_text_wrapped(dl, FONT_TITLE, cx, h * 0.42f - th, width, 0.5f, u32(pl.text), title);
    draw_text_wrapped(dl, FONT_BODY, cx, h * 0.42f + 6.0f * ui_scale(), width, 0.5f, u32(pl.text2), detail);
}
