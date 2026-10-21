/*
 * The Cheats tab (port/docs/cheats.md): gold, monster and marshal levels, and the two battle switches. The logic is port_cheats.c
 * (it works on the game's own data through the game's own functions); this file is the page and the --menu-script ops that drive
 * it for tests. Nothing here is a setting: the switches are for this run only and are off at every start.
 */
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <SDL3/SDL_timer.h>
#include <imgui.h>

#include "port_cheats.h"
#include "port_menu_internal.hpp"

namespace menu {

void draw_story_section();                                              /* port_menu_story.cpp */
int story_script_op(const char* text, bool run, char* err, int errlen); /* port_menu_story.cpp: 1 = not one of its ops */

namespace {

int g_gold_amount = 100000;
int g_monster_level = 99;
int g_marshal_level = 99;

std::vector<PortCheatsMonster> g_roster;
std::vector<PortCheatsMarshal> g_marshals;
uint64_t g_list_ns;
bool g_list_dirty = true;

/* The two lists are rebuilt twice a second while the tab is up, and at once after an action. */
void refresh_lists()
{
    uint64_t now = SDL_GetTicksNS();

    if (!g_list_dirty && now - g_list_ns < 500000000ull) {
        return;
    }
    g_list_ns = now;
    g_list_dirty = false;
    {
        PortCheatsMonster tmp[200];
        int n = port_cheats_monster_list(tmp, 200);

        g_roster.assign(tmp, tmp + std::min(n, 200));
    }
    {
        PortCheatsMarshal tmp[16];
        int n = port_cheats_marshal_list(tmp, 16);

        g_marshals.assign(tmp, tmp + std::min(n, 16));
    }
}

void report()
{
    toast("%s", port_cheats_message());
    g_list_dirty = true;
}

} // namespace

void draw_cheats_tab()
{
    PortCheatsStatus st;
    bool on = port_cheats_enabled() != 0;
    float line = ImGui::GetFontSize();

    port_cheats_status(&st);
    refresh_lists();

    section("Cheats");
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("Cheats change your game's own data. Gold and levels are written into the game, so they are saved with it when you "
                        "save (a save made after using them keeps them). The switches here are for this run only: nothing on this page "
                        "is kept in the settings file, everything is off every time the game starts, and nothing happens until you "
                        "press a button or turn a switch on.");
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    if (ImGui::Checkbox("Enable cheats", &on)) {
        port_cheats_set_enabled(on);
        toast(on ? "Cheats are on for this run" : "Cheats are off");
    }
    tooltip("The master switch. While it is off every button and switch below does nothing; turning it off also turns the battle switches off.");

    if (!on) {
        ImGui::BeginDisabled();
    }

    /* ---- gold ------------------------------------------------------------------------------------------------ */
    section("Gold");
    ImGui::Text("You have %u gold.", st.gold);
    if (!st.data_ok) {
        ImGui::BeginDisabled();
    }
    row_label("Amount");
    ImGui::InputInt("##goldamount", &g_gold_amount, 1000, 100000);
    g_gold_amount = std::max(0, std::min(g_gold_amount, (int)PORT_CHEATS_GOLD_MAX));
    if (ImGui::Button("Set gold to this")) {
        port_cheats_gold_set((unsigned)g_gold_amount);
        report();
    }
    ImGui::SameLine();
    if (ImGui::Button("Add this")) {
        port_cheats_gold_add(g_gold_amount);
        report();
    }
    ImGui::SameLine();
    if (ImGui::Button("Max")) {
        g_gold_amount = (int)PORT_CHEATS_GOLD_MAX;
        port_cheats_gold_set(PORT_CHEATS_GOLD_MAX);
        report();
    }
    tooltip("The most the game shows is 9,999,999. Do not change the gold while a shop window is open: the shop counts from the amount it saw when it opened.");

    /* ---- monsters -------------------------------------------------------------------------------------------- */
    section("Monster levels");
    row_label("Level");
    ImGui::SliderInt("##monlevel", &g_monster_level, 1, 99);
    tooltip("The experience is set to the game's value for this level and the game's own level-up gives the stat growth of every level gained. A monster that is already at or above it is left alone: a level is never lowered.");
    if (ImGui::Button("Raise every monster I own")) {
        port_cheats_monster_level(PORT_CHEATS_ALL, 0, g_monster_level);
        report();
    }
    ImGui::SameLine();
    if (ImGui::Button("Raise the monsters in my teams")) {
        port_cheats_monster_level(PORT_CHEATS_TEAMS, 0, g_monster_level);
        report();
    }
    ImGui::TextDisabled("%d monsters owned, %d in teams. Or raise one:", st.owned, st.in_teams);
    if (ImGui::BeginChild("##monsters", ImVec2(0, line * 11.0f), ImGuiChildFlags_Borders)) {
        if (ImGui::BeginTable("##montable", 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
            ImGui::TableSetupColumn("Monster", ImGuiTableColumnFlags_WidthStretch, 3.0f);
            ImGui::TableSetupColumn("Lv", ImGuiTableColumnFlags_WidthFixed, line * 2.5f);
            ImGui::TableSetupColumn("HP", ImGuiTableColumnFlags_WidthFixed, line * 3.5f);
            ImGui::TableSetupColumn("ATK", ImGuiTableColumnFlags_WidthFixed, line * 3.5f);
            ImGui::TableSetupColumn("DEF", ImGuiTableColumnFlags_WidthFixed, line * 3.5f);
            ImGui::TableSetupColumn("##raise", ImGuiTableColumnFlags_WidthFixed, line * 6.0f);
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableHeadersRow();
            for (const PortCheatsMonster& m : g_roster) {
                char label[96];

                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                if (m.name[0] != '\0') {
                    snprintf(label, sizeof(label), "%s%s", m.name, m.in_team ? "  (team)" : "");
                } else {
                    snprintf(label, sizeof(label), "#%d (card %d)%s", m.id, m.card, m.in_team ? "  (team)" : "");
                }
                ImGui::TextUnformatted(label);
                ImGui::TableSetColumnIndex(1);
                ImGui::Text("%d", m.level);
                ImGui::TableSetColumnIndex(2);
                ImGui::Text("%d", m.hp);
                ImGui::TableSetColumnIndex(3);
                ImGui::Text("%d", m.atk);
                ImGui::TableSetColumnIndex(4);
                ImGui::Text("%d", m.def);
                ImGui::TableSetColumnIndex(5);
                snprintf(label, sizeof(label), "To level %d##m%d", g_monster_level, m.id);
                if (m.level >= g_monster_level) {
                    ImGui::BeginDisabled();
                }
                if (ImGui::SmallButton(label)) {
                    port_cheats_monster_level(PORT_CHEATS_ONE, m.id, g_monster_level);
                    report();
                }
                if (m.level >= g_monster_level) {
                    ImGui::EndDisabled();
                }
            }
            ImGui::EndTable();
        }
    }
    ImGui::EndChild();

    /* ---- marshals -------------------------------------------------------------------------------------------- */
    section("Marshal levels");
    row_label("Level");
    ImGui::SliderInt("##marlevel", &g_marshal_level, 1, 99);
    tooltip("The same for the marshals of the current story (the stat growth comes from the game's own routine). Marshals you have not unlocked are left alone.");
    if (ImGui::Button("Raise every unlocked marshal")) {
        port_cheats_marshal_level(PORT_CHEATS_ALL, 0, g_marshal_level);
        report();
    }
    ImGui::TextDisabled("%d unlocked in this story. Or raise one:", st.marshals);
    for (const PortCheatsMarshal& m : g_marshals) {
        char label[96];
        bool low = m.level >= g_marshal_level || !m.unlocked;

        if (m.name[0] != '\0') {
            snprintf(label, sizeof(label), "%s", m.name);
        } else {
            snprintf(label, sizeof(label), "Marshal %d", m.marshal);
        }
        ImGui::BulletText("%s  (level %d%s)", label, m.level, m.unlocked ? "" : ", locked");
        ImGui::SameLine();
        snprintf(label, sizeof(label), "To level %d##s%d", g_marshal_level, m.slot);
        if (low) {
            ImGui::BeginDisabled();
        }
        if (ImGui::SmallButton(label)) {
            port_cheats_marshal_level(PORT_CHEATS_ONE, m.slot, g_marshal_level);
            report();
        }
        if (low) {
            ImGui::EndDisabled();
        }
    }
    if (!st.data_ok) {
        ImGui::EndDisabled();
        ImGui::TextColored(accent(), "%s", st.why_not != nullptr ? st.why_not : "");
    }

    /* ---- battle ---------------------------------------------------------------------------------------------- */
    section("Battle");
    {
        bool inv = port_cheats_invincible() != 0;
        bool one = port_cheats_one_hit() != 0;
        PortCheatsStats stats;

        if (ImGui::Checkbox("Invincible: my monsters never lose hit points", &inv)) {
            port_cheats_set_invincible(inv);
        }
        tooltip("Hits, damage over time and the hit points a skill takes from your other monsters leave your side's hit points where they were. The game's own battle goes on as usual (hit animations, damage numbers).");
        if (ImGui::Checkbox("One-hit wins: the first hit defeats an enemy monster", &one)) {
            port_cheats_set_one_hit(one);
        }
        tooltip("Any hit that lands on an enemy monster leaves it with no hit points; the game's own defeat follows (rewards, score, animation). Damage over time does not count as a hit.");
        port_cheats_stats(&stats);
        ImGui::TextDisabled("This run: %llu hit point losses undone, %llu enemies defeated by a first hit.", stats.blocked, stats.one_hits);
    }

    draw_story_section(); /* mission select and story unlocks (port_menu_story.cpp) */

    if (!on) {
        ImGui::EndDisabled();
    }
    if (port_cheats_message()[0] != '\0') {
        ImGui::Spacing();
        ImGui::TextDisabled("Last action: %s", port_cheats_message());
    }
}

/* ---- --menu-script: cheat=<op> ----------------------------------------------------------------------------------------- */

namespace {

/* Splits "a:b:c" in place; returns the number of parts (at most 3). */
int split_colon(char* s, char* parts[3])
{
    int n = 0;

    while (n < 3) {
        parts[n++] = s;
        s = strchr(s, ':');
        if (s == nullptr) {
            break;
        }
        *s++ = '\0';
    }
    return n;
}

} // namespace

/*
 * The ops: on, off, invincible:<0|1>, onehit:<0|1>, gold_set:<n>, gold_add:<n>, monsters:<all|teams>:<level>, monster:<id>:<level>,
 * marshals:<all>:<level>, marshal:<slot>:<level>. Returns 0 when the text is valid (and, with run set, carried out), else -1 and a
 * message.
 */
int cheats_script_op(const char* text, bool run, char* err, int errlen)
{
    char buf[64];
    char* p[3];
    int n;
    const char* op;

    snprintf(buf, sizeof(buf), "%s", text);
    n = split_colon(buf, p);
    op = p[0];
    if (strcmp(op, "on") == 0 || strcmp(op, "off") == 0) {
        if (run) {
            port_cheats_set_enabled(op[1] == 'n');
        }
        return 0;
    }
    if ((strcmp(op, "invincible") == 0 || strcmp(op, "onehit") == 0) && n == 2) {
        if (run) {
            if (op[0] == 'i') {
                port_cheats_set_invincible(atoi(p[1]));
            } else {
                port_cheats_set_one_hit(atoi(p[1]));
            }
        }
        return 0;
    }
    if ((strcmp(op, "gold_set") == 0 || strcmp(op, "gold_add") == 0) && n == 2) {
        if (run) {
            if (op[5] == 's') {
                port_cheats_gold_set((unsigned)strtoul(p[1], nullptr, 10));
            } else {
                port_cheats_gold_add(atoi(p[1]));
            }
            toast("%s", port_cheats_message());
            g_list_dirty = true;
        }
        return 0;
    }
    if ((strcmp(op, "monsters") == 0 || strcmp(op, "marshals") == 0) && n == 3 && (strcmp(p[1], "all") == 0 || strcmp(p[1], "teams") == 0)) {
        if (run) {
            PortCheatsScope scope = strcmp(p[1], "all") == 0 ? PORT_CHEATS_ALL : PORT_CHEATS_TEAMS;

            if (op[1] == 'o') {
                port_cheats_monster_level(scope, 0, atoi(p[2]));
            } else {
                port_cheats_marshal_level(PORT_CHEATS_ALL, 0, atoi(p[2]));
            }
            toast("%s", port_cheats_message());
            g_list_dirty = true;
        }
        return 0;
    }
    if ((strcmp(op, "monster") == 0 || strcmp(op, "marshal") == 0) && n == 3) {
        if (run) {
            if (op[1] == 'o') {
                port_cheats_monster_level(PORT_CHEATS_ONE, atoi(p[1]), atoi(p[2]));
            } else {
                port_cheats_marshal_level(PORT_CHEATS_ONE, atoi(p[1]), atoi(p[2]));
            }
            toast("%s", port_cheats_message());
            g_list_dirty = true;
        }
        return 0;
    }
    {
        int r = story_script_op(text, run, err, errlen); /* story_offer:, story_cleared:, mission: (port_menu_story.cpp) */

        if (r <= 0) {
            return r;
        }
    }
    snprintf(err, (size_t)errlen,
             "menu script: unknown cheat '%s' (on, off, invincible:0|1, onehit:0|1, gold_set:N, gold_add:N, monsters:all|teams:LEVEL, "
             "monster:ID:LEVEL, marshals:all:LEVEL, marshal:SLOT:LEVEL)",
             text);
    return -1;
}

} // namespace menu

/* One cheat op from outside the menu (--autoplay's CHEAT line): the same text as --menu-script's cheat=<op>. */
extern "C" int port_menu_cheat_op(const char* text, char* err, int errlen)
{
    return menu::cheats_script_op(text, true, err, errlen);
}
