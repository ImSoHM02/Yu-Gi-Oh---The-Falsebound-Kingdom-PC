/*
 * Self tests of the versus core (port_versus.h, docs/versus-core.md).
 *
 *   port_selftest_versus_records  in --selftest: the session file parser and writer, the validator, the toggles, the series scoring, the
 *                                 seed derivation, the team build (on the live GameData, put back) and the MSL generator. Fast.
 *   --selftest-versus             the determinism soak: an AI-against-AI best of 3 from one seed with every round from the same random
 *                                 states, run unpaced in the real loop. Round 2 must repeat round 1 tick for tick (the per-round reset),
 *                                 and round 1's logic hash at fixed ticks must equal the stored values below (the retail disc, no mods).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <game/battle.h>
#include <game/battle_types.h>
#include <game/card_data.h>
#include <game/game.h>
#include <game/marshal.h>
#include <game/save.h>

#include "port_dol_data.h"
#include "port_game_rand.h"
#include "port_state_hash.h"
#include "port_time.h"
#include "port_versus.h"
#include "port_vs_cam.h"
#include "port_vs_view.h"
#include "port_settings.h"

#include <dolphin/pad.h>
#include <math.h>

extern u32* HSD_RandSeedPtr;

static int failures;

static void check(int ok, const char* what)
{
    printf("[selftest] %s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) {
        failures++;
    }
}

static const char k_session[] = "# a test session\n"
                                "version = 1\n"
                                "seed = 0xC0FFEE01\n"
                                "format = best_of 3\n"
                                "levels = cap 50\n"
                                "gods = off\n"
                                "fusions = off\n"
                                "cards = 2\n"
                                "draw_replays = 1\n"
                                "changes = loser\n"
                                "arena = 3, 5,7\n"
                                "arena_order = rotate\n"
                                "time = evening\n"
                                "stalemate_cap = 40\n"
                                "turn_time = 60\n"
                                "at_end = title\n"
                                "\n"
                                "[player.1]\n"
                                "name = Yugi\n"
                                "controller = human\n"
                                "team = 1@30; 1@30+5+7, 8@30, 3@30\n"
                                "[player.2]\n"
                                "name = Kaiba\n"
                                "controller = remote\n"
                                "hide_menu = on\n"
                                "team = 2@25; 4@30, 5@20+9, 6@30\n";

static int expect_error(const char* text, const char* needle)
{
    PortVsSession s;
    char err[300];

    err[0] = '\0';
    return !port_vs_session_parse(text, &s, err, sizeof(err)) && strstr(err, needle) != NULL;
}

static int team_ok(const PortVsRules* r, const char* team)
{
    PortVsTeam t;
    char err[300];
    int ok;

    err[0] = '\0';
    ok = port_vs_team_parse(team, &t, err, sizeof(err)) && port_vs_team_validate(r, &t, err, sizeof(err));
    if (!ok) {
        printf("[selftest]   (team '%s': %s)\n", team, err);
    }
    return ok;
}

static void records(void)
{
    PortVsSession s;
    PortVsSession back;
    char err[300];
    char text[PORT_VS_TEXT_MAX];
    int n;

    err[0] = '\0';
    check(port_vs_session_parse(k_session, &s, err, sizeof(err)), "versus: the test session file parses");
    check(s.seed == 0xC0FFEE01u && s.rules.format == PORT_VS_BEST_OF && s.rules.count == 3 && s.rules.levels == PORT_VS_LEVELS_CAP &&
              s.rules.level == 50 && s.rules.cards == 2 && s.rules.changes == PORT_VS_CHANGE_LOSER && s.rules.arena_count == 3 &&
              s.rules.arena[1] == 5 && s.rules.time == 1 && s.rules.stalemate_cap == 40 && s.rules.turn_time == 60 &&
              s.at_end == PORT_VS_END_TITLE && s.round_reset == 1,
          "versus: the rules read back");
    check(strcmp(s.player[0].name, "Yugi") == 0 && s.player[0].controller == PORT_VS_HUMAN && s.player[1].controller == PORT_VS_REMOTE &&
              s.player[1].hide_menu == 1 && s.player[0].team.marshal == 1 && s.player[0].team.marshal_level == 30 &&
              s.player[0].team.monster[0].id == 1 && s.player[0].team.monster[0].card[0] == 5 && s.player[0].team.monster[0].card[1] == 7 &&
              s.player[0].team.monster[0].card[2] == 0xFF && s.player[1].team.monster[1].level == 20 && s.player[1].team.monster[1].card[0] == 9,
          "versus: the players and teams read back");
    n = port_vs_session_write(&s, text, sizeof(text));
    check(n > 0 && port_vs_session_parse(text, &back, err, sizeof(err)) && memcmp(&s, &back, sizeof(s)) == 0,
          "versus: the written session parses back to the same record");
    err[0] = '\0';
    check(port_vs_session_validate(&s, err, sizeof(err)), "versus: the test session validates");
    if (err[0] != '\0') {
        printf("[selftest]   (%s)\n", err);
    }
    check(expect_error("seed = 1\nsize = 3\n", "line 2: unknown key 'size'"), "versus: an unknown key is refused with its line");
    check(expect_error("format = best_of\n", "format"), "versus: best_of needs its count");
    check(expect_error("[player.3]\n", "unknown section"), "versus: only two players");
    check(expect_error("[player.1]\nteam = 1@30; 1@30, 8@30\n", "three monsters"), "versus: a team has three monsters");
    check(expect_error("[player.1]\nteam = 1@30; 1@30+1+2+3+4, 8@30, 3@30\n", "monster 1"), "versus: at most three cards in the text");
    check(expect_error("arena = 1,2,3,4,5,6,7,8,9\n", "arena"), "versus: at most eight arenas");
}

static void validator(void)
{
    PortVsRules r;
    PortVsSession d;
    uint16_t fus[16];
    int nf = port_vs_fusion_ids(fus, 16);
    int never = -1;
    int i;
    char t[120];

    port_vs_session_default(&d);
    r = d.rules;
    for (i = 0; i < SKILL_COUNT; i++) {
        const SkillDef* sk = skill_def_get(i);

        if (sk != NULL && (sk->req_level == 0 || sk->category == 3)) {
            never = i;
            break;
        }
    }
    check(team_ok(&r, "1@30; 1@30+5+7+9, 3@30, 4@30"), "versus: a team with a marshal, three monsters and three cards validates");
    check(!team_ok(&r, "255@30; 1@30, 8@30, 3@30") && !team_ok(&r, "57@30; 1@30, 8@30, 3@30"), "versus: a team needs a marshal (0..0x38)");
    check(!team_ok(&r, "1@30; 1@30, 1@30, 3@30"), "versus: a monster is in a team once");
    check(!team_ok(&r, "1@0; 1@30, 8@30, 3@30") && !team_ok(&r, "1@30; 1@100, 8@30, 3@30"), "versus: levels are 1..99");
    check(!team_ok(&r, "1@30; 177@30, 8@30, 3@30") && !team_ok(&r, "1@30; 5000@30, 8@30, 3@30"),
          "versus: model-only ids (0xB1) and undefined new ids are refused");
    check(!team_ok(&r, "1@30; 161@30, 8@30, 3@30"), "versus: the Gods are off by default (0xA1)");
    r.gods = 1;
    check(team_ok(&r, "1@30; 161@30, 162@30, 163@30"), "versus: the Gods toggle lets 0xA1-0xA3 in");
    check(nf == 12, "versus: the disc's combination tables give twelve results");
    for (i = 0; i < nf; i++) {
        if (port_vs_is_god(fus[i]) || !MON_IS_ROSTER(fus[i])) {
            break;
        }
    }
    check(nf > 0 && i == nf, "versus: every combination result is a roster monster and no God");
    if (nf > 0) {
        snprintf(t, sizeof(t), "1@30; %d@30, %d@30, %d@30", fus[0], fus[0] == 40 ? 41 : 40, fus[0] == 42 ? 43 : 42);
        check(!team_ok(&r, t), "versus: combination results are off by default");
        r.fusions = 1;
        check(team_ok(&r, t), "versus: the fusion toggle lets them in");
    }
    r.cards = 1;
    check(!team_ok(&r, "1@30; 1@30+5+7, 8@30, 3@30") && team_ok(&r, "1@30; 1@30+5, 8@30+7, 3@30"), "versus: the card limit per monster");
    if (never >= 0) {
        snprintf(t, sizeof(t), "1@30; 1@30+%d, 8@30, 3@30", never);
        check(!team_ok(&r, t), "versus: a map-use card (category 3, the --DUMMY-- entries) is refused");
    }
    r.levels = PORT_VS_LEVELS_FIXED;
    r.level = 30;
    check(team_ok(&r, "1@30; 1@30, 8@30, 3@30") && !team_ok(&r, "1@31; 1@30, 8@30, 3@30") && !team_ok(&r, "1@30; 1@30, 8@29, 3@30"),
          "versus: fixed levels apply to the monsters and the marshal");
    r.levels = PORT_VS_LEVELS_CAP;
    check(team_ok(&r, "1@5; 1@30, 8@1, 3@30") && !team_ok(&r, "1@30; 1@31, 8@30, 3@30"), "versus: the level cap");
    r = d.rules;
    r.arena[0] = 60;
    check(!port_vs_rules_validate(&r, t, sizeof(t)), "versus: an arena that does not exist is refused");
}

static PortVsRoundResult res(int winner)
{
    PortVsRoundResult x;

    memset(&x, 0, sizeof(x));
    x.winner = (int8_t)winner;
    return x;
}

static int add(PortVsSeries* s, const PortVsRules* r, int winner)
{
    PortVsRoundResult x = res(winner);

    port_vs_series_add(s, r, &x);
    return x.counted;
}

static void scoring(void)
{
    PortVsSession d;
    PortVsRules r;
    PortVsSeries s;

    port_vs_session_default(&d);
    r = d.rules;
    port_vs_series_reset(&s);
    add(&s, &r, 1);
    check(s.outcome == PORT_VS_WON && s.winner == 1, "versus: a single round decides the series");
    r.format = PORT_VS_BEST_OF;
    r.count = 3;
    port_vs_series_reset(&s);
    add(&s, &r, 0);
    check(s.outcome == PORT_VS_ONGOING && port_vs_may_change(&s, &r, 0), "versus: best of 3 goes on after 1-0");
    add(&s, &r, 0);
    check(s.outcome == PORT_VS_WON && s.winner == 0 && s.played == 2, "versus: best of 3 is won 2-0");
    port_vs_series_reset(&s);
    add(&s, &r, 0);
    check(add(&s, &r, 2) == 0 && s.counted == 1 && s.replays == 1 && !port_vs_may_change(&s, &r, 0),
          "versus: a draw is played again with the same teams (R4)");
    check(add(&s, &r, 2) == 1 && s.nobody == 1 && s.counted == 2, "versus: the second draw counts for nobody (R4)");
    add(&s, &r, 1);
    check(s.outcome == PORT_VS_DRAWN && s.played == 4, "versus: best of 3 at 1-1 after three counted rounds is drawn");
    r.draw_replays = 0;
    port_vs_series_reset(&s);
    check(add(&s, &r, 2) == 1 && s.nobody == 1, "versus: draw_replays 0 counts a draw for nobody at once");
    r.format = PORT_VS_FIRST_TO;
    r.count = 2;
    r.changes = PORT_VS_CHANGE_LOSER;
    port_vs_series_reset(&s);
    add(&s, &r, 0);
    check(port_vs_may_change(&s, &r, 1) && !port_vs_may_change(&s, &r, 0), "versus: changes = loser lets only the loser change (R10)");
    add(&s, &r, 1);
    add(&s, &r, 1);
    check(s.outcome == PORT_VS_WON && s.winner == 1, "versus: first to 2 is won 2-1");
    port_vs_series_reset(&s);
    add(&s, &r, 0);
    port_vs_series_forfeit(&s, 0);
    check(s.outcome == PORT_VS_FORFEIT && s.forfeit == 0 && s.winner == 1 && !port_vs_may_change(&s, &r, 1),
          "versus: a forfeit ends the series for the other player");
    d.rules.arena_count = 3;
    d.rules.arena[0] = 3;
    d.rules.arena[1] = 5;
    d.rules.arena[2] = 7;
    port_vs_series_reset(&s);
    s.counted = 4;
    check(port_vs_next_arena(&d, &s) == 5, "versus: the arena rotation follows the counted rounds");
    check(port_vs_derive(1, 2, 3, 4) == port_vs_derive(1, 2, 3, 4) && port_vs_derive(1, 2, 3, 4) != port_vs_derive(1, 2, 3, 5) &&
              port_vs_derive(1, 2, 3, 4) != port_vs_derive(2, 2, 3, 4),
          "versus: the seed derivation is a function of all four inputs");
}

static int stats_equal(const ArmySlot* a, int ka, const ArmySlot* b, int kb)
{
    return memcmp(&a->monster[ka].stats, &b->monster[kb].stats, sizeof(MonsterStats)) == 0;
}

static void build(void)
{
    static GameData saved_game;
    PortVsSession s;
    char err[300];
    ArmySlot a0;
    ArmySlot a1;
    u32 seed = *HSD_RandSeedPtr;
    int ok;

    memcpy(&saved_game, &g_game, sizeof(g_game));
    port_vs_session_parse("seed = 0x5EED\n[player.1]\nteam = 1@30; 1@30+5, 2@40, 3@50\n[player.2]\nteam = 2@30; 1@30+5, 4@40, 3@50\n", &s, err,
                          sizeof(err));
    port_vs_test_build(&s);
    a0 = *army_slot_get(0, 0);
    a1 = *army_slot_get(1, PORT_VS_SIDE1_ARMY_SLOT);
    check(a0.monster[0].id == 1 && a0.monster[1].id == 2 && a1.monster[1].id == 4 && a0.monster[1].stats.level == 40 &&
              a0.monster[0].stats.skill[0].id == 5 && a0.monster[0].stats.skill[0].uses > 0 && a0.marshal.level == 30 &&
              a0.monster[0].stats.hp == a0.monster[0].stats.hp_max,
          "versus: the build gives the teams their ids, levels, cards with uses and full HP");
    /* the rolled roster records (the army slot's stats also carry each marshal's affinity bonus, stats_compute) */
    check(memcmp(roster_get(0, 1), roster_get(1, 1), sizeof(MonsterRoster)) == 0 && memcmp(roster_get(0, 3), roster_get(1, 3), sizeof(MonsterRoster)) == 0,
          "versus: a monster at a level rolls the same stats on both sides");
    port_vs_test_build(&s);
    ok = stats_equal(&a0, 0, army_slot_get(0, 0), 0) && stats_equal(&a0, 1, army_slot_get(0, 0), 1) &&
         stats_equal(&a1, 1, army_slot_get(1, PORT_VS_SIDE1_ARMY_SLOT), 1);
    check(ok, "versus: building again from the seed gives the same stats");
    s.seed ^= 0x1000;
    port_vs_test_build(&s);
    check(!stats_equal(&a0, 0, army_slot_get(0, 0), 0) || !stats_equal(&a0, 1, army_slot_get(0, 0), 1) ||
              !stats_equal(&a0, 2, army_slot_get(0, 0), 2),
          "versus: another seed rolls other stats");
    memcpy(&g_game, &saved_game, sizeof(g_game));
    *HSD_RandSeedPtr = seed;
}

