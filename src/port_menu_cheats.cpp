/*
 * The Cheats tab (docs/cheats.md): gold, monster and marshal levels, and the two battle switches. The logic is port_cheats.c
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
#include "port_monsters.h"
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
        std::vector<PortCheatsMonster> tmp(PORT_NEWMON_LAST + 1); /* every roster id (16-bit ids: up to MONSTER_CAP) */
        int n = port_cheats_monster_list(tmp.data(), (int)tmp.size());

        g_roster.assign(tmp.begin(), tmp.begin() + std::max(0, std::min(n, (int)tmp.size())));
    }
    {
        PortCheatsMarshal tmp[16];
        int n = port_cheats_marshal_list(tmp, 16);

        g_marshals.assign(tmp, tmp + std::min(n, 16));
    }
}

uint64_t g_world_ns; /* when the v2 lists were last built (0: rebuild now) */

void report()
{
    toast("%s", port_cheats_message());
    g_list_dirty = true;
    g_world_ns = 0;
}

/* ---- cheats v2: collection and map ------------------------------------------------------------------------------------ */

int g_give_level = 1;
int g_give_pick = 0;   /* index into g_all */
int g_card_pick = 0;
int g_card_count = 3;
std::vector<PortCheatsRosterEntry> g_all;
std::vector<PortCheatsStoryMarshal> g_story;
std::vector<std::string> g_skills;

void refresh_world()
{
    uint64_t now = SDL_GetTicksNS();

    if (g_world_ns != 0 && now - g_world_ns < 500000000ull) {
        return;
    }
    g_world_ns = now;
    {
        static PortCheatsRosterEntry tmp[256];
        int n = port_cheats_roster_list(tmp, 256);

        g_all.assign(tmp, tmp + std::min(n, 256));
    }
    {
        PortCheatsStoryMarshal tmp[16];
        int n = port_cheats_story_marshal_list(tmp, 16);

        g_story.assign(tmp, tmp + std::min(n, 16));
    }
    g_skills.clear();
    for (int i = 0; i < port_cheats_skill_count(); i++) {
        char name[48];

        port_cheats_skill_name(i, name, (int)sizeof(name));
        if (name[0] == '\0') {
            snprintf(name, sizeof(name), "Card %d", i);
        }
        g_skills.emplace_back(name);
    }
}

void monster_label(const PortCheatsRosterEntry& e, char* out, size_t size)
{
    if (e.name[0] != '\0') {
        snprintf(out, size, "%s%s", e.name, e.owned ? "  (have)" : "");
    } else {
        snprintf(out, size, "#%d (card %d)%s", e.id, e.card, e.owned ? "  (have)" : "");
    }
}

