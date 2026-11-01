/*
 * Self test of the mission select and the story unlocks (port_mission_select.c, port/docs/mission-select.md). Runs on the live
 * GameData, title state, scene number and random state and puts them all back. Needs the disc (the mission scripts).
 */
#include "port_mission_select.h"

#include <stdio.h>
#include <string.h>

#include <game/card_data.h>
#include <game/game.h>
#include <game/save.h>
#include <game/title.h>

#include "port_cheats.h"

extern u32* HSD_RandSeedPtr;
extern TitleState title_state;

static int failures;

static void check(int ok, const char* what)
{
    printf("[selftest] %s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) {
        failures++;
    }
}

static GameData g_saved_game;
static TitleState g_saved_title;
static s8 g_saved_scene;
static u32 g_saved_seed;

static int owned(int id)
{
    return monster_is_owned(SIDE_PLAYER, id) != 0;
}

static int unlocked(int slot)
{
    return marshal_is_unlocked(SIDE_PLAYER, slot) != 0;
}

static int level_of(int id)
{
    return exp_to_level(roster_get(SIDE_PLAYER, id)->exp);
}

static PortMissionPlan plan(int story, int mission, int level, int rewards)
{
    PortMissionPlan p;

    p.story = story;
    p.mission = mission;
    p.cleared = PORT_MS_CLEARED_AUTO;
    p.rewards = rewards;
    p.level = level;
    p.side_events = 1;
    return p;
}

