/*
 * The free camera's hint (lane VSCAM, port_vs_cam.h): one quiet line over the battle, in the menu theme's colours and small font.
 * Shown for a few seconds in the first versus battle of a run (after the intro's banner), and in a replay's playback while the
 * view stays moved ("tap Z to reset"). Draw only.
 */
#include <cstdio>
#include <cstring>

#include <imgui.h>

#include "port_input.h"
#include "port_menu.h"
#include "port_menu_internal.hpp"
#include "port_vs_cam.h"

namespace {

enum { SLOT_Z = 4, SLOT_L = 5, SLOT_R = 6, SLOT_C_UP = 16 };

/* from 5 s into the first battle (the guest's "Your side is at the bottom" banner shows for the first 5) for 7 s */
constexpr int kHintFrom = 150;
constexpr int kHintTo = 360;

bool using_pad()
{
    const char* n = port_input_controller_name();

    return n != nullptr && n[0] != '\0';
}

void hint_text(bool reset_only, char* out, size_t size)
{
    if (using_pad()) {
        if (reset_only) {
            snprintf(out, size, "Free camera: tap Z to go back to the game's view");
        } else {
            snprintf(out, size, "Free camera: hold Z and move the C-stick to look around, L and R to zoom");
        }
        return;
    }
    char z[32], l[32], r[32], c[4][32];

    port_input_key_label(SLOT_Z, z, sizeof(z));
    port_input_key_label(SLOT_L, l, sizeof(l));
    port_input_key_label(SLOT_R, r, sizeof(r));
    for (int i = 0; i < 4; i++) {
        port_input_key_label(SLOT_C_UP + i, c[i], sizeof(c[i]));
    }
    if (reset_only) {
        snprintf(out, size, "Free camera: tap %s to go back to the game's view", z);
    } else {
        /* the C-stick's keys in the order left, up, down, right (J I K L by default) */
        snprintf(out, size, "Free camera: hold %s and press %s %s %s %s to look around, %s and %s to zoom", z, c[2], c[0], c[1], c[3], l,
                 r);
    }
}

} // namespace

extern "C" void port_vs_cam_draw_hint(void)
{
    static int shown_battles; /* battles whose start showed the hint (once per run) */
    static int last_ticks;
    PortVsCamState st;
    char text[200];
    bool reset_only;

    port_vs_cam_state(&st);
    if (!st.enabled || port_menu_is_open()) {
        if (st.battle_ticks == 0 && last_ticks != 0) {
            last_ticks = 0;
        }
        return;
    }
    if (st.battle_ticks < last_ticks) {
        last_ticks = 0;
    }
    if (last_ticks < kHintTo && st.battle_ticks >= kHintTo) {
        shown_battles++;
    }
    last_ticks = st.battle_ticks;
    reset_only = st.stays && st.moved && !st.held;
    if (!reset_only && !(shown_battles == 0 && st.battle_ticks >= kHintFrom && st.battle_ticks < kHintTo && !st.moved)) {
        return;
    }
    hint_text(reset_only, text, sizeof(text));

    ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    ImFont* f = menu::font(menu::FONT_SMALL);
    const menu::Palette& p = menu::pal();
    float scale = menu::ui_scale();

    if (f == nullptr) {
        f = ImGui::GetFont();
    }
    ImGui::PushFont(f);
    float size = ImGui::GetFontSize();
    ImVec2 ts = ImGui::CalcTextSize(text);
    ImGui::PopFont();
    float pad_x = 12.0f * scale, pad_y = 4.0f * scale;
    float x = (io.DisplaySize.x - ts.x) * 0.5f;
    /* under the bottom plates, the one strip of the battle screen nothing of the game uses */
    float y = io.DisplaySize.y - ts.y - pad_y - 4.0f * scale;

    /* a surface over the game: a card at kOverlayAlpha with the overlays' 10 px corners (docs/settings-menu.md "Overlays") */
    dl->AddRectFilled(ImVec2(x - pad_x, y - pad_y), ImVec2(x + ts.x + pad_x, y + ts.y + pad_y),
                      menu::u32a(p.card, menu::kOverlayAlpha), 10.0f * scale);
    dl->AddText(f, size, ImVec2(x, y), menu::u32(p.text2), text);
}
