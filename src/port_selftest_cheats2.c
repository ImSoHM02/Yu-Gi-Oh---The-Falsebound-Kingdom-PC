/*
 * Self test of cheats v2 (--selftest, after port_selftest_cheats.c; port/docs/cheats.md "Cheats v2"): monsters given the script's way,
 * marshals unlocked through the game's unlock, skill cards up to the cap, the map clock held except on a time condition's minute (with
 * the generated clock tick itself), the team speed factor, the win block found and called the way the script calls it, and the battle
 * hooks (damage multipliers, infinite energy, the experience multiplier through the generated battle_add_exp / battle_add_marshal_exp).
 * Like the v1 test it works on the live process's data and puts everything back: GameData, the battle state, the map scene, the script
 * context, the mission script buffer in the arena, the scene and the random number state.
 */
#include "port_cheats.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <game/battle_types.h>
#include <game/card_data.h>
#include <game/dvd_file.h>
#include <game/game.h>
#include <game/map_types.h>
#include <game/marshal.h>
#include <game/save.h>
#include <game/hud.h>
#include <game/map.h>
#include <game/sys_init.h>
#include <game/hub.h>

#include "port_loop.h"
#include "port_menu.h"

extern BattleState g_battle;
extern u32* HSD_RandSeedPtr;
extern UnitSetup start_units[3][10];
void map_clock_tick(void);                          /* map.c (generated): the clock tick */
void battle_add_exp(s32 side, s32 mon, s32 bonus);  /* battle.c (generated): experience to a monster's running copy */
void battle_add_marshal_exp(s32 side, s32 add);             /* battle.c (generated): experience to the marshal's */

static int failures;

static void check(int ok, const char* what)
{
    printf("[selftest] %s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) {
        failures++;
    }
}

static GameData g_saved_game;
static BattleState g_saved_battle;
static MapScene g_saved_map;
static HubScript g_saved_ctx;
static MissionScript g_saved_script;
static s8 g_saved_scene;
static u32 g_saved_seed;

static void save_state(void)
{
    memcpy(&g_saved_game, &g_game, sizeof(GameData));
    memcpy(&g_saved_battle, &g_battle, sizeof(BattleState));
    memcpy(&g_saved_map, &g_map, sizeof(MapScene));
    memcpy(&g_saved_ctx, hub_get_script(), sizeof(HubScript));
    memcpy(&g_saved_script, map_get_script(), sizeof(MissionScript));
    g_saved_scene = g_sys.cur_scene;
    g_saved_seed = *HSD_RandSeedPtr;
}

static void restore_state(void)
{
    memcpy(&g_game, &g_saved_game, sizeof(GameData));
    memcpy(&g_battle, &g_saved_battle, sizeof(BattleState));
    memcpy(&g_map, &g_saved_map, sizeof(MapScene));
    memcpy(hub_get_script(), &g_saved_ctx, sizeof(HubScript));
    memcpy(map_get_script(), &g_saved_script, sizeof(MissionScript));
    g_sys.cur_scene = g_saved_scene;
    *HSD_RandSeedPtr = g_saved_seed;
    port_cheats_set_enabled(0);
}

/* A story start as the title's NEW GAME makes it: story 0, its start unit in slot 0 (unlocked), the other slots locked. */
static void new_story_game(void)
{
    game_data_init();
    game_set_story(0);
    start_unit_give(0);
}

static int level_of(int id)
{
    return exp_to_level(roster_get(SIDE_PLAYER, id)->exp);
}

/* ---- the off state ----------------------------------------------------------------------------------------------- */

static void test_off(void)
{
    static PlayerData before; /* about 280 KB with 16-bit ids: not on the stack */
    int held = skill_card_count();
    BattleMonster* mine = &g_battle.side[0].monster[0];

    new_story_game();
    g_sys.cur_scene = SCENE_HUB;
    port_cheats_set_enabled(0);
    memcpy(&before, &g_game.player, sizeof(before));
    held = skill_card_count();
    check(port_cheats_give_monster(0x40, 10) == -1, "v2 off: give a monster is refused");
    check(port_cheats_give_all_monsters(10) == -1, "v2 off: give every monster is refused");
    check(port_cheats_unlock_marshal(PORT_CHEATS_ALL, 0) == -1, "v2 off: unlock is refused");
    check(port_cheats_give_card(0x1B, 3) == -1 && skill_card_count() == held, "v2 off: give cards is refused, the stock unchanged");
    check(memcmp(&before, &g_game.player, sizeof(before)) == 0, "v2 off: the player's data is byte for byte as it was");
    port_cheats_set_freeze_clock(1);
    port_cheats_set_move_speed(4);
    port_cheats_set_damage_mine(4);
    port_cheats_set_damage_enemy(0);
    port_cheats_set_infinite_energy(1);
    port_cheats_set_exp_mult(4);
    check(port_cheats_freeze_clock() == 0 && port_map_clock_frozen() == 0, "v2 off: the clock is not held");
    check(port_cheats_move_speed() == 1 && port_map_move_scale(0) == 1.0f, "v2 off: the teams' speed is the game's");
    check(port_cheats_damage_mine() == 1 && port_cheats_damage_enemy() == 100 && port_cheats_infinite_energy() == 0 && port_cheats_exp_mult() == 1,
          "v2 off: the battle switches read neutral even when set");
    check(port_battle_energy_hook(mine, 5, 4) == 4 && port_battle_exp_hook(0, 0, 6) == 6 && port_battle_hp_hook(mine, PORT_HP_HIT, 100, 40) == 40,
          "v2 off: the energy, experience and hit point hooks are the identity");
    check(port_cheats_win_now() == 0 && port_cheats_win_unavailable() != NULL, "v2 off: win now is refused");
    port_cheats_set_enabled(1);
    check(port_cheats_freeze_clock() == 0 && port_cheats_move_speed() == 1 && port_cheats_exp_mult() == 1 && port_cheats_infinite_energy() == 0,
          "v2: switches set while the master was off are not kept (all neutral when it is turned on)");
    port_cheats_set_enabled(0);
}