static void generators(void)
{
    uint32_t saved = port_game_rand_state();
    PortStateHash h;
    uint64_t l;
    int a;
    int b;

    port_game_srand(1);
    a = rand();
    b = rand();
    check(a == 16838 && b == 5758, "versus: rand() is MSL's generator (16838, 5758 from seed 1, as on the console)");
    port_game_rand_set_state(saved);
    l = port_state_hash_logic();
    port_state_hash_get(&h);
    check(h.logic == l && l == port_state_hash_logic() && h.hsd_rand == *HSD_RandSeedPtr && h.c_rand == saved,
          "versus: the state hash is stable and carries both random states");
}

/* OV4X: the side whose player went (DVSBACK's hook) and the forfeit's wording */
static void gone(void)
{
    static const int menus[] = { 8, 0x13, 0x14, 0x15, 0x16, 0x7D, 0x7E };
    static const int others[] = { 2, 3, 4, 5, 6, 7, 9, 0xA, 0xB, 0xC, 0xD, 0x10, 0x11, 0x12, 0x17, 0x7F, 0x80 };
    int ok = 1;
    size_t i;

    for (i = 0; i < sizeof(menus) / sizeof(menus[0]); i++) {
        ok = ok && port_vs_cpu_back_phase(menus[i]);
    }
    check(ok, "versus: the menu-back hook answers B in the sub-menus 8, 0x13-0x16, 0x7D and 0x7E");
    ok = 1;
    for (i = 0; i < sizeof(others) / sizeof(others[0]); i++) {
        ok = ok && !port_vs_cpu_back_phase(others[i]);
    }
    check(ok, "versus: never in the command menu (5: B is Wait), the computer's phases or the action and result phases");
    check(!port_vs_active() && battle_cpu_menu_back_hook == NULL && port_vs_battle_cpu_menu_back(1, 8) == 0,
          "versus: outside a session the menu-back hook is not installed and answers 0");
    check(strcmp(port_vs_gone_text(PORT_VS_GONE_LEFT), "left") == 0 && strcmp(port_vs_gone_text(PORT_VS_GONE_NOT_RESPONDING), "was not responding") == 0 &&
              strcmp(port_vs_gone_text(PORT_VS_GONE_CONNECTION), "lost the connection") == 0,
          "versus: the forfeit's wording: left, was not responding, lost the connection");
}

