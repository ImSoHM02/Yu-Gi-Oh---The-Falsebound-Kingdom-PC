/*
 * The Developer tab and the frame-rate overlay: frame statistics, the PORT_TRACE_* switches that can be flipped while the
 * game runs, screenshots, and where the settings and the memory card live. See port_menu.h and
 * docs/settings-menu.md, "Developer".
 */
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_time.h>
#include <SDL3/SDL_timer.h>
#include <aurora/gfx.h>
#include <imgui.h>

#include "port_card.h"
#include "port_debug.h"
#include "port_debug_menu.h"
#include "port_display.h"
#include "port_dol_data.h"
#include "port_enemy_routes.h"
#include "port_events.h"
#include "port_mouse.h"
#include "port_menu.h"
#include "port_menu_internal.hpp"
#include "port_screenshot.h"
#include "port_paths.h"
#include "port_settings.h"

namespace menu {

namespace {

constexpr int kHistory = 120;

struct Timing {
    uint64_t begin_ns = 0;
    uint64_t prev_begin_ns = 0;
    float period[kHistory] = {};
    float busy[kHistory] = {};
    int head = 0;     /* next slot to write */
    int count = 0;
    double last_busy_ms = 0;
    double last_period_ms = 0;
};
Timing g_t;

/* screenshot: a request hides the menu for a few frames (the capture shows what was presented) and then takes it */
int g_shot_wait;      /* frames until the capture; 0 = none pending */
bool g_shot_hide;

uint64_t now_ns()
{
    return SDL_GetTicksNS();
}

void shot_path(char* out, size_t n)
{
    const char* dir = port_settings_get_string("dev.screenshot_dir");
    char base[512];
    SDL_DateTime dt;
    SDL_Time t = 0;

    if (dir != nullptr && dir[0] != '\0') {
        snprintf(base, sizeof(base), "%s", dir);
    } else {
        snprintf(base, sizeof(base), "%sscreenshots", port_paths_files_root()); /* the game's folder (port_paths.h) */
    }
    SDL_CreateDirectory(base);
    SDL_GetCurrentTime(&t);
    SDL_TimeToDateTime(t, &dt, true);
    snprintf(out, n, "%s/yugioh_fk_%04d%02d%02d_%02d%02d%02d.png", base, dt.year, dt.month, dt.day, dt.hour, dt.minute, dt.second);
}

} // namespace

void dev_frame_begin(int)
{
    uint64_t t = now_ns();

    g_t.prev_begin_ns = g_t.begin_ns;
    g_t.begin_ns = t;
    if (g_t.prev_begin_ns != 0) {
        g_t.last_period_ms = (double)(t - g_t.prev_begin_ns) * 1e-6;
    }
}

void dev_frame_end()
{
    double busy = (double)(now_ns() - g_t.begin_ns) * 1e-6;

    g_t.last_busy_ms = busy;
    if (g_t.prev_begin_ns != 0) {
        g_t.period[g_t.head] = (float)g_t.last_period_ms;
        g_t.busy[g_t.head] = (float)busy;
        g_t.head = (g_t.head + 1) % kHistory;
        g_t.count = std::min(g_t.count + 1, kHistory);
    }
}

void dev_request_screenshot()
{
    if (g_shot_wait == 0) {
        g_shot_wait = 4;
        g_shot_hide = true;
    }
}

bool dev_hide_menu_for_shot()
{
    return g_shot_hide;
}

void dev_frame_hook(int)
{
    if (g_shot_wait > 0 && --g_shot_wait == 0) {
        char path[640];

        shot_path(path, sizeof(path));
        if (port_screenshot_png(path)) {
            toast("Screenshot saved: %s", path);
        } else {
            toast("Screenshot failed (only available on Windows, and not while minimised)");
        }
        g_shot_hide = false;
    }
}

} // namespace menu