/* ---- give monsters --------------------------------------------------------------------------------------------- */

static void test_give(void)
{
    int target = -1;
    int id;
    int owned = 0;
    int total = 0;
    MonsterRoster copy;
    MonsterRoster* r;
    char err[200];

    new_story_game();
    port_cheats_set_enabled(1);
    g_sys.cur_scene = SCENE_HUB;
    for (id = 0; id < ROSTER_COUNT && target < 0; id++) {
        if (!monster_is_owned(SIDE_PLAYER, id) && id != 0) {
            target = id;
        }
    }
    if (target < 0) {
        check(0, "give: a monster the player does not have");
        return;
    }
    r = roster_get(SIDE_PLAYER, target);
    /* what the script's gift (opcode 35) builds, computed on a copy with the same random numbers */
    {
        u32 seed = *HSD_RandSeedPtr;

        memcpy(&copy, r, sizeof(copy));
        roster_init_from_def(12, monster_def_get(target), &copy);
        *HSD_RandSeedPtr = seed;
    }
    check(port_cheats_give_monster(target, 12) == 1, "give: a monster the player does not have is given");
    check(monster_is_owned(SIDE_PLAYER, target) == 1 && monster_is_seen(SIDE_PLAYER, target) == 1, "give: owned and seen (monster_set_owned)");
    check(level_of(target) == 12, "give: at the level asked for");
    copy.owned = r->owned;
    copy.seen = r->seen;
    check(memcmp(&copy, r, sizeof(copy)) == 0, "give: the roster record is exactly what the script's gift (roster_init_from_def) builds");
    check(r->formation == ROSTER_UNASSIGNED && r->skill[0].id == 0xFF, "give: in no team, no skill card equipped");
    memcpy(&copy, r, sizeof(copy));
    check(port_cheats_give_monster(target, 50) == 0 && memcmp(&copy, r, sizeof(copy)) == 0 && strstr(port_cheats_message(), "already") != NULL,
          "give: a monster the player has is refused and left as it was (the game's gift would reset it)");
    {
        const Formation* f = formation_get(SIDE_PLAYER, 0);
        int start = f->monster[0];

        memcpy(&copy, roster_get(SIDE_PLAYER, start), sizeof(copy));
        check(port_cheats_give_monster(start, 50) == 0 && memcmp(&copy, roster_get(SIDE_PLAYER, start), sizeof(copy)) == 0,
              "give: a start monster in a team is the player's too and is refused");
    }
    check(port_cheats_give_monster(ROSTER_COUNT, 5) == 0 && port_cheats_give_monster(-1, 5) == 0, "give: ids outside the roster are refused");
    g_sys.cur_scene = SCENE_CARD_MENU_A;
    check(port_cheats_give_monster(target + 1, 5) == -1 && strstr(port_cheats_message(), "Team Make Up") != NULL, "give: refused in the Team Make Up screen");
    g_sys.cur_scene = SCENE_BATTLE;
    check(port_cheats_give_all_monsters(5) == -1, "give: refused in a battle");
    g_sys.cur_scene = SCENE_MAP;
    {
        PortCheatsRosterEntry list[256];
        int k;

        total = port_cheats_roster_list(list, 256);
        for (k = 0; k < total && k < 256; k++) {
            owned += list[k].owned;
        }
    }
    {
        int n = port_cheats_give_all_monsters(7);
        int lv7 = 1;

        MON_FOR_ROSTER(id) {
            if (id != target && formation_get(SIDE_PLAYER, 0)->monster[0] != id && formation_get(SIDE_PLAYER, 0)->monster[1] != id
                && formation_get(SIDE_PLAYER, 0)->monster[2] != id && (!monster_is_owned(SIDE_PLAYER, id) || level_of(id) != 7)) {
                lv7 = 0;
            }
        }
        check(n == total - owned && n > 100, "give all: every monster the player did not have was given, on the map");
        check(lv7, "give all: each of them owned, at level 7");
        check(level_of(target) == 12, "give all: a monster the player had keeps its level");
        check(port_cheats_give_all_monsters(7) == 0 && strstr(port_cheats_message(), "every monster") != NULL, "give all: a second time gives nothing");
    }
    {
        PortCheatsRosterEntry list[256];
        int n = port_cheats_roster_list(list, 256);
        int have = 0;
        int named = 0;
        int k;

        for (k = 0; k < n && k < 256; k++) {
            have += list[k].owned;
            named += list[k].name[0] != '\0';
        }
        check(n == total && have == n, "roster list: every roster monster, all owned now");
        check(named == n, "roster list: every name decodes from the text bank");
    }
    err[0] = '\0';
    new_story_game();
    g_sys.cur_scene = SCENE_HUB;
    {
        char op[40];

        snprintf(op, sizeof(op), "give_monster:%d:20", target);
        check(port_menu_cheat_op(op, err, sizeof(err)) == 0 && level_of(target) == 20 && monster_is_owned(SIDE_PLAYER, target),
              "script: give_monster:ID:20");
        check(port_menu_cheat_op("give_all:3", err, sizeof(err)) == 0 && level_of(target) == 20, "script: give_all:3");
    }
    port_cheats_set_enabled(0);
}

