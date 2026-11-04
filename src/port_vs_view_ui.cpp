/*
 * The versus win screen (lane OV6, port_vs_view.h; docs/versus-online.md "The view"): a Player 1 / Player 2 panel after each round,
 * drawn on ImGui's background list right after the versus backdrop, so the settings menu and the other versus overlays still draw
 * over it. It reads the view and the input only: a skip hides it on this PC and changes nothing the game sees (it is taken only at
 * the root, where the versus core keeps the pads blocked).
 */
#include <cstdio>

#include <imgui.h>

#include "port_menu.h"
#include "port_menu_internal.hpp"
#include "port_vs_view.h"

namespace {

void text_at(ImDrawList* dl, float size, float x, float y, ImU32 col, const char* text, float align)
{
    ImFont* font = ImGui::GetFont();
    ImVec2 ts = font->CalcTextSizeA(size, 1.0e30f, 0.0f, text);

    dl->AddText(font, size, ImVec2(x - ts.x * align, y), col, text);
}

/* shrinks `size` until `text` fits in `width` */
float fit(float size, float width, const char* text)
{
    ImVec2 ts = ImGui::GetFont()->CalcTextSizeA(size, 1.0e30f, 0.0f, text);

    return ts.x > width && ts.x > 0.0f ? size * width / ts.x : size;
}

bool skip_pressed()
{
    ImGuiIO& io = ImGui::GetIO();

    if (port_menu_is_open()) {
        return false; /* the keys and the pad belong to the menu then */
    }
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow)) {
        return true;
    }
    static const ImGuiKey keys[] = { ImGuiKey_Enter, ImGuiKey_KeypadEnter, ImGuiKey_Space, ImGuiKey_Escape, ImGuiKey_GamepadFaceDown,
                                     ImGuiKey_GamepadFaceRight, ImGuiKey_GamepadStart };
    for (ImGuiKey k : keys) {
        if (ImGui::IsKeyPressed(k, false)) {
            return true;
        }
    }
    (void)io;
    return false;
}

} // namespace

namespace menu {

void draw_versus_view_settings()
{
    ImGui::Spacing();
    section("View");
    setting_bool("versus.bottom_side");
    tooltip("As the guest, shows your own side at the bottom of the battle screen, as the host sees theirs. Only the view changes: "
            "the battle is the same for both players.");
    setting_enum("versus.mirror");
    tooltip("As the guest, shows the battle from your own end of the arena, with left and right swapped to match. Only the view "
            "changes: the battle is the same for both players.");
    setting_bool("versus.free_camera"); /* VSCAM: port_vs_cam.c */
    tooltip("Hold Z (Tab) and move the C-stick (I J K L) to look around the battle, L and R (Q and E) to zoom. The view goes back to "
            "the game's when you let go of Z; in a replay it stays until you tap Z. Only your own screen moves.");
}

} // namespace menu

