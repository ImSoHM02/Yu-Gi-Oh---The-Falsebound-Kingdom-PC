/*
 * The Controls tab: rebinding of every GameCube input on the keyboard and the gamepad, the deadzones and the menu key.
 * The bindings are settings (port_input.c owns them and applies them to Aurora); this file is the UI and the capture of
 * "press the key you want". See docs/settings-menu.md, "Controls".
 *
 * The capture uses Aurora's own binding::capture_next: a layer above everything else that takes the next key, mouse button,
 * gamepad button or axis pull and reports it, so the press is not also seen by the game, by the menu's toggle or by ImGui.
 * The callback runs inside Aurora's event dispatch, so it only records the input; controls_frame() applies it.
 */
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>

#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_scancode.h>
#include <SDL3/SDL_timer.h>
#include <aurora/binding.hpp>
#include <imgui.h>

#include "port_input.h"
#include "port_menu_internal.hpp"
#include "port_mouse.h"
#include "port_settings.h"

namespace menu {

namespace {

constexpr double kCaptureTimeoutSeconds = 10.0;

struct Capture {
    bool active = false;
    int slot = -1;        /* PortInputSlot index, or kMenuKeySlot */
    bool keyboard = true; /* which cell: a key or mouse button, or a gamepad input */
    uint64_t started_ns = 0;
    bool have_input = false;
    aurora::binding::PhysicalInput input;
    bool rearm = false;
};
Capture g_cap;

void arm()
{
    g_cap.have_input = false;
    g_cap.rearm = false;
    aurora::binding::capture_next([](const aurora::binding::PhysicalInput& in) {
        g_cap.input = in;
        g_cap.have_input = true;
    });
}

/* A friendly name for what the settings keep as an SDL gamepad string. */
const char* pretty_pad(const char* s, char* buf, size_t n)
{
    static const struct {
        const char* sdl;
        const char* text;
    } names[] = {
        { "a", "A (bottom)" }, { "b", "B (right)" }, { "x", "X (left)" }, { "y", "Y (top)" }, { "back", "Back" },
        { "guide", "Guide" }, { "start", "Start" }, { "leftstick", "Left stick click" }, { "rightstick", "Right stick click" },
        { "leftshoulder", "Left bumper" }, { "rightshoulder", "Right bumper" }, { "dpup", "D-pad up" },
        { "dpdown", "D-pad down" }, { "dpleft", "D-pad left" }, { "dpright", "D-pad right" }, { "touchpad", "Touchpad" },
        { "lefttrigger+", "Left trigger" }, { "righttrigger+", "Right trigger" }, { "leftx+", "Left stick right" },
        { "leftx-", "Left stick left" }, { "lefty-", "Left stick up" }, { "lefty+", "Left stick down" },
        { "rightx+", "Right stick right" }, { "rightx-", "Right stick left" }, { "righty-", "Right stick up" },
        { "righty+", "Right stick down" },
    };

    if (s == nullptr || s[0] == '\0') {
        return "none";
    }
    for (const auto& e : names) {
        if (strcmp(e.sdl, s) == 0) {
            return e.text;
        }
    }
    snprintf(buf, n, "%s", s);
    return buf;
}

bool is_trigger_slot(const PortInputSlot* s)
{
    return strcmp(s->id, "l") == 0 || strcmp(s->id, "r") == 0;
}

/* Does the input suit the cell that waits? */
bool accepts(const aurora::binding::PhysicalInput& in)
{
    using namespace aurora::binding;

    if (g_cap.slot == kMenuKeySlot) {
        return in.control.is<PhysicalInput::Key>();
    }
    if (g_cap.slot == kFastForwardSlot) { /* the fast-forward key (a key) or button (a gamepad button) */
        return g_cap.keyboard ? in.control.is<PhysicalInput::Key>() : in.control.is<PhysicalInput::GamepadButton>();
    }
    const PortInputSlot* s = port_input_slot(g_cap.slot);

    if (g_cap.keyboard) {
        return in.control.is<PhysicalInput::Key>() || in.control.is<PhysicalInput::MouseButton>();
    }
    if (in.control.is<PhysicalInput::GamepadButton>()) {
        return true;
    }
    if (in.control.is<PhysicalInput::GamepadAxis>()) {
        return s != nullptr && (s->kind == PORT_SLOT_MAIN_STICK || s->kind == PORT_SLOT_C_STICK || is_trigger_slot(s));
    }
    return false;
}

void apply(const aurora::binding::PhysicalInput& in)
{
    using namespace aurora::binding;
    char name[48] = "";
    const char* swapped = nullptr;

    if (const auto* k = in.control.get_if<PhysicalInput::Key>()) {
        snprintf(name, sizeof(name), "%s", SDL_GetScancodeName(k->scancode));
    } else if (const auto* m = in.control.get_if<PhysicalInput::MouseButton>()) {
        snprintf(name, sizeof(name), "Mouse%d", (int)m->button);
    } else if (const auto* b = in.control.get_if<PhysicalInput::GamepadButton>()) {
        snprintf(name, sizeof(name), "%s", SDL_GetGamepadStringForButton(b->button));
    } else if (const auto* a = in.control.get_if<PhysicalInput::GamepadAxis>()) {
        snprintf(name, sizeof(name), "%s%c", SDL_GetGamepadStringForAxis(a->axis),
                 a->direction == PhysicalInput::GamepadAxis::Direction::Negative ? '-' : '+');
    }
    if (g_cap.slot == kMenuKeySlot) {
        port_settings_set_string("menu.toggle_key", name);
        for (int i = 0; i < PORT_INPUT_SLOT_COUNT; i++) {
            const char* v = port_settings_get_string(port_input_slot(i)->key_setting);

            if (v[0] != '\0' && strcmp(v, name) == 0) {
                toast("%s is also bound to %s in the game", name, port_input_slot(i)->label);
            }
        }
        toast("Menu key: %s", name);
        return;
    }
    if (g_cap.slot == kFastForwardSlot) {
        port_settings_set_string(g_cap.keyboard ? "ff.key" : "ff.pad", name);
        if (g_cap.keyboard) {
            for (int i = 0; i < PORT_INPUT_SLOT_COUNT; i++) {
                const char* v = port_settings_get_string(port_input_slot(i)->key_setting);

                if (v[0] != '\0' && strcmp(v, name) == 0) {
                    toast("%s is also bound to %s in the game", name, port_input_slot(i)->label);
                }
            }
        }
        toast("Fast forward %s: %s", g_cap.keyboard ? "key" : "button", name);
        return;
    }
    swapped = port_input_assign(g_cap.slot, g_cap.keyboard ? 0 : 1, name);
    if (swapped != nullptr) {
        toast("%s: %s (it was on %s, which now has the old binding)", port_input_slot(g_cap.slot)->label, name, swapped);
    } else {
        toast("%s: %s", port_input_slot(g_cap.slot)->label, name);
    }
}

} // namespace

bool controls_capturing()
{
    return g_cap.active;
}

void controls_begin_capture(int slot, bool keyboard)
{
    if (slot != kMenuKeySlot && slot != kFastForwardSlot && (slot < 0 || slot >= PORT_INPUT_SLOT_COUNT)) {
        return;
    }
    g_cap.active = true;
    g_cap.slot = slot;
    g_cap.keyboard = slot == kMenuKeySlot ? true : keyboard;
    g_cap.started_ns = SDL_GetTicksNS();
    arm();
}

void controls_cancel_capture()
{
    if (g_cap.active) {
        aurora::binding::cancel_capture();
        g_cap.active = false;
        g_cap.have_input = false;
    }
}

void controls_frame()
{
    using namespace aurora::binding;

    if (!g_cap.active) {
        return;
    }
    if (g_cap.have_input) {
        PhysicalInput in = g_cap.input;
        const auto* key = in.control.get_if<PhysicalInput::Key>();

        g_cap.have_input = false;
        if (key != nullptr && key->scancode == SDL_SCANCODE_ESCAPE) {
            controls_cancel_capture();
            toast("Rebinding cancelled");
            return;
        }
        if (accepts(in)) {
            apply(in);
            g_cap.active = false;
            return;
        }
        arm(); /* the wrong kind of input for this cell: keep waiting */
    }
    if ((double)(SDL_GetTicksNS() - g_cap.started_ns) * 1e-9 > kCaptureTimeoutSeconds) {
        controls_cancel_capture();
        toast("Rebinding timed out");
    }
}

/* ---- the tab ------------------------------------------------------------------------------------------------- */

namespace {

void binding_button(int slot, bool keyboard, float width)
{
    char text[96];
    char pad_buf[48];
    char id[64];
    bool waiting = g_cap.active && g_cap.slot == slot && g_cap.keyboard == keyboard;
    const PortInputSlot* s = port_input_slot(slot);
    int is_default = 0;

    if (waiting) {
        snprintf(text, sizeof(text), keyboard ? "press a key..." : "press a button...");
    } else if (keyboard) {
        port_input_key_label(slot, text, sizeof(text));
    } else {
        char raw[40];

        if (port_input_pad_label(slot, raw, sizeof(raw), &is_default)) {
            snprintf(text, sizeof(text), "%s%s", pretty_pad(raw, pad_buf, sizeof(pad_buf)), is_default ? "  (default)" : "");
        } else {
            snprintf(text, sizeof(text), is_default ? "(default)" : "none");
        }
    }
    snprintf(id, sizeof(id), "%s##%s_%s", text, s->id, keyboard ? "kb" : "pad");
    if (waiting) {
        ImGui::PushStyleColor(ImGuiCol_Button, accent());
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.05f, 0.05f, 0.05f, 1.0f));
    }
    if (ImGui::Button(id, ImVec2(width, 0))) {
        if (waiting) {
            controls_cancel_capture();
        } else {
            controls_cancel_capture();
            controls_begin_capture(slot, keyboard);
        }
    }
    if (waiting) {
        ImGui::PopStyleColor(2);
    }
    if (ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        controls_cancel_capture();
        port_input_clear(slot, keyboard ? 0 : 1);
    }
    tooltip(keyboard ? "Click, then press the key or mouse button for this input (Esc cancels). Right-click clears it."
                     : "Click, then press the gamepad button (or pull the stick) for this input (Esc cancels). Right-click goes back "
                       "to the controller's default.");
}