/* ---- unlock marshals ---------------------------------------------------------------------------------------------- */

static void test_unlock(void)
{
    PortCheatsStoryMarshal list[16];
    int n;
    int slot = -1;
    int slot2 = -1;
    int k;
    const UnitSetup* u;
    char err[200];

    new_story_game();
    port_cheats_set_enabled(1);
    g_sys.cur_scene = SCENE_HUB;
    n = port_cheats_story_marshal_list(list, 16);
    for (k = 0; k < n; k++) {
        if (!list[k].unlocked && slot < 0) {
            slot = list[k].slot;
        } else if (!list[k].unlocked && slot2 < 0) {
            slot2 = list[k].slot;
        }
    }
    check(n >= 3 && list[0].unlocked && list[0].name[0] != '\0', "unlock: the story's marshals are listed, the first unlocked and named");
    if (slot < 0 || slot2 < 0) {
        check(0, "unlock: two locked marshals in story 0");
        return;
    }
    u = &start_units[0][slot];
    check(marshal_is_unlocked(SIDE_PLAYER, slot) == 0, "unlock: the slot is locked at the start (opcode 58 says no)");
    check(port_cheats_unlock_marshal(PORT_CHEATS_ONE, slot) == 1, "unlock: one marshal");
    check(marshal_is_unlocked(SIDE_PLAYER, slot) == 1 && marshal_rec_get(SIDE_PLAYER, slot)->seen == 1, "unlock: unlocked and seen (what opcode 58 tests)");
    {
        const Formation* f = formation_get(SIDE_PLAYER, slot);
        int same = f->marshal == u->marshal;

        for (k = 0; k < ARMY_MONSTERS; k++) {
            int id = u->monster[k].id;

            if (MON_IS_ROSTER(id)) {
                same = same && f->monster[k] == id && monster_is_owned(SIDE_PLAYER, id) && roster_get_formation(SIDE_PLAYER, id) == slot;
            }
        }
        check(same, "unlock: the team is the story's start unit, its monsters owned and assigned to the slot (start_unit_give)");
    }
    check(port_cheats_unlock_marshal(PORT_CHEATS_ONE, slot) == 0 && strstr(port_cheats_message(), "already") != NULL, "unlock: twice is refused");
    check(port_cheats_unlock_marshal(PORT_CHEATS_ONE, 99) == 0, "unlock: a slot outside 0..9 is refused");

    /* a start monster of slot2 that the player already has in team 0 stays there */
    {
        const UnitSetup* u2 = &start_units[0][slot2];
        int moved = u2->monster[0].id;
        Formation* f0 = formation_get(SIDE_PLAYER, 0);
        int keep0 = f0->monster[2];

        if (MON_IS_ROSTER(moved)) {
            monster_set_owned(SIDE_PLAYER, moved, 1);
            f0->monster[2] = (u8)moved;
            roster_set_formation(SIDE_PLAYER, moved, 0);
            check(port_cheats_unlock_marshal(PORT_CHEATS_ONE, slot2) == 1, "unlock: a marshal whose start monster is in team 0");
            check(formation_get(SIDE_PLAYER, slot2)->monster[0] == MONSTER_NONE && f0->monster[2] == moved && roster_get_formation(SIDE_PLAYER, moved) == 0,
                  "unlock: that monster stays in team 0 and the new team gets an empty place (no monster in two teams)");
            check(strstr(port_cheats_message(), "stayed") != NULL, "unlock: ... and the message says so");
            f0->monster[2] = (u8)keep0;
        } else {
            check(0, "unlock: slot2 has a first monster");
        }
    }
    check(port_cheats_unlock_marshal(PORT_CHEATS_ALL, 0) >= 1, "unlock all: the rest of the story's marshals");
    n = port_cheats_story_marshal_list(list, 16);
    {
        int all = 1;

        for (k = 0; k < n; k++) {
            all = all && list[k].unlocked;
        }
        check(all, "unlock all: every marshal of the story is unlocked");
    }
    check(port_cheats_unlock_marshal(PORT_CHEATS_ALL, 0) == 0, "unlock all: a second time unlocks nothing");
    g_sys.cur_scene = SCENE_CARD_MENU_B;
    check(port_cheats_unlock_marshal(PORT_CHEATS_ALL, 0) == -1, "unlock: refused in the Team Make Up screen");
    new_story_game();
    g_sys.cur_scene = SCENE_MAP;
    err[0] = '\0';
    {
        char op[24];

        snprintf(op, sizeof(op), "unlock:%d", slot);
        check(port_menu_cheat_op(op, err, sizeof(err)) == 0 && marshal_is_unlocked(SIDE_PLAYER, slot) && !marshal_is_unlocked(SIDE_PLAYER, slot2), "script: unlock:SLOT");
        check(port_menu_cheat_op("unlock:all", err, sizeof(err)) == 0 && marshal_is_unlocked(SIDE_PLAYER, slot2), "script: unlock:all");
    }
    port_cheats_set_enabled(0);
}