static void mul34_t(const float a[3][4], const float b[3][4], float out[3][4])
{
    int r, k;

    for (r = 0; r < 3; r++) {
        for (k = 0; k < 4; k++) {
            out[r][k] = a[r][0] * b[0][k] + a[r][1] * b[1][k] + a[r][2] * b[2][k] + (k == 3 ? a[r][3] : 0.0f);
        }
    }
}

/* VSCAM: the free camera's orbit (port_vs_cam.c) on the view of view() below */
static void free_camera(const float v[3][4], const float eye[3], const float at[3])
{
    const float d = sqrtf((eye[0] - at[0]) * (eye[0] - at[0]) + (eye[1] - at[1]) * (eye[1] - at[1]) + (eye[2] - at[2]) * (eye[2] - at[2]));
    const float center_w[3] = { 0.0f, 15.0f, 0.0f };
    float cb[3], o[3][4], oi[3][4], prod[3][4], fv[3][4], fvi[3][4];
    float err = 0.0f, p, r, el, worst_lo = 1.0f, worst_hi = -1.0f, out_of_region = 0.0f;
    int i, k, n;
    PADStatus s;
    static const float poses[6][3] = { { 1.2f, 0.3f, 0.2f }, { -2.9f, -0.5f, -0.6f }, { 3.0f, 3.0f, 0.69f }, { 0.4f, -3.0f, -1.0f },
                                       { -1.0f, 1.0f, 0.0f }, { 2.0f, 0.0f, 0.5f } };

    for (i = 0; i < 3; i++) {
        cb[i] = v[i][0] * center_w[0] + v[i][1] * center_w[1] + v[i][2] * center_w[2] + v[i][3];
    }
    port_vs_cam_orbit(v, d, cb, 300.0f, 0.0f, 0.0f, 0.0f, o, &p, &r);
    for (i = 0; i < 3; i++) {
        for (k = 0; k < 4; k++) {
            err = fmaxf(err, fabsf(o[i][k] - (i == k ? 1.0f : 0.0f)));
        }
    }
    check(err < 1e-4f && fabsf(r - d) < 1e-2f, "versus free camera: at rest the orbit is nothing (the game's own view)");
    err = 0.0f;
    for (n = 0; n < 6; n++) {
        float pv[3] = { 0.0f, 0.0f, -d }, q[3], e[3], up_dot;

        port_vs_cam_orbit(v, d, cb, 120.0f, poses[n][0], poses[n][1], poses[n][2], o, &p, &r);
        port_vs_cam_rigid_inverse((const float(*)[4])o, oi);
        mul34_t((const float(*)[4])oi, (const float(*)[4])o, prod);
        for (i = 0; i < 3; i++) {
            for (k = 0; k < 4; k++) {
                err = fmaxf(err, fabsf(prod[i][k] - (i == k ? 1.0f : 0.0f)));
            }
            q[i] = o[i][0] * pv[0] + o[i][1] * pv[1] + o[i][2] * pv[2] + o[i][3];
        }
        /* the pivot (the game's interest) stays at the centre of the picture, r in front */
        err = fmaxf(err, fmaxf(fabsf(q[0]), fabsf(q[1])) + fabsf(q[2] + r) * 0.01f);
        /* the free camera in the world: its elevation above the interest and its distance to the region's centre */
        mul34_t((const float(*)[4])o, v, fv);
        port_vs_cam_rigid_inverse((const float(*)[4])fv, fvi);
        for (i = 0; i < 3; i++) {
            e[i] = fvi[i][3];
        }
        up_dot = (e[1] - at[1]) / sqrtf((e[0] - at[0]) * (e[0] - at[0]) + (e[1] - at[1]) * (e[1] - at[1]) + (e[2] - at[2]) * (e[2] - at[2]));
        el = asinf(up_dot);
        worst_lo = fminf(worst_lo, el);
        worst_hi = fmaxf(worst_hi, el);
        {
            float dc = sqrtf((e[0] - center_w[0]) * (e[0] - center_w[0]) + (e[1] - center_w[1]) * (e[1] - center_w[1]) +
                             (e[2] - center_w[2]) * (e[2] - center_w[2]));
            float dc0 = sqrtf((eye[0] - center_w[0]) * (eye[0] - center_w[0]) + (eye[1] - center_w[1]) * (eye[1] - center_w[1]) +
                              (eye[2] - center_w[2]) * (eye[2] - center_w[2]));

            out_of_region = fmaxf(out_of_region, dc - fmaxf(120.0f, dc0));
        }
    }
    check(err < 1e-3f, "versus free camera: the orbit is rigid (its inverse undoes it) and keeps the game's interest at the picture's centre");
    check(worst_lo > 4.9f * 3.14159265f / 180.0f && worst_hi < 80.1f * 3.14159265f / 180.0f,
          "versus free camera: the camera stays 5 to 80 degrees above the interest whatever the tilt (never under the floor)");
    check(out_of_region < 0.5f, "versus free camera: the camera stays inside the arena's camera region (or the game camera's own distance)");
    memset(&s, 0, sizeof(s));
    s.button = PAD_TRIGGER_Z | PAD_TRIGGER_L;
    s.substickX = 90;
    s.triggerLeft = 200;
    port_vs_cam_pad_local(&s);
    check(s.button == (PAD_TRIGGER_Z | PAD_TRIGGER_L) && s.substickX == 90 && s.triggerLeft == 200 && !port_vs_cam_active() &&
              port_settings_get_int("versus.free_camera") == 1,
          "versus free camera: on by default; outside a versus battle the pad goes to the game as it is and the view is the game's");
}

