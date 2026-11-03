/*
 * The Cheats tab's "Story" section (docs/mission-select.md): unlock the third hero, mark stories as cleared, and start any mission
 * of any story. The logic is port_mission_select.c; this file is the page and the cheat ops (--menu-script cheat=..., --autoplay's CHEAT
 * line) that drive it in tests. It is drawn inside the Cheats tab, under its master switch. Nothing here is a setting.
 */
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <imgui.h>

#include "port_cheats.h"
#include "port_menu_internal.hpp"
#include "port_mission_select.h"

namespace menu {

namespace {

int g_story = 0;
int g_mission = 0;
int g_level_mode = 0; /* 0 auto, 1 keep, 2 fixed */
int g_level = 30;
bool g_rewards = true;
bool g_side = true;
int g_playthrough = 0; /* 0 automatic, 1 a first playthrough (no story cleared), 2 every other story cleared */

const char* const k_stories[3] = { "Yugi", "Seto", "Joey" };

int plan_cleared()
{
    switch (g_playthrough) {
    case 1:
        return 0;
    case 2:
        return 7 & ~(1 << g_story);
    default:
        return PORT_MS_CLEARED_AUTO;
    }
}

} // namespace

void draw_story_section()
{
    char name[96];
    int count;
    int cleared = port_story_cleared();
    const char* why = port_ms_unavailable();

    section("Story");
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("Seto's story can always be picked at NEW GAME; the game offers Joey's only after Yugi's and Seto's are cleared. "
                        "Starting a mission here replaces the game in progress (save it first if you want to keep it).");
    ImGui::PopTextWrapPos();
    {
        bool offer = port_story_offer_all() != 0;

        if (menu::checkbox("Offer all three heroes at the hero select", &offer)) {
            port_story_set_offer_all(offer);
        }
        tooltip("While the hero select of the title is up, the game's flag for \"Yugi's and Seto's stories cleared\" is raised so that it "
                "lists Joey too; it is put back the moment you leave the screen, so nothing of it is saved. A NEW GAME started this way is a "
                "first playthrough of the hero you pick. This run only.");
    }

    ImGui::Text("Cleared stories in this game:");
    for (int i = 0; i < 3; i++) {
        bool on = (cleared >> i) & 1;

        ImGui::SameLine();
        if (menu::checkbox(k_stories[i], &on)) {
            port_story_set_cleared(on ? (cleared | (1 << i)) : (cleared & ~(1 << i)));
            toast("%s", port_ms_message());
        }
    }
    tooltip("The game's own record of finished stories (what a story's ending writes, saved with the game). Each cleared story adds 30 "
            "levels to every enemy army, makes the missions use their later-playthrough versions (stronger squads, the super bosses of the "
            "last missions), and with Yugi and Seto both cleared the title's hero select offers Joey after LOAD GAME.");

    ImGui::Spacing();
    row_label("Story");
    if (menu::combo("##msstory", &g_story, k_stories, 3)) {
        g_mission = 0;
    }
    count = port_ms_mission_count(g_story);
    g_mission = std::max(0, std::min(g_mission, count - 1));
    port_ms_mission_name(g_story, g_mission, name, sizeof(name));
    row_label("Mission");
    if (menu::begin_combo("##msmission", name)) {
        for (int m = 0; m < count; m++) {
            char item[96];

            port_ms_mission_name(g_story, m, item, sizeof(item));
            if (menu::combo_item(item, m == g_mission)) {
                g_mission = m;
            }
        }
        ImGui::EndCombo();
    }
    g_mission = menu::combo_step(g_mission, count);
    {
        static const char* const k_play[3] = { "Automatic", "First playthrough", "The other stories cleared" };

        row_label("Playthrough");
        menu::combo("##msplay", &g_playthrough, k_play, 3);
        tooltip("Automatic: none cleared for Yugi and Seto, Yugi and Seto cleared for Joey (the only way the game reaches Joey's story). "
                "With stories cleared the game is set up like a further hero started from a save: +30 enemy levels per cleared story.");
    }
    {
        static const char* const k_lv[3] = { "Match the mission's enemies", "As the story gives them", "Fixed level" };

        row_label("Army level");
        menu::combo("##mslevel", &g_level_mode, k_lv, 3);
        if (g_level_mode == 2) {
            row_label("Level");
            menu::slider_int("##mslevelv", &g_level, 1, 99);
        } else if (g_level_mode == 0) {
            ImGui::SameLine();
            ImGui::TextDisabled("(level %d)", port_ms_auto_level(g_story, g_mission, plan_cleared() == PORT_MS_CLEARED_AUTO
                                                                                        ? (g_story == 2 ? 3 : 0)
                                                                                        : plan_cleared()));
        }
        tooltip("The levels a real run earns in its battles cannot be rebuilt. \"Match\" raises every monster and marshal you have to the "
                "average level of the mission's enemy monsters, through the game's own level-up (as the level cheats do). Levels are never lowered.");
    }
    menu::checkbox("Give the skipped missions' rewards (prize money and skill cards)", &g_rewards);
    tooltip("Each won mission pays its prize money (less a little for the army's strength, which is not known here) and up to three skill "
            "cards. Off: you start with the 1000 gold and the cards of a new game, plus the cards the scripts give.");
    menu::checkbox("Give the monsters of the skipped missions' side events", &g_side);
    tooltip("Many missions give a monster for something you may or may not do on the way (beat an ambush, visit a place). On: as if you "
            "had done all of them. Off: only the monsters of the story's own path (the briefings, the set-up and the victory). Marshals, "
            "skill cards and the monsters the story takes away always count.");

    if (why != nullptr) {
        ImGui::BeginDisabled();
    }
    snprintf(name, sizeof(name), "Start mission %c%02d", "ysj"[g_story], g_mission + 1);
    if (ImGui::Button(name)) {
        PortMissionPlan p;

        p.story = g_story;
        p.mission = g_mission;
        p.cleared = plan_cleared();
        p.rewards = g_rewards ? 1 : 0;
        p.level = g_level_mode == 0 ? PORT_MS_LEVEL_AUTO : g_level_mode == 1 ? PORT_MS_LEVEL_KEEP : g_level;
        p.side_events = g_side ? 1 : 0;
        port_ms_request(&p, 0);
        toast("%s", port_ms_message());
    }
    if (why != nullptr) {
        ImGui::EndDisabled();
        ImGui::TextColored(menu::note_colour(), "%s", why);
    }
    tooltip("Builds the state the earlier missions of the story leave (the monsters and marshals their scripts give and take away, in "
            "order), then starts the mission's world map the way a new game starts the first one. Levels, gold and purchases cannot "
            "be rebuilt: the options above choose how they are filled in.");
    if (port_ms_pending()) {
        menu::flow("Cancel");
        if (ImGui::Button("Cancel")) {
            port_ms_cancel();
        }
    }
    if (port_ms_message()[0] != '\0') {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextDisabled("%s", port_ms_message());
        ImGui::PopTextWrapPos();
    }
}

/*
 * The cheat ops of this section: story_offer:0|1, story_cleared:N (bits), mission:<spec> (as --start-mission: y05, s12,levels=keep, ...).
 * Returns 0 when the op is one of these (and, with run set, done), 1 when it is not one of ours, -1 on a bad argument.
 */
int story_script_op(const char* text, bool run, char* err, int errlen)
{
    if (strncmp(text, "story_offer:", 12) == 0) {
        if (run) {
            port_story_set_offer_all(atoi(text + 12));
        }
        return 0;
    }
    if (strncmp(text, "story_cleared:", 14) == 0) {
        if (run) {
            port_story_set_cleared(atoi(text + 14));
            toast("%s", port_ms_message());
        }
        return 0;
    }
    if (strncmp(text, "mission:", 8) == 0) {
        if (!run) {
            return 0;
        }
        /* a script runs with the master switch as the script left it: queue as from the menu */
        if (!port_cheats_enabled()) {
            snprintf(err, (size_t)errlen, "cheat mission: cheats are off");
            return -1;
        }
        return port_ms_request_text(text + 8, err, errlen) ? 0 : -1;
    }
    return 1;
}

} // namespace menu