/* ---- skill cards ------------------------------------------------------------------------------------------------- */

static void test_cards(void)
{
    char name[48];
    char err[200];
    int i;
    int count = 0;

    new_story_game();
    port_cheats_set_enabled(1);
    g_sys.cur_scene = SCENE_HUB;
    for (i = 0; i < SKILL_CARD_SLOTS; i++) {
        skill_card_set(i, SKILL_NONE);
    }
    port_cheats_skill_name(0x1B, name, (int)sizeof(name));
    check(strcmp(name, "Monster Reborn") == 0, "cards: skill 0x1B is \"Monster Reborn\" in the text bank");
    {
        int named = 0;

        for (i = 0; i < port_cheats_skill_count(); i++) {
            port_cheats_skill_name(i, name, (int)sizeof(name));
            named += name[0] != '\0';
        }
        check(port_cheats_skill_count() == SKILL_COUNT && named == SKILL_COUNT, "cards: all 61 card names decode");
    }
    check(port_cheats_give_card(0x1B, 5) == 5 && port_cheats_cards_held() == 5, "cards: five copies of Monster Reborn");
    for (i = 0; i < SKILL_CARD_SLOTS; i++) {
        count += g_game.skill_cards[i] == 0x1B;
    }
    check(count == 5, "cards: the stock holds them (skill_card_add, the first free places)");
    check(port_cheats_give_card(SKILL_COUNT, 1) == 0 && port_cheats_give_card(-1, 1) == 0 && port_cheats_cards_held() == 5,
          "cards: an id outside the skill table is refused");
    check(port_cheats_fill_cards(0x11) == SKILL_CARD_SLOTS - 5 && port_cheats_cards_held() == SKILL_CARD_SLOTS, "cards: fill up to the cap of 512");
    check(port_cheats_give_card(0x12, 1) == 0 && strstr(port_cheats_message(), "full") != NULL && port_cheats_cards_held() == SKILL_CARD_SLOTS,
          "cards: a full stock takes nothing more and says so");
    skill_card_set(10, SKILL_NONE);
    skill_card_set(20, SKILL_NONE);
    check(port_cheats_give_card(0x12, 5) == 2 && strstr(port_cheats_message(), "full") != NULL, "cards: three asked, two places free: two given");
    g_sys.cur_scene = SCENE_BATTLE;
    check(port_cheats_give_card(0x12, 1) == -1, "cards: refused in a battle");
    g_sys.cur_scene = SCENE_MAP;
    skill_card_set(30, SKILL_NONE);
    err[0] = '\0';
    check(port_menu_cheat_op("give_card:4:1", err, sizeof(err)) == 0 && g_game.skill_cards[30] == 4, "script: give_card:4:1");
    skill_card_set(40, SKILL_NONE);
    check(port_menu_cheat_op("fill_cards:5", err, sizeof(err)) == 0 && g_game.skill_cards[40] == 5, "script: fill_cards:5");
    port_cheats_set_enabled(0);
}

/* ---- the map clock ------------------------------------------------------------------------------------------------- */

static void set_clock(int day, int hour, int minute, int second)
{
    g_map.day = (u8)day;
    g_map.hour = (u8)hour;
    g_map.minute = (u8)minute;
    g_map.second = (u8)second;
}

static void put_cmd(MissionScript* sc, int i, int op, int b2, int b3, int b4)
{
    memset(&sc->cmd[i], 0, sizeof(ScriptCmd));
    sc->cmd[i].kind = 0;
    sc->cmd[i].op = (u8)op;
    sc->cmd[i].arg[0] = (u8)b2;
    sc->cmd[i].arg[1] = (u8)b3;
    sc->cmd[i].arg[2] = (u8)b4;
}

