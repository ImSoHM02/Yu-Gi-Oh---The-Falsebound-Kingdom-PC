/*
 * The Versus tab (owner ruling R12: "use the settings menu for connecting") and the online versus overlays over the game
 * (docs/versus-online.md). Everything it shows comes from port_vso_view; every button is one of port_vs_online.h's actions, which the
 * test hooks (--vs-auto) call too.
 */
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_joystick.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_timer.h>
#include <SDL3/SDL_video.h>
#include <aurora/aurora.h>
#include <imgui.h>
#include <aurora/imgui.h>
#include <imgui_internal.h>

#include "port_menu_internal.hpp"
#include "port_menu_replay.hpp"
#include "port_menu_versus_check.h"
#include "port_net.h"
#include "port_screenshot.h"
#include "port_settings.h"
#include "port_upnp.h"
#include "port_vs_online.h"
#include "port_vs_view.h"

namespace menu {

namespace {

struct Lists {
    std::vector<PortVsoChoice> monsters, marshals, cards;
    int gods = -1, fusions = -1;
};

Lists g_lists;
PortVsTeam g_team;        /* the team panel's team (sent to the lobby on every change) */
int g_team_stage = -1;    /* the stage g_team was set up for */
char g_join_address[96];
char g_join_code[16];
char g_name[PORT_VS_NAME_MAX];
int g_port = 0;
int g_mode = 0;           /* 0 host, 1 join */
char g_error[200];

void refresh_lists(const PortVsRules& r)
{
    if (g_lists.gods == r.gods && g_lists.fusions == r.fusions && !g_lists.marshals.empty()) {
        return;
    }
    g_lists.monsters.resize(1200);
    g_lists.monsters.resize((size_t)port_vso_monster_choices(&r, g_lists.monsters.data(), (int)g_lists.monsters.size()));
    g_lists.marshals.resize(128);
    g_lists.marshals.resize((size_t)port_vso_marshal_choices(g_lists.marshals.data(), (int)g_lists.marshals.size()));
    g_lists.cards.resize(256);
    g_lists.cards.resize((size_t)port_vso_card_choices(g_lists.cards.data(), (int)g_lists.cards.size()));
    g_lists.gods = r.gods;
    g_lists.fusions = r.fusions;
}

const char* choice_name(const std::vector<PortVsoChoice>& list, int id, char* buf, size_t size)
{
    for (const PortVsoChoice& c : list) {
        if (c.id == id) {
            snprintf(buf, size, "%s", c.name);
            return buf;
        }
    }
    snprintf(buf, size, "#%d", id);
    return buf;
}

/* The natural width of a select over a choice list (its widest name, with "None"), for the row that holds it; cached per list. */
float choice_width(const std::vector<PortVsoChoice>& list, bool none)
{
    static std::vector<std::pair<const void*, std::pair<size_t, std::pair<float, float>>>> cache; /* list -> size, font size, width */
    const float fs = ImGui::GetFontSize();

    for (auto& e : cache) {
        if (e.first == &list && e.second.first == list.size() && e.second.second.first == fs) {
            return e.second.second.second;
        }
    }
    std::vector<const char*> names;

    names.reserve(list.size() + 1);
    if (none) {
        names.push_back("None");
    }
    for (const PortVsoChoice& c : list) {
        names.push_back(c.name);
    }
    const float w = menu::row_select_width(names.data(), (int)names.size());

    for (auto& e : cache) {
        if (e.first == &list) {
            e.second = { list.size(), { fs, w } };
            return w;
        }
    }
    cache.push_back({ &list, { list.size(), { fs, w } } });
    return w;
}

/* A choice list's row: the label, with the select's natural width declared first (the split rule sizes or stacks the row). */
void choice_row(const char* label, const std::vector<PortVsoChoice>& list, bool none = false)
{
    const float w = choice_width(list, none);

    menu::row_next_control(w, w);
    row_label(label);
}

/* A combo over a choice list; returns true when the id changed. `none` adds a "none" entry with id `none_id`. */
bool choice_combo(const char* label, const std::vector<PortVsoChoice>& list, int* id, bool none = false, int none_id = 0xFF)
{
    char preview[64];
    bool changed = false;

    if (none && *id == none_id) {
        snprintf(preview, sizeof(preview), "None");
    } else {
        choice_name(list, *id, preview, sizeof(preview));
    }
    if (menu::begin_combo(label, preview)) {
        if (none && menu::combo_item("None", *id == none_id)) {
            *id = none_id;
            changed = true;
        }
        for (const PortVsoChoice& c : list) {
            char text[64];

            snprintf(text, sizeof(text), "%s##%d", c.name, c.id);
            if (menu::combo_item(text, c.id == *id)) {
                *id = c.id;
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    {
        /* Left and Right on the focused select: the previous or next choice ("None" first when it is offered) */
        const int base = none ? 1 : 0;
        const int n = (int)list.size() + base;
        int at = none && *id == none_id ? 0 : -1;

        for (size_t i = 0; i < list.size() && at < 0; i++) {
            if (list[i].id == *id) {
                at = (int)i + base;
            }
        }
        const int next = menu::combo_step(at < 0 ? 0 : at, n);

        if (next != (at < 0 ? 0 : at)) {
            *id = next < base ? none_id : list[(size_t)(next - base)].id;
            changed = true;
        }
    }
    return changed;
}

const char* format_text(const PortVsRules& r, char* buf, size_t size)
{
    if (r.format == PORT_VS_SINGLE) {
        snprintf(buf, size, "a single round");
    } else {
        snprintf(buf, size, "%s %d", r.format == PORT_VS_BEST_OF ? "best of" : "first to", r.count);
    }
    return buf;
}

void status_line(const PortVsoView& v)
{
    if (v.status[0] != '\0') {
        ImGui::TextColored(menu::strong_colour(), "%s", v.status);
    }
    if (v.peer_name[0] != '\0' && v.phase >= PORT_VSO_CHECK && v.phase != PORT_VSO_CLOSED) {
        if (v.delay == 0) {
            ImGui::TextDisabled("Playing against %s. Measuring the connection\xE2\x80\xA6", v.peer_name);
        } else {
            ImGui::TextDisabled("Playing against %s.  Round trip %.0f ms, input delay %d ticks (%.0f ms)", v.peer_name, v.rtt_ms, v.delay,
                                v.delay * 33.3);
        }
    }
}

/* ---- the normal game: start a session ------------------------------------------------------------------------------------------- */

void draw_name_and_delay()
{
    if (g_name[0] == '\0') {
        snprintf(g_name, sizeof(g_name), "%s", port_settings_get_string("versus.name"));
    }
    row_label("Your name");
    if (ImGui::InputText("##vsname", g_name, sizeof(g_name))) {
        port_settings_set_string("versus.name", g_name);
    }
    tooltip("shown to the other player (up to 23 bytes)");
    {
        int d = port_settings_get_int("versus.delay");

        row_label("Input delay");
        if (menu::slider_int("##vsdelay", &d, 0, PORT_NET_MAX_DELAY, d == 0 ? "Auto" : "%d ticks")) {
            port_settings_set_int("versus.delay", d);
        }
        tooltip("ticks between a press and the tick it acts in, on both PCs (33 ms each). Auto measures the connection first.");
    }
}

void draw_offline()
{
    section("Online versus");
    paragraph("Play a series of battles against another player over the network. One player hosts, the other joins with the "
                       "host's address and join code. Both games must be the same: the same program, disc and mods.");
    ImGui::Spacing();
    paragraph("The game restarts into a versus session. Nothing in it is saved to the memory card; leaving it goes back to "
                       "the title screen. Save your game first.");
    ImGui::Spacing();
    draw_name_and_delay();
    ImGui::Spacing();
    if (ImGui::Button("Start online versus")) {
        port_vso_request_session_process();
    }
    take_open_focus("Start online versus");
    draw_replay_list(); /* OV5 */
}

/* ---- Host / Join ------------------------------------------------------------------------------------------------------------------- */

unsigned g_start_draws; /* port_menu_versus_start_draws */

void draw_start(const PortVsoView& v)
{
    float s = ui_scale();

    g_start_draws++;

    section("Online versus");
    draw_name_and_delay();
    ImGui::Spacing();
    ImGui::RadioButton("Host a match", &g_mode, 0);
    ImGui::SameLine();
    ImGui::RadioButton("Join a match", &g_mode, 1);
    ImGui::Spacing();
    if (g_mode == 0) {
        if (g_port == 0) {
            g_port = port_settings_get_int("versus.port");
        }
        row_label("Port");
        ImGui::SetNextItemWidth(120.0f * s);
        if (ImGui::InputInt("##vsport", &g_port, 0, 0)) {
            g_port = g_port < 1024 ? 1024 : g_port > 65535 ? 65535 : g_port;
            port_settings_set_int("versus.port", g_port);
        }
        tooltip("The network port the host waits on. Open it on your router, or play over a VPN such as Tailscale, ZeroTier or Radmin.");
        setting_bool("versus.upnp"); /* Try UPnP: Start hosting asks the router to forward the port (docs/upnp.md) */
        ImGui::Spacing();
        if (ImGui::Button("Start hosting")) {
            /* all interfaces (multiplayer-plan.md section 3): Windows asks about its firewall once, for the program */
            if (port_vso_host(g_port, nullptr, nullptr, g_error, (int)sizeof(g_error)) == 0) {
                g_error[0] = '\0';
            }
        }
        take_open_focus("Start hosting");
    } else {
        if (g_join_address[0] == '\0') {
            snprintf(g_join_address, sizeof(g_join_address), "%s", port_settings_get_string("versus.address"));
        }
        row_label("Address");
        ImGui::InputTextWithHint("##vsaddr", "host:port, for example 203.0.113.7:7777", g_join_address, sizeof(g_join_address));
        row_label("Join code");
        ImGui::SetNextItemWidth(140.0f * s);
        ImGui::InputTextWithHint("##vscode", "XXXX-XXXX", g_join_code, sizeof(g_join_code), ImGuiInputTextFlags_CharsUppercase);
        ImGui::Spacing();
        if (ImGui::Button("Connect")) {
            if (port_vso_join(g_join_address, g_join_code, g_error, (int)sizeof(g_error)) == 0) {
                g_error[0] = '\0';
            }
        }
        take_open_focus("Connect");
    }
    if (g_error[0] != '\0') {
        ImGui::TextColored(menu::note_colour(), "%s", g_error);
    }
    ImGui::Spacing();
    ImGui::Separator();
    if (ImGui::Button("Back to the game")) {
        port_vso_back_to_game();
    }
    take_open_focus("Back to the game");
    (void)v;
}

void draw_connecting(const PortVsoView& v)
{
    section(v.is_host ? "Hosting" : "Joining");
    if (v.is_host) {
        if (v.upnp_address[0] != '\0') {
            /* the router's internet address first: the one a guest elsewhere types; the PC's own addresses for the same network */
            ImGui::Text("Your address:");
            ImGui::SameLine();
            ImGui::TextColored(menu::strong_colour(), "%s", v.upnp_address);
            ImGui::SameLine();
            ImGui::TextDisabled("(internet)");
            ImGui::Text("On your network:");
            ImGui::SameLine();
            ImGui::TextColored(menu::strong_colour(), "%s", v.address);
        } else {
            ImGui::Text("Your address:");
            ImGui::SameLine();
            ImGui::TextColored(menu::strong_colour(), "%s", v.address);
        }
        if (v.upnp && v.upnp_text[0] != '\0') {
            if (v.upnp_state == PORT_UPNP_FAILED) {
                ImGui::PushStyleColor(ImGuiCol_Text, menu::note_colour()); /* something is wrong: the system's amber */
            } else if (v.upnp_state == PORT_UPNP_SEARCHING) {
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            } else {
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_Text));
            }
            ImGui::TextWrapped("%s", v.upnp_text);
            ImGui::PopStyleColor();
        }
        ImGui::Text("Join code:");
        ImGui::SameLine();
        ImGui::TextColored(menu::strong_colour(), "%s", v.code);
        ImGui::TextDisabled("Give both to the other player.");
    }
    ImGui::Spacing();
    status_line(v);
    ImGui::Spacing();
    if (ImGui::Button("Cancel")) {
        port_vso_cancel();
    }
    take_open_focus("Cancel");
}

/* ---- rules ---------------------------------------------------------------------------------------------------------------------- */

void rules_table(const PortVsRules& r)
{
    char buf[96];
    static const char* const kChanges[] = { "Both players", "The loser only", "Nobody" };
    static const char* const kTime[] = { "Day", "Evening", "Night" };

    {
        /* one row per rule, the value at the right (a long one wraps in its column) */
        auto row = [](const char* k, const char* v) {
            char text[128];

            snprintf(text, sizeof(text), "%s", v);
            if (text[0] >= 'a' && text[0] <= 'z') {
                text[0] = (char)(text[0] - 'a' + 'A');
            }
            menu::row_value(k, "%s", text);
        };
        row("Series", format_text(r, buf, sizeof(buf)));
        if (r.levels == PORT_VS_LEVELS_ANY) {
            row("Levels", "Any (each player picks)");
        } else {
            snprintf(buf, sizeof(buf), "%s %d", r.levels == PORT_VS_LEVELS_FIXED ? "All at" : "At most", r.level);
            row("Levels", buf);
        }
        row("Egyptian Gods", r.gods ? "Allowed" : "Off");
        row("Fusion monsters", r.fusions ? "Allowed" : "Off");
        snprintf(buf, sizeof(buf), "Up to %d per monster", r.cards);
        row("Cards", r.cards == 0 ? "None" : buf);
        snprintf(buf, sizeof(buf), "%s", r.arena_order == PORT_VS_ARENA_RANDOM ? "Random from " : r.arena_count > 1 ? "In turn: " : "");
        for (int i = 0; i < r.arena_count && i < PORT_VS_ARENAS_MAX; i++) {
            char a[8];

            snprintf(a, sizeof(a), "%s%d", i != 0 ? ", " : "", r.arena[i]);
            strncat(buf, a, sizeof(buf) - strlen(buf) - 1);
        }
        row("Arena", buf);
        row("Time of day", kTime[r.time % 3]);
        row("Changes between rounds", kChanges[r.changes % 3]);
        if (r.draw_replays == 0) {
            snprintf(buf, sizeof(buf), "Nobody wins it");
        } else if (r.draw_replays == 1) {
            snprintf(buf, sizeof(buf), "Played once more, then nobody wins it");
        } else {
            snprintf(buf, sizeof(buf), "Played up to %d more times, then nobody wins it", r.draw_replays);
        }
        row("A drawn round", buf);
        snprintf(buf, sizeof(buf), "After %d rounds of turns, by score", r.stalemate_cap);
        row("Stalemate cap", r.stalemate_cap == 0 ? "Off" : buf);
        snprintf(buf, sizeof(buf), "%d s, then the monster waits", r.turn_time);
        row("Turn time limit", r.turn_time == 0 ? "Off" : buf);
    }
}

void draw_rules_editor(const PortVsoView& v)
{
    static const char* const kFormats[] = { "Single round", "Best of", "First to" };
    static const char* const kLevels[] = { "Any", "Fixed", "Cap" };
    static const char* const kChanges[] = { "Both players", "The loser only", "Nobody" };
    static const char* const kOrder[] = { "In turn", "Random" };
    static const char* const kTime[] = { "Day", "Evening", "Night" };
    PortVsRules r = v.rules; /* the lobby's rules: a widget changes this copy, which is handed back only when it changed */
    int x;

    section("Rules");
    x = r.format;
    row_label("Series");
    if (menu::combo("##fmt", &x, kFormats, 3)) r.format = (uint8_t)x;
    if (r.format != PORT_VS_SINGLE) {
        x = r.count;
        row_label(r.format == PORT_VS_BEST_OF ? "Rounds" : "Wins");
        if (menu::slider_int("##count", &x, 1, 15)) r.count = (uint8_t)x;
    }
    x = r.levels;
    row_label("Levels");
    if (menu::combo("##lv", &x, kLevels, 3)) r.levels = (uint8_t)x;
    if (r.levels != PORT_VS_LEVELS_ANY) {
        x = r.level;
        row_label(r.levels == PORT_VS_LEVELS_FIXED ? "Level" : "Highest level");
        if (menu::slider_int("##level", &x, 1, 99)) r.level = (uint8_t)x;
    }
    {
        bool b = r.gods != 0;

        row_label("Egyptian Gods");
        if (menu::checkbox("##gods", &b)) r.gods = b;
        b = r.fusions != 0;
        row_label("Fusion monsters");
        if (menu::checkbox("##fus", &b)) r.fusions = b;
        tooltip("the twelve monsters the game makes by combining others");
    }
    x = r.cards;
    row_label("Cards per monster");
    if (menu::slider_int("##cards", &x, 0, 3)) r.cards = (uint8_t)x;
    x = r.changes;
    row_label("Changes between rounds");
    if (menu::combo("##chg", &x, kChanges, 3)) r.changes = (uint8_t)x;
    x = r.draw_replays;
    row_label("Replays of a draw");
    if (menu::slider_int("##drw", &x, 0, 3)) r.draw_replays = (uint8_t)x;
    x = r.time;
    row_label("Time of day");
    if (menu::combo("##time", &x, kTime, 3)) r.time = (uint8_t)x;
    x = r.stalemate_cap;
    row_label_ex("Stalemate cap", "Rounds of turns before a draw", menu::pal().text2);
    if (menu::slider_int("##cap", &x, 0, 255, x == 0 ? "Off" : "%d")) r.stalemate_cap = (uint16_t)x;
    x = r.turn_time;
    row_label("Turn time limit");
    if (menu::slider_int("##tt", &x, 0, 600, x == 0 ? "Off" : "%d s")) r.turn_time = (uint16_t)x;
    x = r.arena_order;
    row_label("Arena order");
    if (menu::combo("##ord", &x, kOrder, 2)) r.arena_order = (uint8_t)x;
    {
        char hint[64];

        snprintf(hint, sizeof(hint), "%d chosen (at most %d)", r.arena_count, PORT_VS_ARENAS_MAX);
        row_label_ex("Arenas", hint, menu::pal().text2);
        ImGui::Dummy(ImVec2(0.0f, ImGui::GetFrameHeight())); /* the grid under the row */
    }

    {
        int col = 0;

        for (int a = 0; a < 50; a++) {
            bool on = false;
            int at = -1;

            if (!port_vso_arena_usable(a)) {
                continue;
            }
            for (int i = 0; i < r.arena_count; i++) {
                if (r.arena[i] == a) {
                    on = true;
                    at = i;
                }
            }
            char label[16];

            snprintf(label, sizeof(label), "%d##ar%d", a, a);
            if (col != 0) {
                menu::flow(label); /* as many to a line as the panel has room for */
            }
            col++;
            if (menu::chip(label, &on)) {
                if (on && r.arena_count < PORT_VS_ARENAS_MAX) {
                    r.arena[r.arena_count++] = (uint8_t)a;
                } else if (!on && at >= 0 && r.arena_count > 1) {
                    for (int i = at; i + 1 < r.arena_count; i++) {
                        r.arena[i] = r.arena[i + 1];
                    }
                    r.arena_count--;
                }
            }
        }
    }
    if (memcmp(&r, &v.rules, sizeof(r)) != 0) {
        port_vso_set_rules(&r);
    }
    ImGui::Spacing();
    if (v.rules_sent) {
        ImGui::TextColored(menu::strong_colour(), "Waiting for %s to accept\xE2\x80\xA6", v.peer_name);
    } else if (ImGui::Button("Offer these rules")) {
        if (port_vso_send_rules(g_error, (int)sizeof(g_error)) == 0) {
            g_error[0] = '\0';
        }
    }
    take_open_focus("Offer these rules");
    if (g_error[0] != '\0') {
        ImGui::TextColored(menu::note_colour(), "%s", g_error);
    }
}

void draw_rules(const PortVsoView& v)
{
    if (v.is_host) {
        draw_rules_editor(v);
    } else if (!v.rules_received) {
        section("Rules");
        ImGui::TextColored(menu::strong_colour(), "%s is setting the rules\xE2\x80\xA6", v.peer_name);
    } else {
        section("The host's rules");
        rules_table(v.rules);
        ImGui::Spacing();
        if (ImGui::Button("Accept")) {
            port_vso_accept();
        }
        take_open_focus("Accept");
        menu::flow("Leave");
        if (ImGui::Button("Leave")) {
            port_vso_leave();
        }
        take_open_focus("Leave");
    }
    ImGui::Spacing();
    status_line(v);
}

/* ---- picks ----------------------------------------------------------------------------------------------------------------------- */

void series_line(const PortVsoView& v)
{
    char buf[96];

    if (v.session == nullptr || v.series == nullptr || v.series->played == 0) {
        return;
    }
    const PortVsSeries* s = v.series;
    const char* n0 = v.session->player[0].name;
    const char* n1 = v.session->player[1].name;

    ImGui::Text("Round %d, %s. %s %d\xE2\x80\x93%d %s", s->played + 1, format_text(v.rules, buf, sizeof(buf)), n0, s->wins[0], s->wins[1], n1);
    if (s->result_count > 0) {
        const PortVsRoundResult* r = &s->result[s->result_count - 1];

        ImGui::TextDisabled("Last round: %s, %u\xE2\x80\x93%u%s", r->winner == 2 ? "a draw" : r->winner == 0 ? n0 : n1, (unsigned)r->score[0],
                            (unsigned)r->score[1], r->counted ? "" : " (played again)");
    }
}

void draw_pick(const PortVsoView& v)
{
    char buf[64];
    int me = v.my_side;

    refresh_lists(v.rules);
    section(v.stage <= 1 || (v.series != nullptr && v.series->played == 0) ? "Your team" : "Between rounds");
    series_line(v);
    if (g_team_stage != v.stage) {
        g_team_stage = v.stage;
        if (v.session != nullptr && v.series != nullptr && v.series->played > 0) {
            g_team = v.session->player[me].team;
        } else if (g_team.monster[0].id == 0 && g_team.marshal == 0) {
            char err[160];

            if (port_vs_team_parse(me == 0 ? "1@30; 1@30, 8@30, 3@30" : "2@30; 4@30, 5@30, 6@30", &g_team, err, (int)sizeof(err)) == 0) {
                port_vs_team_clear(&g_team);
            }
        }
        port_vso_set_team(&g_team, 0);
    }
    if (!v.may_pick[me]) {
        paragraph("Your team stays as it is for the next round (the rules let %s change).",
                           v.rules.changes == PORT_VS_CHANGE_LOSER ? "only the loser" : "nobody");
    } else if (v.locked[me]) {
        ImGui::TextColored(accent(), "Locked in.");
    } else {
        bool changed = false;
        int x;

        x = g_team.marshal;
        choice_row("Marshal", g_lists.marshals);
        changed |= choice_combo("##marshal", g_lists.marshals, &x);
        g_team.marshal = (uint8_t)x;
        x = g_team.marshal_level;
        row_label("Marshal level");
        if (menu::slider_int("##mlv", &x, 1, 99)) {
            g_team.marshal_level = (uint8_t)x;
            changed = true;
        }
        for (int k = 0; k < 3; k++) {
            PortVsMonster* m = &g_team.monster[k];
            char label[32];

            ImGui::PushID(k);
            snprintf(label, sizeof(label), "Monster %d", k + 1);
            choice_row(label, g_lists.monsters);
            x = m->id;
            if (choice_combo("##mon", g_lists.monsters, &x)) {
                m->id = (uint16_t)x;
                changed = true;
            }
            row_label("   Level");
            x = m->level;
            if (menu::slider_int("##lv", &x, 1, 99)) {
                m->level = (uint8_t)x;
                changed = true;
            }
            for (int c = 0; c < v.rules.cards && c < 3; c++) {
                snprintf(label, sizeof(label), "   Card %d", c + 1);
                choice_row(label, g_lists.cards, true);
                x = m->card[c];
                ImGui::PushID(c);
                if (choice_combo("##card", g_lists.cards, &x, true, 0xFF)) {
                    m->card[c] = (uint8_t)x;
                    changed = true;
                }
                ImGui::PopID();
            }
            for (int c = v.rules.cards; c < 3; c++) {
                if (m->card[c] != 0xFF) {
                    m->card[c] = 0xFF;
                    changed = true;
                }
            }
            ImGui::PopID();
        }
        if (changed) {
            port_vso_set_team(&g_team, 0);
        }
        ImGui::Spacing();
        if (v.pick_error[0] != '\0') {
            ImGui::TextColored(menu::note_colour(), "%s", v.pick_error);
        } else if (ImGui::Button("Lock in")) {
            port_vso_set_team(&g_team, 0);
            if (port_vso_lock_in(g_error, (int)sizeof(g_error)) == 0) {
                g_error[0] = '\0';
            }
        }
        take_open_focus("Lock in");
    }
    ImGui::Spacing();
    ImGui::Text("%s:", v.peer_name);
    ImGui::SameLine();
    if (!v.may_pick[me ^ 1]) {
        ImGui::TextDisabled("keeps the team");
    } else if (v.locked[me ^ 1]) {
        ImGui::TextColored(accent(), "locked in");
    } else {
        ImGui::TextDisabled("choosing\xE2\x80\xA6");
    }
    (void)buf;
    ImGui::Spacing();
    status_line(v);
    ImGui::Spacing();
    if (ImGui::Button("Leave the session")) {
        port_vso_leave();
    }
    take_open_focus("Leave the session");
}

/* ---- the end ---------------------------------------------------------------------------------------------------------------------- */

unsigned g_screen_draws; /* port_menu_versus_screen_draws: the end and the closed screen */

/* A button press on the end or the closed screen, unless it comes right after the win screen's skip (port_vs_view_skip_guard). */
bool end_button(const char* label)
{
    if (!ImGui::Button(label)) {
        return false;
    }
    if (port_vs_view_skip_guard()) {
        printf("[menu] versus: %s ignored (pressed right after the win screen's skip)\n", label);
        return false;
    }
    return true;
}

void draw_end(const PortVsoView& v)
{
    static const char* const kHow[] = { "all monsters down", "by score", "by score (all down)", "fled", "stalemate cap, by score" };

    if (v.session == nullptr || v.series == nullptr) {
        return;
    }
    g_screen_draws++;
    const PortVsSeries* s = v.series;
    const char* n[2] = { v.session->player[0].name, v.session->player[1].name };
    char title[128];

    if (s->outcome == PORT_VS_WON) {
        snprintf(title, sizeof(title), "%s wins %d\xE2\x80\x93%d", n[s->winner], s->wins[s->winner], s->wins[s->winner ^ 1]);
    } else if (s->outcome == PORT_VS_FORFEIT) {
        /* the reason (OV4X): "left" for a Leave, "was not responding" after a claim, "lost the connection" after the grace timer */
        port_vs_forfeit_verdict(title, (int)sizeof(title)); /* the backdrop's verdict too (port_vs_backdrop_text) */
    } else {
        snprintf(title, sizeof(title), "Drawn %d\xE2\x80\x93%d", s->wins[0], s->wins[1]);
    }
    /* the result is the card's heading; each round a row: who won, the score, how */
    section(""); /* the result below is the card's heading */
    ImGui::PushFont(menu::font(menu::FONT_TITLE));
    ImGui::TextUnformatted(title);
    ImGui::PopFont();
    for (int i = 0; i < s->result_count; i++) {
        const PortVsRoundResult* r = &s->result[i];
        char label[32];

        snprintf(label, sizeof(label), "Round %d", i + 1);
        char how[96];

        snprintf(how, sizeof(how), "%s%s", r->how <= PORT_VS_HOW_CAP ? kHow[r->how] : "?", r->counted ? "" : ", played again");
        how[0] = (char)(how[0] >= 'a' && how[0] <= 'z' ? how[0] - 'a' + 'A' : how[0]);
        menu::next_row_hint(how); /* how the round ended, under its label */
        menu::row_value(label, "%s %u\xE2\x80\x93%u", r->winner == 2 ? "Draw" : n[r->winner], (unsigned)r->score[0], (unsigned)r->score[1]);
    }
    ImGui::Dummy(ImVec2(0.0f, 4.0f * menu::ui_scale()));
    if (v.forfeit_note[0] != '\0' && !(s->outcome == PORT_VS_FORFEIT && s->winner == v.my_side)) {
        /* the note is always the other player's going: after this player's forfeit win the heading already says it ("Alice wins:
         * Bob left"); "Bob has left." at the end of a finished series is a fact (no rematch), in the secondary colour, not amber */
        ImGui::TextColored(pal().text2, "%s", v.forfeit_note);
    }
    ImGui::Spacing();
    if (!v.forfeit_note[0] && v.peer_name[0] != '\0') {
        if (v.rematch[v.my_side]) {
            ImGui::TextColored(menu::strong_colour(), "Rematch asked%s", v.rematch[v.my_side ^ 1] ? "" : "; waiting for the other player\xE2\x80\xA6");
        } else if (end_button("Rematch")) {
            port_vso_rematch();
        }
        take_open_focus("Rematch");
        if (v.rematch[v.my_side ^ 1] && !v.rematch[v.my_side]) {
            ImGui::SameLine();
            ImGui::TextColored(menu::strong_colour(), "%s wants a rematch", v.peer_name);
        }
        if (v.is_host) {
            menu::flow("Change rules");
            if (end_button("Change rules")) {
                port_vso_change_rules();
            }
        }
        menu::flow("Leave");
    }
    if (end_button("Leave")) {
        port_vso_leave();
    }
    take_open_focus("Leave");
    draw_replay_save(false); /* OV5: [Save replay]; the game's own exp windows after each round are OV6's */
}

void draw_closed(const PortVsoView& v)
{
    g_screen_draws++;
    section("The session ended");
    ImGui::TextWrapped("%s", v.closed);
    ImGui::Spacing();
    if (!v.lockstep_started && end_button("Back to Host / Join")) {
        port_vso_cancel();
    }
    take_open_focus("Back to Host / Join");
    if (!v.lockstep_started) {
        menu::flow("Back to the game");
    }
    if (end_button("Back to the game")) {
        port_vso_back_to_game();
    }
    take_open_focus("Back to the game");
    draw_replay_save(true); /* OV5: [Save replay], the desync report */
}

} // namespace

void draw_versus_tab()
{
    PortVsoView v;

    if (draw_replay_playback()) {
        return; /* OV5: a replay's playback has its own panel */
    }
    port_vso_view(&v);
    switch (v.phase) {
    case PORT_VSO_OFF: draw_offline(); break;
    case PORT_VSO_START: draw_start(v); break;
    case PORT_VSO_HOSTING:
    case PORT_VSO_JOINING:
    case PORT_VSO_CHECK: draw_connecting(v); break;
    case PORT_VSO_MISMATCH:
        if (v.diff != nullptr && port_menu_versus_check_draw(v.mine, v.theirs, v.diff)) {
            port_vso_cancel();
        }
        break;
    case PORT_VSO_RULES: draw_rules(v); break;
    case PORT_VSO_PICK:
    case PORT_VSO_STARTING: draw_pick(v); break;
    case PORT_VSO_BATTLE:
        section("Battle");
        series_line(v);
        ImGui::TextDisabled("Close this menu to play.");
        status_line(v);
        break;
    case PORT_VSO_END: draw_end(v); break;
    default: draw_closed(v); break;
    }
    draw_versus_view_settings(); /* OV6: how the battle looks to this player */
}

/* ---- over the game ------------------------------------------------------------------------------------------------------------------- */

/* The last picture before a lockstep wait (port_loop.c's stall frames): uploaded once per wait. Aurora has no call that frees an ImGui
 * texture, so after kMaxStallTextures waits the last one is shown again (a stale picture behind the notice, nothing worse). */
static unsigned char* g_stall_rgba;
static int g_stall_w, g_stall_h;
static ImTextureID g_stall_tex;
static int g_stall_textures;
static const int kMaxStallTextures = 24;

extern "C" void port_menu_versus_stall_picture(unsigned char* rgba, int width, int height)
{
    free(g_stall_rgba);
    g_stall_rgba = rgba;
    g_stall_w = width;
    g_stall_h = height;
}

/* ---- [Keep waiting] [Claim the win] on the stall frame (port_loop.c's stall path draws the menu, so it has the mouse, the keyboard and
 * the gamepad's navigation like any menu window; no game code runs there) ------------------------------------------------------------ */
static bool g_stall_buttons_up;
static ImVec2 g_stall_button_center[2];
static int g_stall_focused = -1; /* the button the keyboard or gamepad navigation is on */

/* The test hooks' presses (--vs-auto not_responding with press_via key / pad / mouse): SDL events into the same queue a real device
 * fills, one step per drawn frame. */
static int g_tp_which = -1, g_tp_via, g_tp_step, g_tp_wait;
static SDL_Joystick* g_tp_pad;

extern "C" void port_menu_versus_stall_test_press(int which, int via)
{
    g_tp_which = which;
    g_tp_via = via;
    g_tp_step = 0;
    g_tp_wait = 0;
}

static void tp_key(SDL_Scancode sc, bool down)
{
    SDL_Event e;

    SDL_zero(e);
    e.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    e.key.timestamp = SDL_GetTicksNS();
    e.key.windowID = SDL_GetWindowID(aurora_get_window());
    e.key.scancode = sc;
    e.key.key = SDL_GetKeyFromScancode(sc, SDL_KMOD_NONE, false);
    e.key.down = down;
    SDL_PushEvent(&e);
}

static void tp_mouse(ImVec2 at, int button_state) /* -1 move only, 1 press, 0 release */
{
    SDL_Event e;
    SDL_WindowID id = SDL_GetWindowID(aurora_get_window());

    SDL_zero(e);
    e.type = SDL_EVENT_MOUSE_MOTION;
    e.motion.timestamp = SDL_GetTicksNS();
    e.motion.windowID = id;
    e.motion.x = at.x;
    e.motion.y = at.y;
    SDL_PushEvent(&e);
    if (button_state >= 0) {
        SDL_zero(e);
        e.type = button_state ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
        e.button.timestamp = SDL_GetTicksNS();
        e.button.windowID = id;
        e.button.button = SDL_BUTTON_LEFT;
        e.button.down = button_state != 0;
        e.button.clicks = 1;
        e.button.x = at.x;
        e.button.y = at.y;
        SDL_PushEvent(&e);
    }
}

static void tp_pad(SDL_GamepadButton b, bool down)
{
    if (g_tp_pad != nullptr) {
        SDL_SetJoystickVirtualButton(g_tp_pad, (int)b, down);
    }
}

static void stall_press_shot(); /* test hook: PORT_STALL_PRESS_SHOT */

static void stall_test_press_step()
{
    int which = g_tp_which;

    if (which < 0 || !g_stall_buttons_up) {
        return;
    }
    if (g_tp_wait > 0) {
        g_tp_wait--;
        return;
    }
    if (g_tp_via == 2) { /* mouse: move, press, release on the button */
        switch (g_tp_step++) {
        case 0: tp_mouse(g_stall_button_center[which], -1); break;
        case 1: tp_mouse(g_stall_button_center[which], 1); break;
        default:
            tp_mouse(g_stall_button_center[which], 0);
            printf("[menu] stall buttons: test press of %s by the mouse at %.0f,%.0f\n", which ? "Claim the win" : "Keep waiting",
                   g_stall_button_center[which].x, g_stall_button_center[which].y);
            g_tp_which = -1;
            break;
        }
        return;
    }
    if (g_tp_via == 1 && g_tp_pad == nullptr) {
        SDL_VirtualJoystickDesc desc;
        SDL_JoystickID id;

        SDL_INIT_INTERFACE(&desc);
        desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
        desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
        desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
        desc.name = "Test gamepad";
        aurora_set_background_input(true); /* a test window without the focus still gets the gamepad */
        id = SDL_AttachVirtualJoystick(&desc);
        g_tp_pad = id != 0 ? SDL_OpenJoystick(id) : nullptr;
        printf("[menu] stall buttons: test gamepad %s\n", g_tp_pad != nullptr ? "attached" : "could not be attached");
        g_tp_wait = 15; /* ImGui's backend opens it on the added event */
        return;
    }
    /* keyboard or gamepad navigation: a direction until the navigation is on the button (it also shows the nav cursor), then activate */
    if (g_tp_step % 2 == 1) {
        if (g_tp_via == 0) {
            tp_key(SDL_SCANCODE_LEFT, false);
            tp_key(SDL_SCANCODE_RIGHT, false);
            tp_key(SDL_SCANCODE_SPACE, false);
        } else {
            tp_pad(SDL_GAMEPAD_BUTTON_DPAD_LEFT, false);
            tp_pad(SDL_GAMEPAD_BUTTON_DPAD_RIGHT, false);
            tp_pad(SDL_GAMEPAD_BUTTON_SOUTH, false);
        }
        if (g_tp_step >= 1000) {
            g_tp_which = -1;
            return;
        }
        g_tp_step++;
        g_tp_wait = 2;
        return;
    }
    if (g_tp_step >= 2 && g_stall_focused == which) {
        stall_press_shot();
        if (g_tp_via == 0) {
            tp_key(SDL_SCANCODE_SPACE, true);
        } else {
            tp_pad(SDL_GAMEPAD_BUTTON_SOUTH, true);
        }
        /* the navigation activates a button on the press: the buttons are gone from the next frame on, which releases the keys */
        printf("[menu] stall buttons: test press of %s by the %s\n", which ? "Claim the win" : "Keep waiting",
               g_tp_via == 0 ? "keyboard" : "gamepad");
        g_tp_step = 1001; /* the release next, then done */
        g_tp_wait = 2;
        return;
    }
    if (g_tp_step > 40) {
        printf("[menu] stall buttons: the navigation did not reach the button (on %d)\n", g_stall_focused);
        g_tp_which = -1;
        return;
    }
    if (g_tp_via == 0) {
        tp_key(which ? SDL_SCANCODE_RIGHT : SDL_SCANCODE_LEFT, true);
    } else {
        tp_pad(which ? SDL_GAMEPAD_BUTTON_DPAD_RIGHT : SDL_GAMEPAD_BUTTON_DPAD_LEFT, true);
    }
    g_tp_step++;
    g_tp_wait = 2;
}

static void stall_press_shot()
{
    const char* dir = getenv("PORT_STALL_PRESS_SHOT");
    char path[600];

    if (dir == nullptr || dir[0] == '\0') {
        return;
    }
    snprintf(path, sizeof(path), "%s/stall_press_%s_%s.png", dir, g_tp_via == 0 ? "key" : "pad", g_tp_which ? "claim" : "wait");
    printf("[menu] stall buttons: screenshot %s: %s\n", path, port_screenshot_png(path) ? "ok" : "failed");
}

static int g_ta_via = -1, g_ta_step, g_ta_wait;

extern "C" unsigned port_menu_versus_start_draws(void)
{
    return g_start_draws;
}

extern "C" unsigned port_menu_versus_screen_draws(void)
{
    return g_screen_draws;
}

extern "C" void port_menu_versus_test_activate(int via)
{
    g_ta_via = via;
    g_ta_step = 0;
    g_ta_wait = 0;
}

/* One step per drawn frame: the gamepad first if needed, then the press, then the release two frames later. */
static void test_activate_step()
{
    if (g_ta_via < 0) {
        return;
    }
    if (g_ta_wait > 0) {
        g_ta_wait--;
        return;
    }
    if (g_ta_via == 1 && g_tp_pad == nullptr) {
        SDL_VirtualJoystickDesc desc;
        SDL_JoystickID id;

        SDL_INIT_INTERFACE(&desc);
        desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
        desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
        desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
        desc.name = "Test gamepad";
        aurora_set_background_input(true); /* a test window without the focus still gets the gamepad */
        id = SDL_AttachVirtualJoystick(&desc);
        g_tp_pad = id != 0 ? SDL_OpenJoystick(id) : nullptr;
        printf("[menu] versus: test gamepad %s\n", g_tp_pad != nullptr ? "attached" : "could not be attached");
        g_ta_wait = 15; /* ImGui's backend opens it on the added event */
        if (g_tp_pad == nullptr) {
            g_ta_via = -1;
        }
        return;
    }
    if (g_ta_step++ == 0) {
        if (g_ta_via == 0) {
            tp_key(SDL_SCANCODE_RETURN, true);
        } else {
            tp_pad(SDL_GAMEPAD_BUTTON_SOUTH, true);
        }
        printf("[menu] versus: test press of %s\n", g_ta_via == 0 ? "Enter by the keyboard" : "A by the gamepad");
        g_ta_wait = 2;
        return;
    }
    if (g_ta_via == 0) {
        tp_key(SDL_SCANCODE_RETURN, false);
    } else {
        tp_pad(SDL_GAMEPAD_BUTTON_SOUTH, false);
    }
    g_ta_via = -1;
}

/* The menu's focus ring around a control outside a row (2 px, 3 px outside it, 8 px corners), for the item just drawn. */
static void own_focus_ring()
{
    if (!ImGui::IsItemFocused() || !GImGui->NavCursorVisible) {
        return;
    }
    const float s = ui_scale();
    const float out = std::round(3.0f * s);
    ImDrawList* dl = ImGui::GetWindowDrawList();

    dl->PushClipRect(ImVec2(-1.0e6f, -1.0e6f), ImVec2(1.0e6f, 1.0e6f), false);
    dl->AddRect(ImVec2(ImGui::GetItemRectMin().x - out, ImGui::GetItemRectMin().y - out),
                ImVec2(ImGui::GetItemRectMax().x + out, ImGui::GetItemRectMax().y + out), u32(pal().accent), std::round(8.0f * s), 0,
                std::max(2.0f, std::round(2.0f * s)));
    dl->PopClipRect();
}

/* The middle of the game's part of the window: right of the settings panel when it is open. */
static float game_center_x()
{
    return (shell_right_edge() + ImGui::GetIO().DisplaySize.x) * 0.5f;
}

/* "<name> is not responding (31 s)" and [Keep waiting] [Claim the win] as one card: the notice is its first line. */
static void draw_stall_buttons(const PortVsoView& v, const char* notice)
{
    ImGuiIO& io = ImGui::GetIO();
    float s = ui_scale();
    bool appearing = !g_stall_buttons_up;
    ImVec2 size(170.0f * s, 0.0f);

    if (!v.can_claim || v.waiting[0] == '\0') {
        if (g_tp_which >= 0) {
            /* the buttons went away (the other side answered) before the test press was through: let go of everything, drop it */
            tp_key(SDL_SCANCODE_LEFT, false);
            tp_key(SDL_SCANCODE_RIGHT, false);
            tp_key(SDL_SCANCODE_SPACE, false);
            tp_pad(SDL_GAMEPAD_BUTTON_DPAD_LEFT, false);
            tp_pad(SDL_GAMEPAD_BUTTON_DPAD_RIGHT, false);
            tp_pad(SDL_GAMEPAD_BUTTON_SOUTH, false);
            if (g_tp_step < 1000) {
                printf("[menu] stall buttons: gone before the test press was through\n");
            }
            g_tp_which = -1;
        }
        g_stall_buttons_up = false;
        g_stall_focused = -1;
        return;
    }
    ImGui::SetNextWindowPos(ImVec2(std::round(game_center_x()), std::round(io.DisplaySize.y * 0.45f)), ImGuiCond_Always, ImVec2(0.5f, 0.0f));
    if (appearing) {
        ImGui::SetNextWindowFocus(); /* the keyboard and the gamepad navigate here at once, also over the open settings menu */
    }
    /* a card of the settings menu over the game (docs/settings-menu.md "Overlays"): 10 px corners, the panel's padding */
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(pal().card.x, pal().card.y, pal().card.z, kOverlayAlpha));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, std::round(10.0f * s));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(std::round(22.0f * s), std::round(18.0f * s)));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    const bool shown = ImGui::Begin("##vsstall", nullptr,
                                    ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                                        ImGuiWindowFlags_NoMove);
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor();
    if (shown) {
        const float row_w = size.x * 2.0f + ImGui::GetStyle().ItemSpacing.x;

        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + row_w);
        ImGui::PushFont(font(FONT_STRONG));
        ImGui::TextWrapped("%s", notice);
        ImGui::PopFont();
        ImGui::Dummy(ImVec2(0.0f, 2.0f * s));
        ImGui::PushStyleColor(ImGuiCol_Text, pal().text2);
        ImGui::TextWrapped("Keep waiting gives %s another %d s. Claim the win ends the series: %s forfeits it.", v.peer_name,
                           v.stall_timeout_s, v.peer_name);
        ImGui::PopStyleColor();
        ImGui::PopTextWrapPos();
        ImGui::Dummy(ImVec2(0.0f, 4.0f * s));
        g_stall_focused = -1;
        ImGui::PushStyleColor(ImGuiCol_NavCursor, ImVec4(0, 0, 0, 0)); /* the menu's own ring instead (own_focus_ring) */
        if (ImGui::Button("Keep waiting", size)) {
            port_vso_keep_waiting();
        }
        if (appearing) {
            ImGui::SetItemDefaultFocus();
        }
        if (ImGui::IsItemFocused()) {
            g_stall_focused = 0;
        }
        own_focus_ring();
        g_stall_button_center[0] = ImVec2((ImGui::GetItemRectMin().x + ImGui::GetItemRectMax().x) * 0.5f,
                                          (ImGui::GetItemRectMin().y + ImGui::GetItemRectMax().y) * 0.5f);
        ImGui::SameLine(); /* side by side: the test hooks and the D-pad go Left / Right between them */
        if (ImGui::Button("Claim the win", size)) {
            port_vso_claim_win();
        }
        if (ImGui::IsItemFocused()) {
            g_stall_focused = 1;
        }
        own_focus_ring();
        ImGui::PopStyleColor();
        g_stall_button_center[1] = ImVec2((ImGui::GetItemRectMin().x + ImGui::GetItemRectMax().x) * 0.5f,
                                          (ImGui::GetItemRectMin().y + ImGui::GetItemRectMax().y) * 0.5f);
        {
            /* the prompt for the device used last, as the menu's footer shows it */
            const float ph = font_px(FONT_HEADING) + 4.0f * s;
            const ImVec2 p = ImGui::GetCursorScreenPos();

            ImGui::Dummy(ImVec2(row_w, ph + 4.0f * s));
            draw_prompt(ImGui::GetWindowDrawList(), p.x, std::round(p.y + 4.0f * s + ph * 0.5f), input_is_pad() ? "A" : "Enter", "Select");
        }
    }
    ImGui::End();
    g_stall_buttons_up = true;
    stall_test_press_step();
}