extern "C" void port_menu_frame_stats(PortMenuFrameStats* out)
{
    using menu::g_t;
    int n = std::min(g_t.count, 30);
    double sum = 0;
    float worst = 0;

    for (int i = 1; i <= n; i++) {
        sum += g_t.period[(g_t.head - i + menu::kHistory) % menu::kHistory];
    }
    for (int i = 1; i <= g_t.count; i++) {
        worst = std::max(worst, g_t.busy[(g_t.head - i + menu::kHistory) % menu::kHistory]);
    }
    out->period_ms = g_t.last_period_ms;
    out->busy_ms = g_t.last_busy_ms;
    out->busy_max_ms = worst;
    out->fps = n > 0 && sum > 0 ? 1000.0 * n / sum : 0.0;
}

namespace menu {

/* The enemy routes of the mission's units on the map (dev.route_view or PORT_ROUTE_VIEW=1; enemy-routes.md "The debug view"): every
 * route grey, the chosen one yellow, the point the team walks to and the line to it red. Drawn under the menu, also on screenshots. */
void dev_draw_route_view()
{
    static PortRouteViewLine lines[2048];
    float w = 0.0f, h = 0.0f;

    if (!port_routes_view_on()) {
        return;
    }
    port_mouse_window_size(&w, &h);
    if (w <= 0.0f || h <= 0.0f) {
        return;
    }
    const ImGuiIO& io = ImGui::GetIO();
    const float sx = io.DisplaySize.x / w, sy = io.DisplaySize.y / h;
    const int n = port_routes_view_lines(lines, 2048, w, h, (int)port_display_aspect());
    ImDrawList* dl = ImGui::GetBackgroundDrawList();

    for (int i = 0; i < n; i++) {
        const PortRouteViewLine& l = lines[i];
        const ImU32 c = IM_COL32((l.rgba >> 24) & 0xFF, (l.rgba >> 16) & 0xFF, (l.rgba >> 8) & 0xFF, l.rgba & 0xFF);

        dl->AddLine(ImVec2(l.ax * sx, l.ay * sy), ImVec2(l.bx * sx, l.by * sy), c, l.width * ui_scale());
    }
}

void dev_draw_overlay()
{
    if (!port_settings_get_int("dev.overlay") || g_shot_hide) { /* the screenshot is the game alone */
        return;
    }
    PortMenuFrameStats st;
    ImGuiIO& io = ImGui::GetIO();
    float s = ui_scale();
    float top = shared().open ? ImGui::GetFrameHeight() + 8.0f * s : 8.0f * s;
    static float plot[kHistory];

    port_menu_frame_stats(&st);
    for (int i = 0; i < kHistory; i++) {
        plot[i] = g_t.busy[(g_t.head + i) % kHistory];
    }
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - 8.0f * s, top), ImGuiCond_Always, ImVec2(1.0f, 0.0f));
    ImGui::SetNextWindowBgAlpha(0.62f);
    ImGui::Begin("##overlay", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_AlwaysAutoResize |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav |
                     ImGuiWindowFlags_NoMove);
    ImGui::Text("%.1f fps", st.fps);
    ImGui::Text("frame %.1f ms   work %.1f ms   worst %.1f ms", st.period_ms, st.busy_ms, st.busy_max_ms);
    ImGui::PlotLines("##busy", plot, kHistory, 0, nullptr, 0.0f, 33.3f, ImVec2(220.0f * s, 38.0f * s));
    ImGui::End();
}