static void test_clock(void)
{
    MissionScript* sc = map_get_script();
    PortCheatsStats2 s0;
    PortCheatsStats2 s1;
    char err[200];

    memset(sc, 0, sizeof(*sc));
    put_cmd(sc, 10, 57, 0xF, 8, 30); /* any day, 08:30 */
    put_cmd(sc, 11, 48, 0, 0, 0);    /* midnight */
    put_cmd(sc, 12, 49, 0, 0, 0);    /* the end time */
    g_map.end_day = 1;
    g_map.end_hour = 17;
    g_map.end_minute = 0;
    g_map.flags = 0;
    g_map.time_left = 5000;
    g_sys.cur_scene = SCENE_MAP;
    port_cheats_set_enabled(1);
    port_cheats_stats2(&s0);

    set_clock(0, 8, 15, 10);
    check(port_map_clock_frozen() == 0, "clock: not frozen until the switch is on");
    map_clock_tick();
    check(g_map.second == 12 && g_map.time_left == 4999, "clock: the game's tick advances 2 seconds and the time limit by one");
    port_cheats_set_freeze_clock(1);
    check(port_map_clock_frozen() == 1, "clock: frozen at 08:15:12");
    map_clock_tick();
    map_clock_tick();
    check(g_map.minute == 15 && g_map.second == 12 && g_map.time_left == 4999, "clock: the tick (generated map_clock_tick) holds the clock and the time limit");
    set_clock(0, 8, 30, 0);
    check(port_map_clock_frozen() == 0, "clock: on 08:30, a minute a condition (opcode 57) tests, it runs on");
    {
        int i;

        for (i = 0; i < 40; i++) {
            map_clock_tick();
        }
    }
    check(g_map.hour == 8 && g_map.minute == 31 && g_map.second == 0, "clock: ... to 08:31:00 and stops there (the condition held for one game minute)");
    set_clock(1, 0, 0, 0);
    check(port_map_clock_frozen() == 0, "clock: at midnight (opcode 48) it runs on");
    set_clock(1, 17, 0, 20);
    check(port_map_clock_frozen() == 0, "clock: on the end time's minute (opcode 49) it runs on");
    set_clock(2, 8, 30, 0);
    check(port_map_clock_frozen() == 0, "clock: the 57 condition is for any day (0xF)");
    put_cmd(sc, 10, 57, 1, 8, 30);
    check(port_map_clock_frozen() == 1, "clock: a 57 condition for day 1 does not stop the freeze on day 2");
    set_clock(1, 8, 30, 0);
    check(port_map_clock_frozen() == 0, "clock: ... and runs on on day 1");
    sc->cmd[10].kind = 0x4C;
    check(port_map_clock_frozen() == 1, "clock: a marker record is not a condition");
    port_cheats_stats2(&s1);
    check(s1.clock_held > s0.clock_held && s1.clock_ran_on > s0.clock_ran_on, "clock: the counters move");
    port_cheats_set_enabled(0);
    check(port_map_clock_frozen() == 0, "clock: the master switch off lets the clock run");
    port_cheats_set_enabled(1);
    err[0] = '\0';
    check(port_menu_cheat_op("freeze_clock:1", err, sizeof(err)) == 0 && port_cheats_freeze_clock() == 1, "script: freeze_clock:1");
    check(port_menu_cheat_op("freeze_clock:0", err, sizeof(err)) == 0 && port_cheats_freeze_clock() == 0, "script: freeze_clock:0");

    /* team speed */
    check(port_map_move_scale(0) == 1.0f, "speed: x1 by default");
    check(port_menu_cheat_op("move_speed:4", err, sizeof(err)) == 0 && port_map_move_scale(0) == 4.0f && port_map_move_scale(1) == 1.0f,
          "speed: x4 for the player's teams, the enemy's unchanged");
    port_cheats_set_move_speed(2);
    check(port_map_move_scale(0) == 2.0f, "speed: x2");
    port_cheats_set_move_speed(3);
    check(port_map_move_scale(0) == 1.0f, "speed: a factor other than 1, 2, 4 is x1");
    port_cheats_set_move_speed(4);
    port_cheats_set_enabled(0);
    check(port_map_move_scale(0) == 1.0f, "speed: the master switch off is x1");
}

/* ---- win now ------------------------------------------------------------------------------------------------------- */

static void put_w(MissionScript* sc, int i, int op, int off, unsigned v)
{
    HubCmd* h = (HubCmd*)&sc->cmd[i];

    h->kind = 0;
    h->op = (u8)op;
    h->arg.w[(off - 2) / 2] = (u16)v;
}

#define OFS(i) (0x130 + (i) * 16)