/* A line over the game in the menu's design (docs/settings-menu.md "Overlays"): a card at the overlay alpha, 10 px corners, the card's
 * padding, the text centred and wrapped at 520 px; its top at y_frac of the window. */
static void centered_box(const char* text, float y_frac, FontRole role, const ImVec4& fg)
{
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    ImGuiIO& io = ImGui::GetIO();
    const float s = ui_scale();
    const float pad_x = std::round(16.0f * s), pad_y = std::round(10.0f * s);
    const float wrap = std::min(520.0f * s, (io.DisplaySize.x - shell_right_edge()) * 0.9f - pad_x * 2.0f);
    const float w = std::min(text_size(role, text).x, wrap);
    const float h = draw_text_wrapped(nullptr, role, 0.0f, 0.0f, wrap, 0.5f, 0, text);
    const float bw = w + pad_x * 2.0f;
    const float cx = game_center_x();
    const ImVec2 p0(std::round(cx - bw * 0.5f), std::round(io.DisplaySize.y * y_frac - pad_y));
    const ImVec2 p1(std::round(p0.x + bw), std::round(p0.y + h + pad_y * 2.0f));

    dl->AddRectFilled(p0, p1, u32a(pal().card, kOverlayAlpha), std::round(10.0f * s));
    draw_text_wrapped(dl, role, cx, p0.y + pad_y, wrap, 0.5f, u32(fg), text);
}