/* The fast-forward key or gamepad button (settings ff.key and ff.pad): the same click-then-press as the bindings. */
void ff_binding_button(bool keyboard, float width)
{
    const char* key = keyboard ? "ff.key" : "ff.pad";
    const char* value = port_settings_get_string(key);
    bool waiting = g_cap.active && g_cap.slot == kFastForwardSlot && g_cap.keyboard == keyboard;
    bool forced = port_settings_overridden(key) != 0;
    char text[96];
    char pad_buf[48];
    char id[64];

    if (waiting) {
        snprintf(text, sizeof(text), keyboard ? "press a key..." : "press a button...");
    } else if (value[0] == '\0') {
        snprintf(text, sizeof(text), "none");
    } else {
        snprintf(text, sizeof(text), "%s", keyboard ? value : pretty_pad(value, pad_buf, sizeof(pad_buf)));
    }
    snprintf(id, sizeof(id), "%s##ff_%s", text, keyboard ? "kb" : "pad");
    if (forced) {
        ImGui::BeginDisabled();
    }
    if (waiting) {
        ImGui::PushStyleColor(ImGuiCol_Button, accent());
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.05f, 0.05f, 0.05f, 1.0f));
    }
    if (ImGui::Button(id, ImVec2(width, 0))) {
        controls_cancel_capture();
        if (!waiting) {
            controls_begin_capture(kFastForwardSlot, keyboard);
        }
    }
    if (waiting) {
        ImGui::PopStyleColor(2);
    }
    if (forced) {
        ImGui::EndDisabled();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) && !forced && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        controls_cancel_capture();
        port_settings_set_string(key, "");
    }
    tooltip(keyboard ? "Click, then press the key to hold for fast forward (Esc cancels). Right-click clears it."
                     : "Click, then press the gamepad button to hold for fast forward (Esc cancels). Right-click clears it. A button that is also a game input does both.");
}