static void test_win(void)
{
    MissionScript* sc = map_get_script();
    HubScript* ctx = hub_get_script();
    char err[200];

    /* a main loop at 100: a condition that calls a lose block, one that calls a block that only wins after a battle, one that calls the
     * win block; then the loop's skip */
    memset(sc, 0, sizeof(*sc));
    sc->cmd[100].kind = 0x4C;
    memset(&sc->cmd[101], 0, 16);
    put_w(sc, 101, 52, 4, OFS(120)); /* if flag: taken -> 120 (lose) */
    put_w(sc, 102, 52, 4, OFS(130)); /* -> 130 (battle, then win) */
    put_w(sc, 103, 50, 4, OFS(140)); /* if base owner: taken -> 140 (win) */
    sc->cmd[104].kind = 0xFF;
    sc->cmd[120].kind = 0x4C;
    put_cmd(sc, 121, 39, 0, 0, 0);   /* end, lost */
    sc->cmd[130].kind = 0x4C;
    put_w(sc, 131, 32, 6, OFS(135)); /* battle: win -> 135 */
    put_cmd(sc, 132, 30, 0, 0, 0);
    put_cmd(sc, 135, 39, 1, 0, 0);
    sc->cmd[140].kind = 0x4C;
    put_cmd(sc, 141, 40, 1, 0, 0);   /* close the windows */
    put_w(sc, 142, 59, 4, 0);        /* if monster owned: taken falls through, not taken -> 150 (a gift that returns) */
    put_w(sc, 142, 59, 6, OFS(150));
    put_cmd(sc, 143, 39, 1, 0, 0);   /* end, won */
    sc->cmd[150].kind = 0x4C;
    put_cmd(sc, 151, 30, 0, 0, 0);

    memset(&g_map, 0, sizeof(g_map));
    g_map.mode = MAPMODE_PLAY;
    memset(ctx, 0, sizeof(*ctx));
    ctx->mode = 4;
    ctx->entry_b = 100;
    ctx->pc = 100;
    g_sys.cur_scene = SCENE_MAP;
    port_cheats_set_enabled(1);

    g_sys.cur_scene = SCENE_HUB;
    check(port_cheats_win_unavailable() != NULL && port_cheats_win_now() == 0, "win: refused outside the map");
    g_sys.cur_scene = SCENE_MAP;
    g_map.mode = MAPMODE_ENGAGE;
    check(port_cheats_win_unavailable() != NULL, "win: refused while a battle starts (map mode 9)");
    g_map.mode = MAPMODE_PLAY;
    g_map.flags = 1;
    check(port_cheats_win_unavailable() != NULL, "win: refused while a message holds the map");
    g_map.flags = 0;
    ctx->pc = 141;
    check(port_cheats_win_unavailable() != NULL, "win: refused while the script runs a block");
    ctx->pc = 100;
    ctx->mode = 5;
    check(port_cheats_win_unavailable() != NULL, "win: refused while the script is not in its main loop (mode 4)");
    ctx->mode = 4;
    check(port_cheats_win_unavailable() == NULL, "win: available at the main loop, map in play");
    check(port_cheats_win_now() == 1, "win: started");
    check(ctx->pc == 140 && ctx->sp == 1 && ctx->stack[0] == OFS(101), "win: the block of the condition that reaches \"end, won\" without a battle is called (pc 140, return to 101), as map_script_call does");

    /* only a battle leads to a win: refused */
    put_w(sc, 103, 50, 4, OFS(120));
    ctx->pc = 100;
    ctx->sp = 0;
    check(port_cheats_win_unavailable() != NULL && strstr(port_cheats_win_unavailable(), "battle") != NULL,
          "win: a mission won only through a battle is refused with the reason");
    /* the win reached through a goto in the block */
    put_w(sc, 103, 50, 6, OFS(160));
    sc->cmd[160].kind = 0x4C;
    put_w(sc, 161, 27, 2, OFS(170));
    put_cmd(sc, 170, 39, 1, 0, 0);
    check(port_cheats_win_unavailable() == NULL, "win: a not-taken target whose block jumps (goto) to the win counts too");
    err[0] = '\0';
    check(port_menu_cheat_op("win_now", err, sizeof(err)) == 0 && ctx->pc == 160, "script: win_now");

    /* Y13's shape: the closing block ends won only when flag 1 is 2 (Mai's team met Joey), else in a loss */
    memset(sc, 0, sizeof(*sc));
    sc->cmd[100].kind = 0x4C;
    put_w(sc, 101, 60, 4, OFS(140)); /* if unit down: taken -> 140 */
    sc->cmd[101].arg[0] = 1;
    sc->cmd[101].arg[1] = 0;
    sc->cmd[102].kind = 0xFF;
    sc->cmd[140].kind = 0x4C;
    put_cmd(sc, 141, 52, 1, 2, 0);   /* if flag 1 == 2 -> 150 */
    put_w(sc, 141, 52, 4, OFS(150));
    put_cmd(sc, 142, 22, 0, 0, 0);   /* a dialogue */
    put_cmd(sc, 143, 39, 0, 0, 0);   /* end, lost */
    sc->cmd[150].kind = 0x4C;
    put_cmd(sc, 151, 39, 1, 0, 0);   /* end, won */
    ctx->pc = 100;
    ctx->sp = 0;
    memset(ctx->flag, 0, sizeof(ctx->flag));
    port_cheats_set_enabled(1);
    check(port_cheats_win_unavailable() != NULL && strstr(port_cheats_win_unavailable(), "Not yet") != NULL,
          "win: a closing block that would end in a loss now is not started (Y13: flag 1 is not 2 yet)");
    ctx->flag[1] = 2;
    check(port_cheats_win_unavailable() == NULL && port_cheats_win_now() == 1 && ctx->pc == 140, "win: ... and is started once the flag says the win is earned");
    /* a flag that the block sets itself before testing it counts */
    ctx->pc = 100;
    ctx->sp = 0;
    ctx->flag[1] = 0;
    put_cmd(sc, 142, 28, 1, 2, 0);   /* set flag 1 = 2 (after the test: no effect on it) */
    check(port_cheats_win_unavailable() != NULL, "win: a flag set after the test does not change the walk");
    put_cmd(sc, 140, 28, 1, 2, 0);   /* set flag 1 = 2 before the test */
    check(port_cheats_win_unavailable() == NULL, "win: a flag the block sets before its test is followed");
    port_cheats_set_enabled(0);
}