int port_selftest_missionsel(void)
{
    PortMissionReport rep;
    PortMissionPlan p;
    char text[128];
    char err[200];
    int story;
    int m;
    int i;
    int ok;

    failures = 0;
    memcpy(&g_saved_game, &g_game, sizeof(GameData));
    memcpy(&g_saved_title, &title_state, sizeof(TitleState));
    g_saved_scene = g_sys.cur_scene;
    g_saved_seed = *HSD_RandSeedPtr;

    check(port_ms_mission_count(0) == 22 && port_ms_mission_count(1) == 21 && port_ms_mission_count(2) == 10 && port_ms_mission_count(3) == 0,
          "missionsel: 22, 21 and 10 missions");
    port_ms_mission_name(0, 0, text, sizeof(text));
    printf("[selftest] missionsel: y01 is \"%s\"\n", text);
    check(strncmp(text, "y01: ", 5) == 0 && strstr(text, "MAKHAD") != NULL, "missionsel: y01's name is its first win condition (\"... free MAKHAD.\")");

    /* the first mission: exactly a new game of the story */
    p = plan(0, 0, PORT_MS_LEVEL_KEEP, 1);
    ok = port_ms_build(&p, &rep);
    check(ok && rep.missions_replayed == 0 && game_get_story() == 0 && game_get_mission() == 0 && game_get_gold() == 1000 && game_get_story_clear() == 0,
          "missionsel: y01 = NEW GAME (story 0, mission 0, 1000 gold, no story cleared)");
    check(unlocked(0) && rep.marshals == 1 && game_get_flags() == 0, "missionsel: y01: only start unit 0 unlocked, flags 0 (the hub's first entry)");

    /* y02: what y01 gives. Its hub part gives start units 0, 8 and 9, its win block Blackland Fire Dragon (0x04), its ambush Silver Fang
     * (0x49, a side event: included); its rewards are 1200 gold (node 7's byte 120 x 10) and Monster Reborn, Blue Medicine twice. */
    p = plan(0, 1, PORT_MS_LEVEL_KEEP, 1);
    ok = port_ms_build(&p, &rep);
    printf("[selftest] missionsel: y02 replayed=%d gifts=%d removals=%d loss=%d no_win=%d forced=%d owned=%d marshals=%d gold=%u cards=%d\n",
           rep.missions_replayed, rep.gifts, rep.removals, rep.loss_blocks, rep.no_win, rep.forced_units, rep.owned, rep.marshals, rep.gold, rep.cards);
    check(ok && rep.missions_replayed == 1 && game_get_mission() == 1, "missionsel: y02: one mission replayed, mission 1");
    check(unlocked(0) && unlocked(8) && unlocked(9) && rep.marshals == 3, "missionsel: y02: y01's start units 0, 8, 9 unlocked (3 marshals)");
    check(owned(0x04), "missionsel: y02: Blackland Fire Dragon given by y01's win block");
    check(owned(0x49), "missionsel: y02: Silver Fang given by y01's ambush block");
    check(rep.loss_blocks > 0 && rep.no_win == 0, "missionsel: y02: y01's loss blocks left out, its win block found");
    check(game_get_gold() == 1000 + 1200, "missionsel: y02: gold = 1000 + y01's prize of 1200");
    {
        int reborn = 0;
        int blue = 0;

        for (i = 0; i < 0x200; i++) {
            reborn += skill_card_get(i) == 0x1B;
            blue += skill_card_get(i) == 0x11;
        }
        check(reborn >= 1 && blue >= 2, "missionsel: y02: y01's reward cards (Monster Reborn, Blue Medicine x2) held");
    }
    p.rewards = 0;
    port_ms_build(&p, &rep);
    check(game_get_gold() == 1000, "missionsel: rewards off: 1000 gold");

    /* y08: y07's hub part takes Joey (slot 1) and Mai (slot 4) away; its blocks give them back; its loss block would take them again */
    p = plan(0, 7, PORT_MS_LEVEL_KEEP, 1);
    ok = port_ms_build(&p, &rep);
    check(ok && unlocked(1) && unlocked(4), "missionsel: y08: Joey and Mai back after y07 (its loss block left out)");

    /* levels */
    p = plan(0, 10, PORT_MS_LEVEL_AUTO, 1);
    ok = port_ms_build(&p, &rep);
    {
        int low = 0;
        int n = 0;

        MON_FOR_ROSTER(i) {
            if (owned(i)) {
                n++;
                low += level_of(i) < rep.level;
            }
        }
        printf("[selftest] missionsel: y11 auto level %d, %d owned\n", rep.level, n);
        check(ok && rep.level == port_ms_auto_level(0, 10, 0) && rep.level > 1 && n > 0 && low == 0, "missionsel: y11: every owned monster raised to the auto level");
    }
    p = plan(0, 10, 45, 1);
    port_ms_build(&p, &rep);
    check(rep.level == 45, "missionsel: a fixed level");

    /* Joey: the natural playthrough has Yugi's and Seto's stories cleared */
    p = plan(2, 0, PORT_MS_LEVEL_KEEP, 1);
    ok = port_ms_build(&p, &rep);
    check(ok && game_get_story() == 2 && game_get_story_clear() == 3 && unlocked(0), "missionsel: j01: story 2, Yugi and Seto cleared, start unit 0");
    check(port_ms_auto_level(2, 0, 3) == port_ms_auto_level(2, 0, 0) + 60, "missionsel: +30 enemy levels per cleared story");
    p.cleared = 0;
    port_ms_build(&p, &rep);
    check(game_get_story_clear() == 0 && game_get_story() == 2, "missionsel: j01 as a first playthrough");

    /* every mission of every story builds, deploys its required units and leaves a consistent army (the survey lines compare with a real
     * run: port/docs/mission-select.md) */
    {
        int bad = 0;
        int forced = 0;
        int no_win = 0;

        for (story = 0; story < 3; story++) {
            for (m = 0; m < port_ms_mission_count(story); m++) {
                u16 mask;
                int deployed_ok = 1;

                p = plan(story, m, PORT_MS_LEVEL_KEEP, 1);
                if (!port_ms_build(&p, &rep)) {
                    bad++;
                    continue;
                }
                mask = mission_get_required_mask();
                for (i = 0; i < 10; i++) {
                    if ((mask & (1 << i)) && unlocked(i) && marshal_get_army_slot(SIDE_PLAYER, i) >= 8) {
                        deployed_ok = 0;
                    }
                }
                bad += !deployed_ok || rep.missions_replayed != m || game_get_mission() != m || game_get_story() != story;
                forced += rep.forced_units;
                no_win += rep.no_win;
                {
                    PortMissionReport main_only;
                    PortMissionPlan q = p;

                    q.side_events = 0;
                    port_ms_build(&q, &main_only);
                    printf("[missionsel] survey %c%02d replayed=%d gifts=%d removals=%d loss=%d no_win=%d forced=%d owned=%d (story path only %d) "
                           "marshals=%d deployed=%d gold=%u cards=%d\n",
                           "ysj"[story], m + 1, rep.missions_replayed, rep.gifts, rep.removals, rep.loss_blocks, rep.no_win, rep.forced_units, rep.owned,
                           main_only.owned, rep.marshals, rep.deployed, rep.gold, rep.cards);
                }
            }
        }
        printf("[selftest] missionsel: %d required unit(s) unlocked by the debug rule, %d mission(s) without a win block found\n", forced, no_win);
        check(bad == 0, "missionsel: all 53 missions build, with their unlocked required units deployed");
        check(no_win == 0, "missionsel: every replayed mission ends in a victory block (Y13's needs Mai's meeting first)");
        check(forced == 0, "missionsel: every required unit is unlocked by the replay or the mission's own hub part");
    }

    /* the text form */
    check(port_ms_request_text("y05", err, sizeof(err)) && port_ms_pending(), "missionsel: --start-mission y05 queued");
    port_ms_cancel();
    check(port_ms_request_text("2:21,levels=keep,rewards=0,cleared=1", err, sizeof(err)), "missionsel: --start-mission 2:21 with options");
    port_ms_cancel();
    check(!port_ms_request_text("s22", err, sizeof(err)) && !port_ms_request_text("j11", err, sizeof(err)) && !port_ms_request_text("y5,bogus=1", err, sizeof(err)),
          "missionsel: s22, j11 and an unknown option refused");
    check(port_ms_request_text("y05,map=1", err, sizeof(err)) && port_ms_pending() && !port_ms_request_text("y05,map=2", err, sizeof(err)),
          "missionsel: --start-mission y05,map=1 queued, map=2 refused");
    port_ms_cancel();
    /* --start-battle: the arena must hold a battle in the live table (no mods in the self test: 0..18 only) */
    check(port_ms_battle_request_text("3,time=night,mission=s02,levels=keep,enemy=1", err, sizeof(err)) && port_ms_battle_pending(),
          "missionsel: --start-battle 3 with every option queued");
    port_ms_cancel();
    check(!port_ms_battle_pending() && port_ms_battle_request_text("18", err, sizeof(err)), "missionsel: cancel drops a battle; arena 18 accepted");
    port_ms_cancel();
    check(!port_ms_battle_request_text("19", err, sizeof(err)) && !port_ms_battle_request_text("20", err, sizeof(err)) &&
              !port_ms_battle_request_text("50", err, sizeof(err)) && !port_ms_battle_request_text("x", err, sizeof(err)) &&
              !port_ms_battle_request_text("3,time=noon", err, sizeof(err)) && !port_ms_battle_request_text("3,mission=j11", err, sizeof(err)) &&
              !port_ms_battle_request_text("3,enemy=8", err, sizeof(err)) && !port_ms_battle_pending(),
          "missionsel: --start-battle refuses arena 19 (it hangs), an undefined 20, 50, a non-number, a bad time, mission or enemy");
    port_cheats_set_enabled(0);
    p = plan(0, 3, PORT_MS_LEVEL_KEEP, 1);
    check(!port_ms_request(&p, 0) && !port_ms_pending(), "missionsel: the menu's request needs the cheats' master switch");

    /* the hero select: the flag is raised only while it is up, and put back when it is left */
    g_sys.cur_scene = SCENE_TITLE;
    game_set_story_clear(0);
    port_cheats_set_enabled(1);
    port_story_set_offer_all(1);
    title_state.state = 14;
    port_ms_frame(0);
    check((game_get_story_clear() & 3) == 3, "missionsel: hero select up: Yugi's and Seto's bits raised (Joey offered)");
    title_state.state = 15;
    port_ms_frame(1);
    check(game_get_story_clear() == 0, "missionsel: hero select left: the flag is back to 0");
    game_set_story_clear(4);
    title_state.state = 14;
    port_ms_frame(2);
    port_story_set_offer_all(0);
    port_ms_frame(3);
    check(game_get_story_clear() == 4, "missionsel: switch turned off on the hero select: a saved value (Joey cleared) is put back");
    title_state.state = 4;
    check(port_story_set_cleared(3) && game_get_story_clear() == 3, "missionsel: cleared stories written on the title");

    port_cheats_set_enabled(0);
    port_ms_cancel();
    memcpy(&g_game, &g_saved_game, sizeof(GameData));
    memcpy(&title_state, &g_saved_title, sizeof(TitleState));
    g_sys.cur_scene = g_saved_scene;
    *HSD_RandSeedPtr = g_saved_seed;
    printf("[selftest] missionsel: %d failure(s)\n", failures);
    return failures;
}