void draw_developer_tab()
{
    PortMenuFrameStats st;

    port_menu_frame_stats(&st);
    section("Frame rate");
    setting_bool("dev.overlay");
    ImGui::Text("%.1f fps   frame %.1f ms   work %.1f ms   worst of the last 120: %.1f ms", st.fps, st.period_ms, st.busy_ms,
                st.busy_max_ms);
    ImGui::TextDisabled("The game logic runs at 30 Hz and the loop is paced to it; with a higher frame rate (Enhancements) the frames in between "
                        "are presented while the game waits. \"work\" is the time one presented frame itself took.");
    {
        const AuroraStats* a = aurora_get_stats();

        if (a != nullptr) {
            ImGui::TextDisabled("Aurora: %u draw calls (%u merged), %u pipelines created, %u queued; %u draws skipped since start",
                                a->drawCallCount, a->mergedDrawCallCount, a->createdPipelines, a->queuedPipelines,
                                a->skippedDraws);
        }
    }

    section("Enemy routes");
    setting_bool("dev.route_view");
    ImGui::TextDisabled("%d enemy unit(s) of the installed mods have routes (enemy-routes.md).", port_routes_installed());

    section("Tools");
    if (ImGui::Button("Take screenshot")) {
        dev_request_screenshot();
    }
    menu::flow("Save settings now");
    if (ImGui::Button("Save settings now")) {
        if (port_settings_save()) {
            toast("Settings saved to %s", port_settings_path());
        }
    }
    ImGui::TextDisabled("The menu steps aside for a moment, so the picture is the game alone.");
    {
        char path[512];

        ImGui::TextDisabled("Settings file: %s", port_settings_path());
        ImGui::TextDisabled("Screenshots: %s", port_settings_get_string("dev.screenshot_dir")[0] != '\0'
                                                    ? port_settings_get_string("dev.screenshot_dir")
                                                    : "the screenshots folder in the game's folder");
        if (port_card_slot_a_path(path, (int)sizeof(path))) {
            ImGui::TextDisabled("Memory card (slot A): %s", path);
        }
        if (port_card_directory()[0] != '\0') {
            ImGui::TextColored(menu::note_colour(), "The memory card folder is redirected by card.dir / --card-dir.");
        }
    }

    section("The original debug menu (scene -1)");
    {
        int scene = port_debug_menu_scene();
        int pending = port_debug_menu_pending();

        ImGui::BeginDisabled(!port_debug_menu_can_open() || pending != PORT_DBGMENU_NONE);
        if (ImGui::Button("Open the debug menu")) {
            port_debug_menu_request(PORT_DBGMENU_OPEN);
            port_menu_set_open(0); /* the menu bar would keep the pad from the game */
        }
        ImGui::EndDisabled();
        tooltip("Starts the developers' menu left in the game, on top of the scene you are in (title, hub, map, card menus, movie). "
                "Up/Down choose a row, Left/Right a digit, C-stick up/down change the digit, C-stick left/right the value, A runs the row. "
                "Not from a battle: the battle would start again from the debug values when you come back.");
        ImGui::SameLine();
        ImGui::BeginDisabled(!port_debug_menu_can_leave() || pending != PORT_DBGMENU_NONE);
        if (ImGui::Button("Leave it")) {
            port_debug_menu_request(PORT_DBGMENU_LEAVE);
            port_menu_set_open(0);
        }
        ImGui::EndDisabled();
        tooltip("Back to the scene underneath (START does the same in the menu and in its PREVIEW scene). At the bottom of the scene "
                "stack (started in the menu) it goes to the title.");
        if (pending != PORT_DBGMENU_NONE) {
            menu::flow("Cancel the request");
            if (ImGui::Button("Cancel the request")) {
                port_debug_menu_request(PORT_DBGMENU_NONE);
            }
            tooltip("The request waits until no scene change, fade, cut-scene, memory card screen or pause is in progress.");
        }
        ImGui::TextDisabled("Shown scene: %d%s%s", scene, scene == -1 ? " (debug menu)" : scene == 0 ? " (PREVIEW, scene 0)" : "",
                            pending != PORT_DBGMENU_NONE ? "   (request waiting for a quiet moment)" : "");
        setting_bool("dev.debug_menu_boot");
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("The scene underneath is entered again when you leave: that is how the game's own scene stack works. "
                           "START leaves the menu and its PREVIEW scene. Every row is explained in docs/debug-menu.md.");
        ImGui::PopStyleColor();
    }

    draw_flight_section();
    draw_versus_check_section();

    section("Game data (the disc's main.dol)");
    {
        static const char* const kSource[] = { "no disc image open: no game data",
                                               "the retail main.dol: its tables and text (the program has none of its own)",
                                               "an edited main.dol: its tables and text, each one checked" };
        static const char* const kEvents[] = { "not read", "the disc's main.dol", "the disc's main.dol (code patch \"More cut-scene numbers\")" };
        PortDolSource src = port_doldata_source();
        int changed = 0;
        int taken = port_doldata_counts(&changed);
        PortEventsSource ev = port_events_source();

        ImGui::TextWrapped("%s", kSource[src >= 0 && src <= PORT_DOL_CHANGED ? src : 0]);
        if (port_doldata_sha1()[0] != '\0') {
            ImGui::TextDisabled("SHA-1 %s", port_doldata_sha1());
        }
        ImGui::TextDisabled("Cut-scenes: %s", kEvents[ev >= 0 && ev <= PORT_EVT_FROM_DISC_EXT ? ev : 0]);
        if (src == PORT_DOL_CHANGED) {
            ImGui::Text("%d of %d tables from the disc, %d of them changed from the retail game", taken, (int)PDT_COUNT, changed);
            if (menu::begin_table("##doldata", 3, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg)) {
                for (int t = 0; t < PDT_COUNT; t++) {
                    const PortDolTableInfo* in = port_doldata_info(t);

                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    ImGui::TextUnformatted(in->title);
                    ImGui::TableSetColumnIndex(1);
                    if (in->from_disc) {
                        ImGui::TextUnformatted(in->changed ? "changed" : "as in the retail game");
                    } else {
                        ImGui::TextColored(menu::note_colour(), "not read");
                    }
                    ImGui::TableSetColumnIndex(2);
                    if (!in->from_disc) {
                        ImGui::TextDisabled("%s", in->why);
                    } else {
                        ImGui::TextDisabled("0x%08X, %u bytes", (unsigned)in->addr, (unsigned)in->size);
                    }
                }
                menu::end_table();
            }
        }
        ImGui::TextDisabled("Data mods apply on top of these tables, cheats on top of the mods. Read once at start.");
    }

    section("Trace switches (this session only, never saved)");
    ImGui::TextDisabled("Each switch is the PORT_* environment variable of the same name; a value set here lasts until the game exits.");
    for (int i = 0; i < PORT_DBG_COUNT; i++) {
        const PortDebugSwitch* sw = port_debug_switch(i);
        int v = port_debug((PortDebugSwitchId)i);
        char id[96];

        snprintf(id, sizeof(id), "%s##dbg%d", sw->label, i);
        if (sw->is_int) {
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
            if (menu::slider_int(id, &v, 0, sw->max)) {
                port_debug_set(i, v);
            }
        } else {
            bool on = v != 0;

            if (menu::checkbox(id, &on)) {
                port_debug_set(i, on ? 1 : 0);
            }
        }
        tooltip(sw->help);
        ImGui::SameLine();
        ImGui::TextDisabled("%s", sw->env);
    }
    {
        int frame = shared().game_frame;

        if (ImGui::Button("Trace the next frame: GX3D")) {
            port_gx3d_trace_frames(frame + 1, frame + 1);
        }
        tooltip("Logs the 3D state calls of the next game frame (PORT_TRACE_GX3D=<frame>).");
        menu::flow("Trace the next frame: HUD prims");
        if (ImGui::Button("Trace the next frame: HUD prims")) {
            port_display_trace_hud_frames(frame + 1, frame + 1);
        }
        tooltip("Logs every HUD prim of the next game frame with its box, texture and anchor (PORT_TRACE_HUD=<frame>).");
    }

    section("Needs a restart");
    ImGui::TextDisabled("Read once when the game starts; set them in the environment or on the command line.");
    for (int i = 0; i < port_debug_restart_count(); i++) {
        const PortDebugRestartSwitch* r = port_debug_restart_switch(i);
        const char* cur = getenv(r->env);

        menu::bullet("%s", r->env);
        ImGui::SameLine();
        ImGui::TextDisabled("%s%s%s", cur != nullptr ? "(set: " : "(not set)", cur != nullptr ? cur : "", cur != nullptr ? ")" : "");
        tooltip(r->help);
    }
}

} // namespace menu