void draw_versus_overlays()
{
    PortVsoView v;

    test_activate_step();
    draw_replay_overlay(); /* OV5: a replay's playback */
    if (!port_vso_active() || dev_hide_menu_for_shot()) {
        return;
    }
    port_vso_view(&v);
    char text[200];
    text[0] = '\0';
    if (v.waiting[0] != '\0') {

        if (g_stall_rgba != nullptr) {
            if (g_stall_textures < kMaxStallTextures || g_stall_tex == ImTextureID{}) {
                g_stall_tex = aurora_imgui_add_texture((uint32_t)g_stall_w, (uint32_t)g_stall_h, g_stall_rgba);
                g_stall_textures++;
            }
            free(g_stall_rgba);
            g_stall_rgba = nullptr;
        }
        if (g_stall_tex != ImTextureID{} && !port_vs_backdrop_visible()) {
            ImGuiIO& io = ImGui::GetIO();

            ImGui::GetBackgroundDrawList()->AddImage(g_stall_tex, ImVec2(0, 0), io.DisplaySize);
        }
        /* the network layer's text ends in an ellipsis character the menu's font may not have */
        if (v.not_responding) {
            snprintf(text, sizeof(text), "%s is not responding (%d s)", v.peer_name, v.stall_s);
        } else {
            snprintf(text, sizeof(text), "Waiting for %s\xE2\x80\xA6", v.peer_name);
        }
        if (!v.can_claim) {
            centered_box(text, 0.45f, FONT_STRONG, pal().text); /* with the buttons up it is their card's first line */
        }
    }
    draw_stall_buttons(v, text);
    if (v.banner) {
        /* OV6: with "Show my side at the bottom" the guest's plates are at the bottom (DVSVIEW's D7) */
        centered_box(port_vs_view_side() ? "Your side is at the bottom" : "You are the top side", 0.12f, FONT_STRONG, pal().text);
    }
    if (v.choosing[0] != '\0') {
        centered_box(v.choosing, 0.30f, FONT_STRONG, pal().text);
    }
    if (v.phase == PORT_VSO_BATTLE && v.forfeit_note[0] != '\0') {
        char text[220];

        snprintf(text, sizeof(text), "%s The battle ends after this turn.", v.forfeit_note);
        /* always the other player's going ("Bob left: you win the series."): good news for this player, so no amber */
        centered_box(text, 0.20f, FONT_STRONG, pal().text);
        {
            /* test hook: PORT_VS_NOTE_SHOT=<folder> takes forfeit_note.png once the note has been up for 30 drawn frames */
            static int frames;
            const char* dir = getenv("PORT_VS_NOTE_SHOT");

            if (dir != nullptr && dir[0] != '\0' && ++frames == 30) {
                char path[600];

                snprintf(path, sizeof(path), "%s/forfeit_note.png", dir);
                printf("[menu] versus: screenshot %s: %s\n", path, port_screenshot_png(path) ? "ok" : "failed");
            }
        }
    }
}

} // namespace menu