/* OV6: the view (port_vs_view.c): the half turn's matrix, the pad swap, the win screen's words */
static void view(void)
{
    /* a battle camera's view: eye (150, 60, 40) looking at (0, 15, 0), y up (MTXLookAt's rows: right, up, back) */
    const float eye[3] = { 150.0f, 60.0f, 40.0f }, at[3] = { 0.0f, 15.0f, 0.0f };
    float f[3], r[3], u[3], v[3][4], w[3][4], ww[3][4];
    float len;
    float err = 0.0f;
    int i, k;
    PADStatus s;
    PortVsWinView wv;
    char title[160], how[200], series[200];

    for (i = 0; i < 3; i++) {
        f[i] = eye[i] - at[i]; /* back */
    }
    len = sqrtf(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
    for (i = 0; i < 3; i++) {
        f[i] /= len;
    }
    r[0] = f[2]; /* up x back with up = (0, 1, 0) */
    r[1] = 0.0f;
    r[2] = -f[0];
    len = sqrtf(r[0] * r[0] + r[2] * r[2]);
    r[0] /= len;
    r[2] /= len;
    u[0] = f[1] * r[2] - f[2] * r[1];
    u[1] = f[2] * r[0] - f[0] * r[2];
    u[2] = f[0] * r[1] - f[1] * r[0];
    for (k = 0; k < 3; k++) {
        v[0][k] = r[k];
        v[1][k] = u[k];
        v[2][k] = f[k];
    }
    for (i = 0; i < 3; i++) {
        v[i][3] = -(v[i][0] * eye[0] + v[i][1] * eye[1] + v[i][2] * eye[2]);
    }
    port_vs_mirror_matrix((const float(*)[4])v, w);
    /* W twice is nothing; W takes a world point's view position to its half-turned twin's: (x, y, z) to (-x, y, -z) */
    for (i = 0; i < 3; i++) {
        for (k = 0; k < 4; k++) {
            ww[i][k] = w[i][0] * w[0][k] + w[i][1] * w[1][k] + w[i][2] * w[2][k] + (k == 3 ? w[i][3] : 0.0f);
            err = fmaxf(err, fabsf(ww[i][k] - (i == k ? 1.0f : 0.0f)));
        }
    }
    check(err < 1e-4f, "versus view: the half turn's view matrix is its own inverse");
    err = 0.0f;
    {
        const float p[3] = { 12.0f, 7.0f, 40.0f }, q[3] = { -12.0f, 7.0f, -40.0f }; /* side 0's monster 0 and side 1's */
        float vp[3], vq[3];

        for (i = 0; i < 3; i++) {
            vp[i] = v[i][0] * p[0] + v[i][1] * p[1] + v[i][2] * p[2] + v[i][3];
            vq[i] = v[i][0] * q[0] + v[i][1] * q[1] + v[i][2] * q[2] + v[i][3];
        }
        for (i = 0; i < 3; i++) {
            err = fmaxf(err, fabsf(w[i][0] * vp[0] + w[i][1] * vp[1] + w[i][2] * vp[2] + w[i][3] - vq[i]));
        }
    }
    check(err < 1e-3f, "versus view: the turned view shows each monster where its opposite number stands (the sides mirrored through the centre)");
    {
        /* FLASH144: gfx_begin_frame's screen-space slot (y and z flipped) stays as it is; the camera, the identity and a moved flip do not */
        const float flip[3][4] = { { 1.0f, 0.0f, 0.0f, 0.0f }, { 0.0f, -1.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, -1.0f, 0.0f } };
        const float ident[3][4] = { { 1.0f, 0.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 1.0f, 0.0f } };
        float moved[3][4];

        memcpy(moved, flip, sizeof(moved));
        moved[2][3] = -5.0f;
        check(port_vs_mirror_screen_mtx(flip) && !port_vs_mirror_screen_mtx(ident) && !port_vs_mirror_screen_mtx((const float(*)[4])v) &&
                  !port_vs_mirror_screen_mtx((const float(*)[4])moved),
              "versus view: the screen-space prims' matrix is not turned (a monster's entry draws the arena back with it), the camera's is");
    }
    memset(&s, 0, sizeof(s));
    s.button = PAD_BUTTON_LEFT | PAD_BUTTON_A;
    s.stickX = -128;
    k = port_vs_view_swap_lr(&s);
    i = k && s.button == (PAD_BUTTON_RIGHT | PAD_BUTTON_A) && s.stickX == 127;
    s.button = PAD_BUTTON_RIGHT | PAD_BUTTON_UP;
    s.stickX = 50;
    k = port_vs_view_swap_lr(&s);
    i = i && k && s.button == (PAD_BUTTON_LEFT | PAD_BUTTON_UP) && s.stickX == -50;
    s.button = PAD_BUTTON_DOWN;
    s.stickX = 0;
    i = i && !port_vs_view_swap_lr(&s) && s.button == PAD_BUTTON_DOWN;
    check(i, "versus view: the swap exchanges the D-pad's left and right and the stick's x, nothing else");
    check(port_vs_view_lr_in_arena(5) && port_vs_view_lr_in_arena(8) && port_vs_view_lr_in_arena(0x16) && !port_vs_view_lr_in_arena(9) &&
              !port_vs_view_lr_in_arena(0x7D) && !port_vs_view_lr_in_arena(0x7E) && !port_vs_view_lr_in_arena(0x1A),
          "versus view: left and right are swapped in the camera grid and the target choice, not in the information tiles");
    memset(&wv, 0, sizeof(wv));
    wv.round = 2;
    snprintf(wv.name[0], sizeof(wv.name[0]), "Alice");
    snprintf(wv.name[1], sizeof(wv.name[1]), "Bob");
    wv.rules.format = PORT_VS_BEST_OF;
    wv.rules.count = 3;
    wv.rules.stalemate_cap = 6;
    wv.result.winner = 0;
    wv.result.how = PORT_VS_HOW_WIPEOUT;
    wv.result.counted = 1;
    wv.series.wins[0] = 1;
    wv.series.wins[1] = 1;
    port_vs_view_win_lines(&wv, title, sizeof(title), how, sizeof(how), series, sizeof(series));
    i = strcmp(title, "Round 2: Alice wins") == 0 && strcmp(how, "Bob's monsters are all down") == 0 &&
        strcmp(series, "Alice 1 - 1 Bob, best of 3") == 0;
    wv.result.winner = 1;
    wv.result.how = PORT_VS_HOW_FLED;
    wv.result.fled[0] = 1;
    wv.series.outcome = PORT_VS_WON;
    wv.series.winner = 1;
    wv.series.wins[1] = 2;
    port_vs_view_win_lines(&wv, title, sizeof(title), how, sizeof(how), series, sizeof(series));
    i = i && strcmp(title, "Round 2: Bob wins") == 0 && strcmp(how, "Alice fled") == 0 && strcmp(series, "Bob wins the series 2-1") == 0;
    wv.result.winner = 2;
    wv.result.how = PORT_VS_HOW_CAP;
    wv.result.counted = 0;
    wv.series.outcome = PORT_VS_ONGOING;
    port_vs_view_win_lines(&wv, title, sizeof(title), how, sizeof(how), series, sizeof(series));
    i = i && strcmp(title, "Round 2: a draw, played again") == 0 && strncmp(how, "Time: the limit of 6 rounds", 27) == 0;
    check(i, "versus view: the win screen names the winner, how the round ended and the series standing");
    check(port_settings_get_int("versus.bottom_side") == 1 && port_settings_get_int("versus.mirror") == 1 && port_vs_view_side() == 0 &&
              !port_vs_view_win_up() && !port_vs_view_mirrored(),
          "versus view: my side at the bottom and the turned arena on by default (the guest's); nothing shown outside a session");
    free_camera((const float(*)[4])v, eye, at);
}

int port_selftest_versus_records(void)
{
    failures = 0;
    records();
    validator();
    scoring();
    build();
    generators();
    gone();
    view();
    return failures;
}

/* ---- --selftest-versus: the determinism soak --------------------------------------------------------------------------- */

#define SOAK_TICKS 16000
#define SOAK_ROUNDS 3

/* Round 1's logic hash at these ticks (retail disc, no mods, the soak's session): a change means the battle no longer plays the same
 * (a decomp or port change that alters behaviour, or a determinism break). 0 = not recorded yet (the soak prints the values). */
static const struct {
    int t;
    uint64_t logic;
} k_stored[] = {
    { 300, 0x2FDF3951C8CF971Aull }, { 1000, 0xD0A853FC09C305CCull }, { 2000, 0x614D8FDCC4732961ull }, { 3000, 0xD1BAE6AAA02EBA4Cull },
};
static uint32_t k_stored_ticks = 5011; /* round 1's length in ticks, push to pop (side 0 wins 7335-3309 by score) */

static struct {
    uint64_t* l[SOAK_ROUNDS];
    int len[SOAK_ROUNDS];
    int entered[SOAK_ROUNDS]; /* the first t in scene 3 (battle_enter has run), -1 before */
    PortVsRoundResult result[SOAK_ROUNDS];
    int rounds;
    uint64_t t0;
} g_soak;

static void soak_tick(int round, int t)
{
    if (round >= 1 && round <= SOAK_ROUNDS && t >= 0 && t < SOAK_TICKS && g_soak.l[round - 1] != NULL) {
        g_soak.l[round - 1][t] = port_state_hash_logic();
        if (g_soak.entered[round - 1] < 0 && g_sys.cur_scene == SCENE_BATTLE) {
            g_soak.entered[round - 1] = t;
        }
        if (t + 1 > g_soak.len[round - 1]) {
            g_soak.len[round - 1] = t + 1;
        }
    }
}

static void soak_round(int round, const PortVsRoundResult* r)
{
    if (round >= 1 && round <= SOAK_ROUNDS) {
        g_soak.result[round - 1] = *r;
    }
    g_soak.rounds = round;
}

static int soak_over(void)
{
    double secs = (double)(port_clock_ns() - g_soak.t0) * 1e-9;
    int t;
    int k;
    int first_diff = -1;
    int diffs = 0;
    int n;

    failures = 0;
    printf("[selftest-versus] %d rounds in %.1f s (wall clock, unpaced, from the boot)\n", g_soak.rounds, secs);
    check(g_soak.rounds >= 2, "versus soak: the best of 3 ran at least two rounds");
    if (g_soak.rounds >= 2) {
        /* from the first tick in scene 3: before battle_enter the hash still holds what the previous battle left in BattleState */
        n = g_soak.len[0] < g_soak.len[1] ? g_soak.len[0] : g_soak.len[1];
        for (t = g_soak.entered[0] > 0 ? g_soak.entered[0] : 0; t < n; t++) {
            if (g_soak.l[0][t] != g_soak.l[1][t]) {
                if (first_diff < 0) {
                    first_diff = t;
                }
                diffs++;
            }
        }
        printf("[selftest-versus] round 1: %d ticks (scene 3 from t %d), round 2: %d ticks (scene 3 from t %d); %d different logic hashes "
               "from there, the first at t %d\n",
               g_soak.len[0], g_soak.entered[0], g_soak.len[1], g_soak.entered[1], diffs, first_diff);
        check(g_soak.entered[0] >= 0 && g_soak.entered[0] == g_soak.entered[1], "versus soak: both rounds enter the battle on the same tick");
        check(first_diff < 0 && g_soak.len[0] == g_soak.len[1], "versus soak: round 2 repeats round 1 tick for tick (the per-round reset)");
        check(g_soak.result[0].winner == g_soak.result[1].winner && g_soak.result[0].score[0] == g_soak.result[1].score[0] &&
                  g_soak.result[0].score[1] == g_soak.result[1].score[1],
              "versus soak: round 2 has round 1's result");
    }
    for (k = 0; k < (int)(sizeof(k_stored) / sizeof(k_stored[0])); k++) {
        uint64_t got = k_stored[k].t < g_soak.len[0] ? g_soak.l[0][k_stored[k].t] : 0;

        if (k_stored[k].logic == 0) {
            printf("[selftest-versus] round 1 logic hash at t %d: 0x%016llXull (not stored yet)\n", k_stored[k].t, (unsigned long long)got);
        } else {
            char what[120];

            snprintf(what, sizeof(what), "versus soak: round 1's logic hash at t %d is the stored value", k_stored[k].t);
            check(got == k_stored[k].logic, what);
        }
    }
    if (k_stored_ticks == 0) {
        printf("[selftest-versus] round 1 length: %u ticks (not stored yet)\n", (unsigned)g_soak.result[0].ticks);
    } else {
        check(g_soak.result[0].ticks == k_stored_ticks, "versus soak: round 1 lasts the stored number of ticks");
    }
    printf("[selftest-versus] %d failure(s)\n", failures);
    return failures != 0;
}

static const PortVsObserver k_soak_obs = { soak_tick, soak_round, soak_over };

int port_selftest_versus_soak_begin(void)
{
    PortVsSession s;
    char err[300];
    int k;

    if (!port_vs_session_parse("seed = 0x1234567\n"
                               "format = best_of 3\n"
                               "arena = 3\n"
                               "time = day\n"
                               "stalemate_cap = 30\n"
                               "fusions = on\n" /* the probe's teams: monster 2 is a combination result (trio 0x00, 0xAC, 0xAD) */
                               "at_end = quit\n"
                               "test_same_seed = on\n"
                               "[player.1]\nname = Side 0\ncontroller = computer\nteam = 1@30; 1@30, 2@30, 3@30\n"
                               "[player.2]\nname = Side 1\ncontroller = computer\nteam = 2@30; 4@30, 5@30, 6@30\n",
                               &s, err, sizeof(err))) {
        printf("[selftest-versus] %s\n", err);
        return 0;
    }
    for (k = 0; k < SOAK_ROUNDS; k++) {
        g_soak.l[k] = (uint64_t*)calloc(SOAK_TICKS, sizeof(uint64_t));
        g_soak.entered[k] = -1;
    }
    g_soak.t0 = port_clock_ns();
    port_vs_set_observer(&k_soak_obs);
    if (!port_vs_begin(&s, 1, err, sizeof(err))) {
        printf("[selftest-versus] %s\n", err);
        return 0;
    }
    return 1;
}