/* Every mission script of the disc, loaded through the game's loader (converted to host layout as the game sees it): which win block the
 * cheat would call. y01's is the block at command 264 (Shimon's closing dialogue, Blackland Fire Dragon, "end mission, won"). */
typedef struct WinProbe {
    int calls;
    int ok;
    void* dest;
} WinProbe;

static void win_probe_cb(DvdRequest* req, int ok)
{
    WinProbe* p = (WinProbe*)req->user;

    p->calls++;
    p->ok = ok;
    p->dest = req->dest;
}

static void test_win_disc(void)
{
    static const struct {
        char letter;
        int count;
    } sets[] = { { 'y', 23 }, { 's', 22 }, { 'j', 11 } };
    int k;
    int n;
    int loaded = 0;
    int direct = 0;
    int maps = 0;
    unsigned y01 = 0;
    char none[400];

    none[0] = '\0';
    for (k = 0; k < 3; k++) {
        for (n = 1; n <= sets[k].count; n++) {
            char name[16];
            WinProbe p = { 0 };
            const MissionScript* sc;
            unsigned t;

            snprintf(name, sizeof(name), "%c%02d.lsc", sets[k].letter, n);
            if (dvd_request_queue_simple(0x40000000 | (k * 32 + n), name, NULL, -1, win_probe_cb, &p) == NULL) {
                continue;
            }
            port_dvd_pump();
            if (p.calls != 1 || !p.ok || p.dest == NULL) {
                continue;
            }
            loaded++;
            sc = (const MissionScript*)p.dest;
            if (sc->start_cmd >= 0x130 && sc->start_cmd != 0xFFF0) {
                maps++;
                t = port_cheats_win_target_of(sc);
                if (t != 0) {
                    direct++;
                } else if (strlen(none) < sizeof(none) - 8) {
                    strcat(none, " ");
                    strcat(none, name);
                }
                if (k == 0 && n == 1) {
                    y01 = t;
                }
            }
            game_free(p.dest);
        }
    }
    printf("[selftest] win now: %d of %d mission maps have a win block the cheat can call; none in:%s\n", direct, maps, none[0] ? none : " -");
    check(loaded == 56 && maps == 53, "win now: the 56 scripts load, 53 have a map part (the three story endings have none)");
    check(y01 == 0x130 + 264 * 16, "win now: y01's win block is the one at command 264 (Shimon's closing words, then \"end mission, won\")");
    check(direct >= 40, "win now: most missions have a win block that the main loop calls directly");
}

/* ---- the battle switches ----------------------------------------------------------------------------------------- */

