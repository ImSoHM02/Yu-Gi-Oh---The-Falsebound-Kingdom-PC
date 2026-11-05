/*
 * The versus win screen (lane OV6, port_vs_view.h; docs/versus-online.md "The view"): a Player 1 / Player 2 panel after each round,
 * drawn on ImGui's background list right after the versus backdrop, so the settings menu and the other versus overlays still draw
 * over it. It reads the view and the input only: a skip hides it on this PC and changes nothing the game sees (it is taken only at
 * the root, where the versus core keeps the pads blocked). Its look is the settings menu's (docs/settings-menu.md "Overlays").
 */
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_joystick.h>
#include <aurora/aurora.h>
#include <imgui.h>
#include <imgui_internal.h>

#include "port_menu.h"
#include "port_menu_internal.hpp"
#include "port_screenshot.h"
#include "port_vs_view.h"

namespace {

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

/* `text` in `role` on one line from x (align 0) or to x (align 1), cut with an ellipsis past `width` */
void text_cut(ImDrawList* dl, menu::FontRole role, float x, float y, float width, float align, ImU32 col, const char* text)
{
    const float w = std::min(menu::text_size(role, text).x, width);
    const float x0 = std::round(x - w * align);

    ImGui::PushFont(menu::font(role));
    ImGui::PushStyleColor(ImGuiCol_Text, col);
    ImGui::RenderTextEllipsis(dl, ImVec2(x0, std::round(y)), ImVec2(x0 + width, y + menu::font_px(role)), x0 + width, x0 + width, text,
                              nullptr, nullptr);
    ImGui::PopStyleColor();
    ImGui::PopFont();
}

/* Test hook (PORT_VS_WIN_PAD_SHOT=<folder>): on the first win screen that allows a skip, a virtual gamepad presses Left on the D-pad
 * (no skip key), so the prompt follows the gamepad, then a screenshot win_pad_prompt.png is taken. */
void win_pad_shot_step(int my_side)
{
    static int step = -1;
    static SDL_Joystick* pad;
    static int wait;
    const char* dir = getenv("PORT_VS_WIN_PAD_SHOT");

    if (dir == nullptr || dir[0] == '\0' || step >= 4) {
        return;
    }
    if (wait > 0) {
        wait--;
        return;
    }
    switch (++step) {
    case 0: {
        SDL_VirtualJoystickDesc desc;
        SDL_INIT_INTERFACE(&desc);
        desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
        desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
        desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
        desc.name = "Test gamepad";
        aurora_set_background_input(true); /* a test window without the focus still gets the gamepad */
        const SDL_JoystickID id = SDL_AttachVirtualJoystick(&desc);
        pad = id != 0 ? SDL_OpenJoystick(id) : nullptr;
        printf("[vsview] win screen test gamepad %s\n", pad != nullptr ? "attached" : "could not be attached");
        wait = 15; /* ImGui's backend opens it on the added event */
        break;
    }
    case 1:
        if (pad != nullptr) {
            SDL_SetJoystickVirtualButton(pad, SDL_GAMEPAD_BUTTON_DPAD_LEFT, true);
        }
        wait = 3;
        break;
    case 2:
        if (pad != nullptr) {
            SDL_SetJoystickVirtualButton(pad, SDL_GAMEPAD_BUTTON_DPAD_LEFT, false);
        }
        wait = 3;
        break;
    default: {
        char path[600];
        std::snprintf(path, sizeof(path), "%s/win_pad_prompt_%s.png", dir, my_side == 1 ? "guest" : "host");
        printf("[vsview] win screen screenshot %s: %s\n", path, port_screenshot_png(path) ? "ok" : "failed");
        step = 4;
        break;
    }
    }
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
    using namespace menu;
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
    const Palette& pl = pal();
    const float W = io.DisplaySize.x, H = io.DisplaySize.y;
    const float s = ui_scale();
    /* the panel's ground with one card for the two players, as wide as the menu's panel (620 px at its size, at most 92% of the window) */
    const float game_x0 = shell_right_edge(); /* centred on the game's part of the window (right of the menu's panel when it is open) */
    const float pw = std::round(std::min(620.0f * s, (W - game_x0) * 0.92f));
    const float pad_x = std::round(22.0f * s), pad_top = std::round(18.0f * s), pad_bottom = std::round(18.0f * s);
    const float inner = pw - pad_x * 2.0f;
    const float x0 = std::round((game_x0 + W - pw) * 0.5f);
    const float cx = x0 + pw * 0.5f;
    /* over the battle the game's own result windows are under it, dimmed as a modal dims them; at the root the backdrop is opaque */
    const float a = v.in_battle ? kOverlayAlpha : 1.0f;

    /* the round in the headline, no line above it (port_vs_view_win_lines' "Round 2: Alice wins" is the log's and the self test's) */
    char headline[160];
    if (v.result.winner == 2) {
        std::snprintf(headline, sizeof(headline), "Round %d is a draw%s", v.round, v.result.counted ? " (it counts for nobody)" : ", played again");
    } else {
        std::snprintf(headline, sizeof(headline), "%s wins round %d", v.name[v.result.winner], v.round);
    }
    (void)title;
    const std::string series_text = score_text(series); /* "Alice 1–0 Bob, best of 3" */
    /* no side colours: the battle's own HP plates are the same for both sides, so a green and a red here matched nothing of the game */
    const ImU32 head_col = u32(pl.text);

    /* the heights first, then the surface and the text on it */
    const float card_pad_x = std::round(14.0f * s), card_pad_y = std::round(12.0f * s);
    const float h_small = font_px(FONT_SMALL), h_strong = font_px(FONT_STRONG), h_figure = font_px(FONT_FIGURE);
    const float h_heading = font_px(FONT_HEADING);
    const float head_h = draw_text_wrapped(nullptr, FONT_TITLE, cx, 0.0f, inner, 0.5f, 0, headline);
    const float how_h = draw_text_wrapped(nullptr, FONT_BODY, cx, 0.0f, inner, 0.5f, 0, how);
    const float series_h = draw_text_wrapped(nullptr, FONT_BODY, cx, 0.0f, inner, 0.5f, 0, series_text.c_str());
    const float card_h = std::round(card_pad_y + h_small + 2.0f * s + h_strong + 4.0f * s + h_figure + h_small + card_pad_y);
    /* the last row: the time left, and at its right end the skip's prompt once a skip is allowed. The row is the prompt's height with
     * the track in its middle, 16 px under the series line, so no band is kept empty for a prompt that is not there yet. */
    const float prompt_h = std::round(h_heading + 4.0f * s);
    const float track_h = std::max(2.0f, std::round(4.0f * s));
    const float row_gap = std::round(16.0f * s - (prompt_h - track_h) * 0.5f);
    const float ph = std::round(pad_top + head_h + 4.0f * s + how_h + 16.0f * s + card_h + 14.0f * s + series_h + row_gap + prompt_h +
                                pad_bottom);
    const float y0 = std::round((H - ph) * 0.5f);

    if (v.in_battle) {
        dl->AddRectFilled(ImVec2(0, 0), io.DisplaySize, u32(ImVec4(0.0f, 0.0f, 0.0f, kScrimAlpha)));
    }
    dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + pw, y0 + ph), u32a(pl.ground, a), std::round(10.0f * s));

    float y = y0 + pad_top;
    y += draw_text_wrapped(dl, FONT_TITLE, cx, y, inner, 0.5f, head_col, headline) + 4.0f * s;
    y += draw_text_wrapped(dl, FONT_BODY, cx, y, inner, 0.5f, u32(pl.text2), how) + 16.0f * s;

    /* the two players in one card: player 1 left, player 2 right (the battle's sides 0 and 1) */
    const float c0 = x0 + pad_x, c1 = x0 + pw - pad_x;
    y = std::round(y);
    dl->AddRectFilled(ImVec2(c0, y), ImVec2(c1, y + card_h), u32a(pl.card, a), std::round(10.0f * s));
    const float col_x[2] = { c0 + card_pad_x, c1 - card_pad_x };
    const float align[2] = { 0.0f, 1.0f };
    const float col_w = std::round((c1 - c0 - card_pad_x * 2.0f) * 0.42f);
    const float figure_y = y + card_pad_y + h_small + 2.0f * s + h_strong + 4.0f * s;
    for (int p = 0; p < 2; p++) {
        char text[64];
        float yy = y + card_pad_y;

        std::snprintf(text, sizeof(text), "Player %d%s", p + 1, v.my_side == p ? " (you)" : "");
        text_cut(dl, FONT_SMALL, col_x[p], yy, col_w, align[p], u32(pl.text2), text);
        yy += h_small + 2.0f * s;
        text_cut(dl, FONT_STRONG, col_x[p], yy, col_w, align[p], u32(pl.text), v.name[p]);
        std::snprintf(text, sizeof(text), "%u", (unsigned)v.result.score[p]);
        const ImU32 score_col = u32(v.result.winner == 2 || v.result.winner == p ? pl.text : pl.text2);
        draw_text(dl, FONT_FIGURE, ImVec2(col_x[p] - text_size(FONT_FIGURE, text).x * align[p], figure_y), score_col, text);
        std::snprintf(text, sizeof(text), "%s%d of 3 standing", v.result.fled[p] ? "Fled, " : "", (int)v.result.standing[p]);
        text_cut(dl, FONT_SMALL, col_x[p], figure_y + h_figure, col_w, align[p], u32(pl.text2), text);
    }
    draw_text_wrapped(dl, FONT_SMALL, cx, figure_y + (h_figure - h_small) * 0.5f, inner, 0.5f, u32(pl.text2), "Score");
    y += card_h + 14.0f * s;
    y += draw_text_wrapped(dl, FONT_BODY, cx, y, inner, 0.5f, u32(pl.text), series_text.c_str()) + row_gap;

    float track_w = inner;
    if (v.can_skip) {
        const char* glyph = input_is_pad() ? "A" : "Enter";
        const float w = draw_prompt(nullptr, 0.0f, 0.0f, glyph, "Continue");
        draw_prompt(dl, std::round(x0 + pw - pad_x - w), std::round(y + prompt_h * 0.5f), glyph, "Continue");
        track_w = inner - w - std::round(14.0f * s);
    }
    draw_progress(dl, ImVec2(x0 + pad_x, std::round(y + (prompt_h - track_h) * 0.5f)), track_w,
                  1.0f - v.elapsed / (v.total > 0.0f ? v.total : 1.0f), a);
    if (v.can_skip) {
        win_pad_shot_step(v.my_side);
    }
}