float label_width()
{
    return ImGui::GetFontSize() * 8.0f;
}

/* The two binding columns share what is left of the line. */
float column_width()
{
    float avail = ImGui::GetContentRegionAvail().x;

    return std::max(ImGui::GetFontSize() * 7.0f, (avail - label_width() - ImGui::GetStyle().ItemSpacing.x) * 0.5f);
}

void group_rows(const char* title, int first, int count)
{
    ImGui::TextDisabled("%s", title);
    for (int i = first; i < first + count; i++) {
        const PortInputSlot* s = port_input_slot(i);
        float x0 = ImGui::GetCursorPosX();
        float cw = column_width();

        ImGui::AlignTextToFramePadding();
        ImGui::SetCursorPosX(x0 + ImGui::GetFontSize() * 0.6f);
        ImGui::TextUnformatted(s->label);
        ImGui::SameLine(x0 + label_width());
        binding_button(i, true, cw);
        ImGui::SameLine();
        binding_button(i, false, cw);
    }
}

} // namespace

void draw_controls_tab()
{
    bool have_pad = port_input_controller_name()[0] != '\0';

    section("Menu key");
    {
        bool waiting = g_cap.active && g_cap.slot == kMenuKeySlot;
        char label[96];
        const int sc = toggle_scancode();

        row_label("Show or hide this menu");
        snprintf(label, sizeof(label), "%s##menukey", waiting ? "press a key..." : (sc != 0 ? SDL_GetScancodeName((SDL_Scancode)sc) : "(none)"));
        if (waiting) {
            ImGui::PushStyleColor(ImGuiCol_Button, accent());
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.05f, 0.05f, 0.05f, 1.0f));
        }
        if (ImGui::Button(label, ImVec2(ImGui::GetFontSize() * 9.0f, 0))) {
            controls_cancel_capture();
            if (!waiting) {
                controls_begin_capture(kMenuKeySlot, true);
            }
        }
        if (waiting) {
            ImGui::PopStyleColor(2);
        }
        tooltip("Click, then press the key (Esc cancels). Holding the gamepad's Back button for a second also toggles the menu.");
        setting_bool("menu.block_input");
        setting_bool("menu.gamepad_open");
    }

    section("Fast forward (hold)");
    setting_int("ff.speed", nullptr, "%dx");
    {
        float w = ImGui::GetFontSize() * 9.0f;

        row_label("Keyboard key");
        ff_binding_button(true, w);
        row_label("Gamepad button");
        ff_binding_button(false, w);
    }
    setting_bool("ff.indicator");
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("While the key or button is held the game runs that many of its own ticks in the time of one, and only the last of them is drawn; the sound is off meanwhile. It does nothing during movies or on the pause screen.");
    ImGui::PopTextWrapPos();

    section("Mouse (experimental)");
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("EXPERIMENTAL, off by default. The mouse places the map cursor, selects the menu item under the pointer, a click presses a pad button, the wheel zooms the map and a battle's camera, a middle drag turns the map camera or steps the battle camera. A mouse button bound in the table below works on its own, even with this off.");
    ImGui::PopTextWrapPos();
    setting_bool("mouse.enabled");
    setting_enum("mouse.left");
    setting_enum("mouse.right");
    setting_enum("mouse.middle");
    setting_enum("mouse.x1");
    setting_enum("mouse.x2");
    setting_bool("mouse.hover_select");
    setting_bool("mouse.edge_pan");
    setting_float("mouse.edge_pan_speed", nullptr, "%.2f");
    setting_bool("mouse.wheel_zoom");
    setting_float("mouse.zoom_step", nullptr, "%.0f");
    setting_bool("mouse.drag_rotate");
    setting_float("mouse.rotate_speed", nullptr, "%.2f");
    setting_bool("mouse.battle_camera");
    setting_enum("mouse.cursor");

    section("Card menu jumps");
    setting_bool("input.card_jumps");
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("In the monster grid of Team Make Up and the challenge: Page Up / Page Down a screen, Home / End the first and last entry, typing a number goes to the first entry that reaches it in the active sort (Enter or a 1.5 s pause confirms, Esc cancels); Z with the main stick pages ten times as far (up, down) or goes to the first or last entry (left, right). A key bound to a game input keeps its job.");
    ImGui::PopTextWrapPos();

    section("Bindings");
    ImGui::TextDisabled("Keyboard and gamepad bind separately. The game reads port 1 only.");
    {
        float x0 = ImGui::GetCursorPosX();
        float cw = column_width();

        ImGui::SetCursorPosX(x0 + label_width());
        ImGui::TextColored(menu::strong_colour(), "Keyboard / mouse");
        ImGui::SameLine(x0 + label_width() + cw + ImGui::GetStyle().ItemSpacing.x);
        ImGui::TextColored(menu::strong_colour(), "Gamepad%s", have_pad ? "" : " (none connected)");
    }
    group_rows("Buttons", 0, 8);
    group_rows("D-pad", 8, 4);
    group_rows("Main stick", 12, 4);
    group_rows("C-stick", 16, 4);

    section("Gamepad");
    if (have_pad) {
        ImGui::TextDisabled("%s", port_input_controller_name());
    } else {
        ImGui::TextDisabled("No gamepad is connected; its bindings are kept and used when one is.");
    }
    setting_float("input.deadzone", nullptr, "%.0f%%", 100.0f);
    setting_float("input.deadzone_c", nullptr, "%.0f%%", 100.0f);
    setting_float("input.deadzone_gc", nullptr, "%.0f%%", 100.0f);
    setting_float("input.deadzone_gc_c", nullptr, "%.0f%%", 100.0f);
    if (have_pad) {
        const int gc = port_input_pad_is_gamecube(0);
        ImGui::TextDisabled("%s", gc == PORT_PAD_GAMECUBE_ADAPTER ? "This controller is a GameCube controller (through an adapter): it uses the GameCube deadzones."
                                  : gc == PORT_PAD_GAMECUBE_NSO   ? "This controller is the Nintendo Switch Online GameCube controller: it uses the GameCube deadzones."
                                                                  : "This controller uses the first two deadzones; the GameCube ones are for GameCube controllers (an adapter, or the Switch Online one).");
    }

    ImGui::Spacing();
    if (ImGui::Button("Reset controls to defaults")) {
        ImGui::OpenPopup("Reset controls?");
    }
    if (ImGui::BeginPopupModal("Reset controls?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("Every keyboard and gamepad binding, the deadzones and the mouse settings go back to their defaults.");
        ImGui::Spacing();
        if (ImGui::Button("Reset")) {
            controls_cancel_capture();
            port_input_reset_defaults();
            port_mouse_reset_defaults();
            toast("Controls reset to their defaults");
            ImGui::CloseCurrentPopup();
        }
        menu::flow("Cancel");
        if (ImGui::Button("Cancel")) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

} // namespace menu