static void test_battle(void)
{
    BattleState* b = &g_battle;
    BattleMonster* mine = &b->side[0].monster[1];
    BattleMonster* foe = &b->side[1].monster[2];
    char err[200];

    port_cheats_set_enabled(1);
    check(port_cheats_damage_mine() == 1 && port_cheats_damage_enemy() == 100 && port_cheats_exp_mult() == 1 && !port_cheats_infinite_energy(),
          "battle v2: all neutral at the start");
    check(port_battle_hp_hook(foe, PORT_HP_HIT, 100, 80) == 80 && port_battle_hp_hook(mine, PORT_HP_HIT, 100, 80) == 80, "battle v2: neutral hooks");

    port_cheats_set_damage_mine(2);
    check(port_battle_hp_hook(foe, PORT_HP_HIT, 100, 80) == 60, "my damage x2: a 20-point hit takes 40");
    port_cheats_set_damage_mine(4);
    check(port_battle_hp_hook(foe, PORT_HP_HIT, 100, 80) == 20, "my damage x4: a 20-point hit takes 80");
    check(port_battle_hp_hook(foe, PORT_HP_HIT, 100, 60) == 0, "my damage x4: down to 0, never below");
    check(port_battle_hp_hook(foe, PORT_HP_STATUS, 100, 80) == 80, "my damage: damage over time is not a hit");
    check(port_battle_hp_hook(foe, PORT_HP_HIT, 100, 100) == 100, "my damage: a hit that did nothing stays nothing");
    check(port_battle_hp_hook(mine, PORT_HP_HIT, 100, 80) == 80, "my damage: the enemy's hits on me are not scaled by it");

    port_cheats_set_damage_enemy(50);
    check(port_battle_hp_hook(mine, PORT_HP_HIT, 100, 80) == 90, "enemy damage x1/2: a 20-point hit takes 10");
    check(port_battle_hp_hook(mine, PORT_HP_HIT, 100, 79) == 90, "enemy damage x1/2: 21 points take 10 (rounded down)");
    port_cheats_set_damage_enemy(0);
    check(port_battle_hp_hook(mine, PORT_HP_HIT, 100, 0) == 100, "enemy damage x0: a hit takes nothing");
    check(port_battle_hp_hook(mine, PORT_HP_DRAIN, 100, 50) == 50, "enemy damage: what my own skill costs me is not the enemy's damage");
    check(port_battle_hp_hook(foe, PORT_HP_HIT, 100, 80) == 20, "enemy damage: my hits are not affected by it");
    port_cheats_set_one_hit(1);
    check(port_battle_hp_hook(foe, PORT_HP_HIT, 100, 99) == 0, "one-hit wins still wins over the multiplier");
    port_cheats_set_one_hit(0);
    port_cheats_set_damage_enemy(70);
    check(port_cheats_damage_enemy() == 100, "enemy damage: only 100, 50 and 0 are taken");

    port_cheats_set_infinite_energy(1);
    check(port_battle_energy_hook(mine, 5, 4) == 5 && port_battle_energy_hook(mine, 5, 0) == 5, "energy: my monster keeps its energy (cost, flee)");
    check(port_battle_energy_hook(mine, 5, 7) == 7, "energy: a gain passes");
    check(port_battle_energy_hook(foe, 5, 3) == 3, "energy: the enemy spends as usual");

    /* experience through the generated battle_add_exp / battle_add_marshal_exp */
    new_story_game();
    {
        ArmySlot* as = army_slot_refresh(SIDE_PLAYER, 0, 0, 1);
        BattleSide* bs = &b->side[0];
        int before;
        int d1;
        int d4;

        if (as == NULL || as->monster[0].roster == NULL) {
            check(0, "experience: an army slot with a monster");
        } else {
            bs->army_slot = 0;
            bs->monster[0].slot = &as->monster[0];
            port_cheats_set_exp_mult(1);
            before = as->monster[0].stats.exp;
            battle_add_exp(0, 0, 10);
            d1 = as->monster[0].stats.exp - before;
            port_cheats_set_exp_mult(4);
            before = as->monster[0].stats.exp;
            battle_add_exp(0, 0, 10);
            d4 = as->monster[0].stats.exp - before;
            check(d1 > 0 && d4 == d1 * 4, "experience x4: a monster's gain (with the game's affinity bonus) is four times the plain one");
            before = as->marshal.exp;
            battle_add_marshal_exp(0, 20);
            check(as->marshal.exp - before == 80, "experience x4: the marshal's 20 is 80");
            port_cheats_set_exp_mult(2);
            before = as->marshal.exp;
            battle_add_marshal_exp(0, 20);
            check(as->marshal.exp - before == 40, "experience x2: the marshal's 20 is 40");
            check(port_battle_exp_hook(1, 0, 10) == 10 && port_battle_exp_hook(0, 0, -5) == -5, "experience: the enemy's and negative amounts pass");
        }
    }
    err[0] = '\0';
    check(port_menu_cheat_op("dmg_mine:2", err, sizeof(err)) == 0 && port_cheats_damage_mine() == 2, "script: dmg_mine:2");
    check(port_menu_cheat_op("dmg_enemy:0", err, sizeof(err)) == 0 && port_cheats_damage_enemy() == 0, "script: dmg_enemy:0");
    check(port_menu_cheat_op("energy:0", err, sizeof(err)) == 0 && !port_cheats_infinite_energy(), "script: energy:0");
    check(port_menu_cheat_op("exp_mult:4", err, sizeof(err)) == 0 && port_cheats_exp_mult() == 4, "script: exp_mult:4");
    check(port_menu_cheat_op("exp_mult", err, sizeof(err)) == -1, "script: a switch without a value is refused");
    port_cheats_set_enabled(0);
    check(port_cheats_damage_mine() == 1 && port_cheats_exp_mult() == 1, "battle v2: the master switch off makes them neutral");
}

int port_selftest_cheats2(void)
{
    failures = 0;
    save_state();
    port_cheats_set_enabled(0);
    test_off();
    test_give();
    test_unlock();
    test_cards();
    test_clock();
    test_win();
    test_win_disc();
    test_battle();
    restore_state();
    check(port_cheats_enabled() == 0 && port_cheats_freeze_clock() == 0 && port_cheats_move_speed() == 1,
          "cheats v2: off again after the test, the game's data put back");
    return failures;
}
