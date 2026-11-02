/*
 * The versus backdrop (port_versus.h): while a versus session runs and no battle is on the screen, an opaque layer covers the whole
 * window, so the debug-menu root the rounds start from is never seen. It is ImGui's background list: the settings menu and its
 * windows still draw over it. The lobby and the result screens (OV4, OV6) will draw their panels on it.
 */
#include <cstdio>

#include <imgui.h>

#include "port_versus.h"

extern "C" void port_vs_draw_backdrop(void)
{
    if (!port_vs_backdrop_visible() || ImGui::GetCurrentContext() == nullptr) {
        return;
    }
    char title[96];
    char detail[96];
    ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    ImFont* font = ImGui::GetFont();
    const float h = io.DisplaySize.y;
    const float big = h * 0.06f;
    const float small = h * 0.035f;

    port_vs_backdrop_text(title, (int)sizeof(title), detail, (int)sizeof(detail));
    dl->AddRectFilled(ImVec2(0.0f, 0.0f), io.DisplaySize, IM_COL32(12, 12, 16, 255));
    ImVec2 ts = font->CalcTextSizeA(big, 1.0e30f, 0.0f, title);
    dl->AddText(font, big, ImVec2((io.DisplaySize.x - ts.x) * 0.5f, h * 0.42f - ts.y), IM_COL32(235, 235, 235, 255), title);
    ImVec2 ds = font->CalcTextSizeA(small, 1.0e30f, 0.0f, detail);
    dl->AddText(font, small, ImVec2((io.DisplaySize.x - ds.x) * 0.5f, h * 0.42f + small * 0.6f), IM_COL32(170, 170, 180, 255), detail);
}