extern "C" void port_vs_view_draw(void)
{
    PortVsWinView v;

    if (ImGui::GetCurrentContext() == nullptr) {
        return;
    }
    port_vs_view_frame();
    if (!port_vs_view_win(&v)) {
        return;
    }
    if (v.can_skip && skip_pressed()) {
        port_vs_view_win_skip();
        return;
    }
    char title[160], how[200], series[200];
    port_vs_view_win_lines(&v, title, (int)sizeof(title), how, (int)sizeof(how), series, (int)sizeof(series));

    ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const float W = io.DisplaySize.x, H = io.DisplaySize.y;
    /* a 4:3 panel at any window shape: its size follows the height, capped by the width */
    float pw = H * 1.0f;
    if (pw > W * 0.92f) {
        pw = W * 0.92f;
    }
    const float ph = pw * 0.62f;
    const float x0 = (W - pw) * 0.5f, y0 = (H - ph) * 0.5f;
    const float u = ph / 20.0f; /* a layout unit */
    const float cx = W * 0.5f;
    const float in = pw * 0.07f;
    const ImU32 gold = IM_COL32(230, 200, 120, 255);
    const ImU32 grey = IM_COL32(175, 178, 190, 255);
    const ImU32 white = IM_COL32(240, 240, 240, 255);
    const ImU32 side_col[2] = { IM_COL32(130, 210, 130, 255), IM_COL32(235, 120, 120, 255) }; /* the plates' green and red */
    /* fade in over the first 0.3 s */
    const float a = v.elapsed < 0.3f ? v.elapsed / 0.3f : 1.0f;
    auto fade = [a](ImU32 c) { return (c & 0x00FFFFFFu) | ((ImU32)((float)(c >> 24) * a) << 24); };

    if (v.in_battle) {
        dl->AddRectFilled(ImVec2(0, 0), io.DisplaySize, fade(IM_COL32(0, 0, 0, 170))); /* the game's own result windows are under it */
    }
    /* opaque at the root, over the backdrop's own text */
    const ImU32 fill = v.in_battle ? IM_COL32(10, 12, 20, 238) : IM_COL32(10, 12, 20, 255);
    dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + pw, y0 + ph), fade(fill), u * 0.5f);
    dl->AddRect(ImVec2(x0, y0), ImVec2(x0 + pw, y0 + ph), fade(IM_COL32(200, 170, 90, 210)), u * 0.5f, 0, u * 0.08f);

    float y = y0 + u * 1.2f;
    char line[160];
    std::snprintf(line, sizeof(line), "ROUND %d", v.round);
    text_at(dl, u * 0.9f, cx, y, fade(gold), line, 0.5f);
    y += u * 1.3f;
    const char* head = title;
    for (const char* p = title; *p != '\0'; p++) {
        if (p[0] == ':' && p[1] == ' ') {
            head = p + 2; /* "Round 2: Alice wins": the round is above */
            break;
        }
    }
    float hs = fit(u * 2.2f, pw - in * 2.0f, head);
    text_at(dl, hs, cx, y, fade(v.result.winner == 2 ? white : side_col[v.result.winner]), head, 0.5f);
    y += hs * 1.15f;
    float ws = fit(u * 0.95f, pw - in * 2.0f, how);
    text_at(dl, ws, cx, y, fade(grey), how, 0.5f);
    y += u * 1.6f;
    dl->AddLine(ImVec2(x0 + in, y), ImVec2(x0 + pw - in, y), fade(IM_COL32(200, 170, 90, 90)), u * 0.05f);
    y += u * 0.8f;

    /* the two players: player 1 left, player 2 right (the battle's sides 0 and 1) */
    const float col_x[2] = { x0 + in, x0 + pw - in };
    const float align[2] = { 0.0f, 1.0f };
    for (int p = 0; p < 2; p++) {
        char label[48];
        std::snprintf(label, sizeof(label), "PLAYER %d%s", p + 1, v.my_side == p ? "  (you)" : "");
        text_at(dl, u * 0.75f, col_x[p], y, fade(grey), label, align[p]);
        float ns = fit(u * 1.5f, pw * 0.42f, v.name[p]);
        text_at(dl, ns, col_x[p], y + u * 1.0f, fade(side_col[p]), v.name[p], align[p]);
        std::snprintf(line, sizeof(line), "%u", (unsigned)v.result.score[p]);
        text_at(dl, u * 2.0f, col_x[p], y + u * 2.7f, fade(v.result.winner == p ? gold : white), line, align[p]);
        std::snprintf(line, sizeof(line), "%s%d of 3 standing", v.result.fled[p] ? "fled, " : "", (int)v.result.standing[p]);
        text_at(dl, u * 0.75f, col_x[p], y + u * 5.0f, fade(grey), line, align[p]);
    }
    text_at(dl, u * 0.75f, cx, y + u * 3.35f, fade(grey), "SCORE", 0.5f);
    y += u * 6.6f;
    dl->AddLine(ImVec2(x0 + in, y), ImVec2(x0 + pw - in, y), fade(IM_COL32(200, 170, 90, 90)), u * 0.05f);
    y += u * 0.7f;
    float ss = fit(u * 1.05f, pw - in * 2.0f, series);
    text_at(dl, ss, cx, y, fade(white), series, 0.5f);

    /* the time left, and the skip once it is offered */
    const float by = y0 + ph - u * 1.1f;
    float left = 1.0f - v.elapsed / (v.total > 0.0f ? v.total : 1.0f);
    if (left < 0.0f) {
        left = 0.0f;
    }
    dl->AddRectFilled(ImVec2(x0 + in, by), ImVec2(x0 + in + (pw - in * 2.0f) * left, by + u * 0.12f), fade(IM_COL32(200, 170, 90, 150)));
    if (v.can_skip) {
        text_at(dl, u * 0.7f, cx, by - u * 0.95f, fade(grey), "A, Enter or a click: continue", 0.5f);
    }
}