void draw_cheats_world()
{
    const char* why = nullptr;
    PortCheatsStatus st;

    port_cheats_status(&st);
    refresh_world();
    if (st.scene == 1 || st.scene == 2) {
        why = "Leave the Team Make Up screen first.";
    } else if (!st.data_ok) {
        why = st.why_not;
    }

    /* ---- monsters ---- */
    section("Give monsters");
    if (why != nullptr) {
        ImGui::BeginDisabled();
    }
    {
        char label[96];
        int owned = 0;

        for (const PortCheatsRosterEntry& e : g_all) {
            owned += e.owned != 0;
        }
        g_give_pick = std::max(0, std::min(g_give_pick, (int)g_all.size() - 1));
        row_label("Monster");
        if (!g_all.empty()) {
            monster_label(g_all[(size_t)g_give_pick], label, sizeof(label));
        } else {
            snprintf(label, sizeof(label), "-");
        }
        if (ImGui::BeginCombo("##givemon", label, ImGuiComboFlags_HeightLarge)) {
            for (size_t i = 0; i < g_all.size(); i++) {
                bool sel = (int)i == g_give_pick;

                monster_label(g_all[i], label, sizeof(label));
                if (ImGui::Selectable(label, sel)) {
                    g_give_pick = (int)i;
                }
                if (sel) {
                    ImGui::SetItemDefaultFocus();
                }
            }
            ImGui::EndCombo();
        }
        row_label("Level");
        ImGui::SliderInt("##givelevel", &g_give_level, 1, 99);
        tooltip("The level the monster joins at, as a mission's gift: its stats come from the game's own level-ups.");
        {
            bool have = !g_all.empty() && g_all[(size_t)g_give_pick].owned;

            if (have) {
                ImGui::BeginDisabled();
            }
            if (ImGui::Button("Give this monster") && !g_all.empty()) {
                port_cheats_give_monster(g_all[(size_t)g_give_pick].id, g_give_level);
                report();
            }
            if (have) {
                ImGui::EndDisabled();
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Give every monster I don't have")) {
            port_cheats_give_all_monsters(g_give_level);
            report();
        }
        tooltip("The roster holds one of each monster: a monster you have is never given again (that would reset it). New monsters are in no team: put them into one in Team Make Up.");
        ImGui::TextDisabled("You have %d of the %d monsters of the roster.", owned, (int)g_all.size());
    }

    /* ---- marshals ---- */
    section("Unlock marshals");
    if (g_story.empty()) {
        ImGui::TextDisabled("No story is in progress.");
    }
    {
        int locked = 0;

        for (const PortCheatsStoryMarshal& m : g_story) {
            locked += m.unlocked == 0;
        }
        if (locked == 0) {
            ImGui::BeginDisabled();
        }
        if (ImGui::Button("Unlock every marshal of this story")) {
            port_cheats_unlock_marshal(PORT_CHEATS_ALL, 0);
            report();
        }
        if (locked == 0) {
            ImGui::EndDisabled();
        }
        tooltip("Through the game's own unlock (the scripts' \"start unit\"): the marshal joins with the story's team for that slot. A monster of that team you already have in another team stays there.");
        for (const PortCheatsStoryMarshal& m : g_story) {
            char label[96];

            ImGui::BulletText("%s  (%s)", m.name[0] != '\0' ? m.name : "Marshal", m.unlocked ? "unlocked" : "locked");
            if (!m.unlocked) {
                ImGui::SameLine();
                snprintf(label, sizeof(label), "Unlock##u%d", m.slot);
                if (ImGui::SmallButton(label)) {
                    port_cheats_unlock_marshal(PORT_CHEATS_ONE, m.slot);
                    report();
                }
            }
        }
    }

    /* ---- skill cards ---- */
    section("Skill cards");
    {
        int held = port_cheats_cards_held();

        g_card_pick = std::max(0, std::min(g_card_pick, (int)g_skills.size() - 1));
        row_label("Card");
        if (ImGui::BeginCombo("##cardpick", g_skills.empty() ? "-" : g_skills[(size_t)g_card_pick].c_str(), ImGuiComboFlags_HeightLarge)) {
            for (size_t i = 0; i < g_skills.size(); i++) {
                bool sel = (int)i == g_card_pick;

                if (ImGui::Selectable(g_skills[i].c_str(), sel)) {
                    g_card_pick = (int)i;
                }
                if (sel) {
                    ImGui::SetItemDefaultFocus();
                }
            }
            ImGui::EndCombo();
        }
        row_label("Copies");
        ImGui::SliderInt("##cardcount", &g_card_count, 1, 99);
        if (ImGui::Button("Give these cards")) {
            port_cheats_give_card(g_card_pick, g_card_count);
            report();
        }
        ImGui::SameLine();
        if (ImGui::Button("Fill the stock with this card")) {
            port_cheats_fill_cards(g_card_pick);
            report();
        }
        tooltip("The game carries at most 512 cards (the trader shows \"/512\"). Cards go into the stock as a mission reward does.");
        ImGui::TextDisabled("%d of %d card places used.", held, PORT_CHEATS_CARD_SLOTS);
    }
    if (why != nullptr) {
        ImGui::EndDisabled();
        ImGui::TextColored(accent(), "%s", why);
    }

    /* ---- the map ---- */
    section("Map");
    {
        bool freeze = port_cheats_freeze_clock() != 0;
        static const char* const speed_n[3] = { "x1 (normal)", "x2", "x4" };
        static const int speed_v[3] = { 1, 2, 4 };
        int sp = port_cheats_move_speed();
        int is = sp == 4 ? 2 : (sp == 2 ? 1 : 0);
        const char* win_why = port_cheats_win_unavailable();
        PortCheatsStats2 s2;

        if (ImGui::Checkbox("Freeze the mission clock", &freeze)) {
            port_cheats_set_freeze_clock(freeze);
        }
        tooltip("The clock and the time limit stand still. On a minute that the mission's script waits for (an event at a set time, the time limit, midnight) the clock runs on to the next minute and then stops, so the event happens once as usual.");
        row_label("Team speed");
        if (ImGui::Combo("##movespeed", &is, speed_n, 3)) {
            port_cheats_set_move_speed(speed_v[is]);
        }
        tooltip("Your teams walk faster on the map. They still take the game's own steps: walls, other units and bases stop them as usual. Enemy units keep their speed.");
        if (win_why != nullptr) {
            ImGui::BeginDisabled();
        }
        if (ImGui::Button("Win the current mission now")) {
            port_cheats_win_now();
            report();
        }
        if (win_why != nullptr) {
            ImGui::EndDisabled();
        }
        tooltip("Runs the mission script's own victory: its closing dialogue, the reward gold and cards, the results and the step to the next mission. Only while the map is in play and no window is open.");
        if (win_why != nullptr && port_cheats_enabled()) {
            ImGui::TextDisabled("%s", win_why);
        }
        port_cheats_stats2(&s2);
        ImGui::TextDisabled("This run: clock held for %llu ticks (%llu ran on at an event minute), %llu win(s) started.", s2.clock_held,
                            s2.clock_ran_on, s2.wins);
    }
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
    if (port_cheats_locked()) {
        /* an online versus session holds the lock (port_cheats_lock): the switch stays off until it ends */
        ImGui::TextDisabled("Cheats are off: %s.", port_cheats_lock_reason());
        ImGui::BeginDisabled();
        ImGui::Checkbox("Enable cheats", &on);
        ImGui::EndDisabled();
    } else if (ImGui::Checkbox("Enable cheats", &on)) {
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

    draw_cheats_world();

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

        {
            static const int mine_v[3] = { 1, 2, 4 };
            static const char* const mine_n[3] = { "x1 (normal)", "x2", "x4" };
            static const int enemy_v[3] = { 100, 50, 0 };
            static const char* const enemy_n[3] = { "x1 (normal)", "x1/2", "x0 (no damage)" };
            static const char* const exp_n[3] = { "x1 (normal)", "x2", "x4" };
            int mine = port_cheats_damage_mine();
            int enemy = port_cheats_damage_enemy();
            int expm = port_cheats_exp_mult();
            int im = mine == 4 ? 2 : (mine == 2 ? 1 : 0);
            int ie = enemy == 0 ? 2 : (enemy == 50 ? 1 : 0);
            int ix = expm == 4 ? 2 : (expm == 2 ? 1 : 0);
            bool energy = port_cheats_infinite_energy() != 0;
            PortCheatsStats2 s2;

            row_label("My damage");
            if (ImGui::Combo("##dmgmine", &im, mine_n, 3)) {
                port_cheats_set_damage_mine(mine_v[im]);
            }
            tooltip("The hit points an enemy monster loses to a hit (attack, special attack or skill) are multiplied, down to 0. The game's own damage formula runs first; the damage number on the screen shows the game's value.");
            row_label("Enemy damage");
            if (ImGui::Combo("##dmgenemy", &ie, enemy_n, 3)) {
                port_cheats_set_damage_enemy(enemy_v[ie]);
            }
            tooltip("The hit points one of your monsters loses to a hit are multiplied by 1/2 or 0. Damage over time of a status and what your own skills cost are not hits.");
            if (ImGui::Checkbox("Infinite energy: my monsters' energy never runs out", &energy)) {
                port_cheats_set_infinite_energy(energy);
            }
            tooltip("Attacks (1), special attacks (2), skills, fleeing and the enemy's energy drain leave your monsters' energy where it was.");
            row_label("Experience");
            if (ImGui::Combo("##expmult", &ix, exp_n, 3)) {
                port_cheats_set_exp_mult(mine_v[ix]);
            }
            tooltip("Every experience gain a battle hands out to your monsters and your marshal is multiplied before the result windows run the game's own level-ups.");
            port_cheats_stats2(&s2);
            ImGui::TextDisabled("This run: %llu hits scaled, %llu energy losses undone, %llu experience gains multiplied.", s2.dmg_scaled,
                                s2.energy_kept, s2.exp_scaled);
        }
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
 * marshals:<all>:<level>, marshal:<slot>:<level>; v2: give_monster:<id>:<level>, give_all:<level>, unlock:<slot|all>,
 * give_card:<id>:<count>, fill_cards:<id>, win_now, freeze_clock:<0|1>, move_speed:<1|2|4>, dmg_mine:<1|2|4>, dmg_enemy:<100|50|0>,
 * energy:<0|1>, exp_mult:<1|2|4>. Returns 0 when the text is valid (and, with run set, carried out), else -1 and a message.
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
    /* cheats v2 */
    {
        struct Switch {
            const char* name;
            void (*set)(int);
        };
        static const Switch switches[] = {
            { "freeze_clock", port_cheats_set_freeze_clock }, { "move_speed", port_cheats_set_move_speed },
            { "dmg_mine", port_cheats_set_damage_mine },      { "dmg_enemy", port_cheats_set_damage_enemy },
            { "energy", port_cheats_set_infinite_energy },    { "exp_mult", port_cheats_set_exp_mult },
        };

        for (const Switch& s : switches) {
            if (strcmp(op, s.name) == 0 && n == 2) {
                if (run) {
                    s.set(atoi(p[1]));
                }
                return 0;
            }
        }
    }
    if ((strcmp(op, "give_monster") == 0 && n == 3) || (strcmp(op, "give_all") == 0 && n == 2) || (strcmp(op, "unlock") == 0 && n == 2)
        || (strcmp(op, "give_card") == 0 && n == 3) || (strcmp(op, "fill_cards") == 0 && n == 2) || (strcmp(op, "win_now") == 0 && n == 1)) {
        if (run) {
            if (strcmp(op, "give_monster") == 0) {
                port_cheats_give_monster(atoi(p[1]), atoi(p[2]));
            } else if (strcmp(op, "give_all") == 0) {
                port_cheats_give_all_monsters(atoi(p[1]));
            } else if (strcmp(op, "unlock") == 0) {
                if (strcmp(p[1], "all") == 0) {
                    port_cheats_unlock_marshal(PORT_CHEATS_ALL, 0);
                } else {
                    port_cheats_unlock_marshal(PORT_CHEATS_ONE, atoi(p[1]));
                }
            } else if (strcmp(op, "give_card") == 0) {
                port_cheats_give_card(atoi(p[1]), atoi(p[2]));
            } else if (strcmp(op, "fill_cards") == 0) {
                port_cheats_fill_cards(atoi(p[1]));
            } else {
                port_cheats_win_now();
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
             "monster:ID:LEVEL, marshals:all:LEVEL, marshal:SLOT:LEVEL, give_monster:ID:LEVEL, give_all:LEVEL, unlock:SLOT|all, "
             "give_card:ID:COUNT, fill_cards:ID, win_now, freeze_clock:0|1, move_speed:1|2|4, dmg_mine:1|2|4, dmg_enemy:100|50|0, "
             "energy:0|1, exp_mult:1|2|4)",
             text);
    return -1;
}

} // namespace menu

/* One cheat op from outside the menu (--autoplay's CHEAT line): the same text as --menu-script's cheat=<op>. */
extern "C" int port_menu_cheat_op(const char* text, char* err, int errlen)
{
    return menu::cheats_script_op(text, true, err, errlen);
}
