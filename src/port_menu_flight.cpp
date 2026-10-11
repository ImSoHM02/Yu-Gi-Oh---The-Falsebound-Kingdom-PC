/*
 * The flight recorder's section of the Developer tab (port_flight.h, port/docs/flight-recorder.md), and the two C entry points the
 * recorder uses to talk to the menu (a toast; whether a rebind is waiting for the next key).
 */
#include <cstdio>
#include <cstring>

#include <imgui.h>

#include "port_flight.h"
#include "port_menu.h"
#include "port_menu_internal.hpp"
#include "port_settings.h"

extern "C" void port_menu_toast(const char* text)
{
    menu::toast("%s", text);
}

extern "C" int port_menu_capturing(void)
{
    return menu::controls_capturing() ? 1 : 0;
}

namespace menu {

void draw_flight_section()
{
    PortFlightStatus st;
    const char* state_text = "off";

    port_flight_status(&st);
    section("Flight recorder");
    setting_bool("dev.flight_enabled");
    setting_int("dev.flight_seconds", nullptr, "%d s");
    setting_enum("dev.flight_scale");
    {
        char key[64];

        snprintf(key, sizeof(key), "%s", port_settings_get_string("dev.flight_key"));
        row_label("Save key");
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
        if (ImGui::InputText("##flightkey", key, sizeof(key), ImGuiInputTextFlags_EnterReturnsTrue)) {
            port_settings_set_string("dev.flight_key", key);
        }
        tooltip("An SDL key name (F10, F9, Pause, ...); press Enter to apply. Pressing it saves the recorded frames.");
    }
    switch (st.state) {
    case PORT_FLIGHT_OFF: state_text = "off"; break;
    case PORT_FLIGHT_RECORDING: state_text = "recording"; break;
    case PORT_FLIGHT_SAVING: state_text = "saving (the game keeps running; no new frames are recorded until the files are written)"; break;
    case PORT_FLIGHT_UNAVAILABLE: state_text = "unavailable"; break;
    }
    ImGui::Text("State: %s", state_text);
    if (st.state == PORT_FLIGHT_UNAVAILABLE) {
        ImGui::TextColored(accent(), "%s", st.reason);
    }
    if (st.state == PORT_FLIGHT_RECORDING || st.state == PORT_FLIGHT_SAVING) {
        ImGui::TextDisabled("%d frames held (%d with pixels), %.2f s, %.0f MB, %dx%d, %d ticks of pairing data", st.frames, st.frames_ready, st.seconds,
                            st.ring_mb, st.width, st.height, st.ticks);
        ImGui::TextDisabled("captured %llu, not captured: %llu without a free read-back buffer, %llu other; cost: %.2f ms on the game thread, %.2f ms on the render thread",
                            (unsigned long long)st.captured, (unsigned long long)st.dropped_no_buffer, (unsigned long long)st.dropped_other, st.game_ms, st.gpu_ms);
    }
    {
        bool can_save = st.state == PORT_FLIGHT_RECORDING && st.frames > 0;

        ImGui::BeginDisabled(!can_save);
        if (ImGui::Button("Save now")) {
            port_flight_save_now();
        }
        ImGui::SameLine();
        if (ImGui::Button("Clear")) {
            port_flight_clear();
        }
        ImGui::EndDisabled();
    }
    ImGui::TextDisabled("Keeps every presented frame of the last seconds in memory; the save key (or Save now) writes them, with how frame generation paired "
                        "the matrices, to a new folder under flight/ next to the executable. Off by default: it needs memory (about 220 MB per second of "
                        "half-size frames at 144 fps). View a folder with port/tools/flight_view.py.");
    if (st.message[0] != '\0') {
        ImGui::TextColored(accent(), "%s", st.message);
    }
}

} // namespace menu
