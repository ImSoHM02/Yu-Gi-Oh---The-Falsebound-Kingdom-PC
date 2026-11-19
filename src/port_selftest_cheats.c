/*
 * Self test of the cheats (--selftest, called from port_selftest.c): every action changes what it says and nothing else, the off
 * state changes nothing, derived stats are recomputed, a level is never lowered, the battle hook decides as documented. It runs on
 * the game's own data in the live process (GameData, the battle state, the map's gold counter): all of it is saved first and put
 * back at the end, with the random number state, so the later tests and a following real run see what they would have seen.
 * What it cannot do is a hit in a real battle: tools/checks/cheat_flows.py plays one (docs/cheats.md).
 */
#include "port_cheats.h"

#include <stdio.h>
#include <string.h>

#include <game/battle_types.h>
#include <game/card_data.h>
#include <game/game.h>
#include <game/marshal.h>
#include <game/map.h>

#include "port_menu.h"

extern BattleState g_battle;
extern u32* HSD_RandSeedPtr;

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
static s8 g_saved_scene;
static s32 g_saved_map_gold;
static u32 g_saved_seed;

static void save_state(void)
{
    memcpy(&g_saved_game, &g_game, sizeof(GameData));
    memcpy(&g_saved_battle, &g_battle, sizeof(BattleState));
    g_saved_scene = g_sys.cur_scene;
    g_saved_map_gold = g_map.gold;
    g_saved_seed = *HSD_RandSeedPtr;
}

static void restore_state(void)
{
    memcpy(&g_game, &g_saved_game, sizeof(GameData));
    memcpy(&g_battle, &g_saved_battle, sizeof(BattleState));
    g_sys.cur_scene = g_saved_scene;
    g_map.gold = g_saved_map_gold;
    *HSD_RandSeedPtr = g_saved_seed;
    port_cheats_set_enabled(0);
}

static int level_of_monster(int id)
{
    return exp_to_level(roster_get(SIDE_PLAYER, id)->exp);
}

static int printable(const char* s)
{
    int n = 0;

    for (; *s != '\0'; s++, n++) {
        if (*s < 0x20 || *s > 0x7E) {
            return 0;
        }
    }
    return n > 0;
}

/* A new game at level 5 (the challenge mode's start): ten marshals formed and unlocked, the first monsters owned. Puts three owned
 * monsters into team 0 and builds that team's runtime record (slot 0). Returns the ids in ids[3]. */
static int setup_game(int ids[3])
{
    int i;
    int n = 0;

    game_data_init();
    challenge_roster_init(5);
    for (i = 0; i < ROSTER_COUNT && n < 3; i++) {
        if (monster_is_owned(SIDE_PLAYER, i)) {
            ids[n++] = i;
        }
    }
    if (n < 3) {
        return 0;
    }
    formation_set(SIDE_PLAYER, 0, -1, ids[0], ids[1], ids[2]);
    return army_slot_refresh(SIDE_PLAYER, 0, 0, 1) != NULL;
}

static void test_off_state(const int ids[3])
{
    static PlayerData before; /* about 280 KB with 16-bit ids: not on the stack */
    int slot5_zero;
    ArmySlot* s5 = army_slot_get(SIDE_PLAYER, 5);

    (void)ids;
    g_sys.cur_scene = SCENE_HUB;
    port_cheats_set_enabled(0);
    memcpy(&before, &g_game.player, sizeof(before));
    slot5_zero = s5 != NULL;
    check(port_cheats_enabled() == 0, "cheats are off at the start");
    check(port_cheats_gold_set(5000) == 0 && game_get_gold() == 1000, "off: gold_set does nothing");
    check(strstr(port_cheats_message(), "off") != NULL, "... and says that cheats are off");
    check(port_cheats_gold_add(500) == 0 && game_get_gold() == 1000, "off: gold_add does nothing");
    check(port_cheats_monster_level(PORT_CHEATS_ALL, 0, 99) == -1, "off: the monster level action is refused");
    check(port_cheats_marshal_level(PORT_CHEATS_ALL, 0, 99) == -1, "off: the marshal level action is refused");
    check(memcmp(&before, &g_game.player, sizeof(before)) == 0, "off: the player's data (roster, marshals, formations, unit records) is byte for byte as it was");
    port_cheats_set_invincible(1);
    port_cheats_set_one_hit(1);
    check(port_cheats_invincible() == 0 && port_cheats_one_hit() == 0, "off: the battle switches report off even when set");
    check(port_battle_hp_hook(&g_battle.side[0].monster[0], PORT_HP_HIT, 100, 40) == 40, "off: the hook leaves a loss on the player's side alone");
    check(port_battle_hp_hook(&g_battle.side[1].monster[0], PORT_HP_HIT, 100, 40) == 40, "off: the hook leaves a hit on an enemy alone");
    port_cheats_set_invincible(0);
    port_cheats_set_one_hit(0);
    (void)slot5_zero;
}

static void test_gold(void)
{
    PortCheatsStatus st;

    port_cheats_set_enabled(1);
    g_map.gold = 1234;
    g_sys.cur_scene = SCENE_HUB;
    check(port_cheats_gold_set(5000) == 1 && game_get_gold() == 5000, "gold_set: the game's gold is 5000");
    check(g_map.gold == 1234, "... outside the map scene the map's own counter is left alone");
    check(port_cheats_gold_add(1000) == 1 && game_get_gold() == 6000, "gold_add 1000: 6000");
    check(port_cheats_gold_add(-100000) == 1 && game_get_gold() == 0, "gold_add below zero stops at 0");
    check(port_cheats_gold_set(99999999u) == 1 && game_get_gold() == (int)PORT_CHEATS_GOLD_MAX, "gold_set beyond the maximum stops at 9,999,999");
    port_cheats_status(&st);
    check(st.gold == PORT_CHEATS_GOLD_MAX && st.data_ok && st.why_not == NULL && !st.in_battle, "status: gold, data_ok in the hub");

    g_sys.cur_scene = SCENE_MAP;
    g_map.gold = 777;
    port_cheats_status(&st);
    check(st.gold == 777, "status in the map scene: the map's counter is the player's gold");
    check(port_cheats_gold_set(4000) == 1 && game_get_gold() == 4000 && g_map.gold == 4000, "gold_set in the map scene sets GameData and the map's counter");
    check(port_cheats_gold_add(250) == 1 && game_get_gold() == 4250 && g_map.gold == 4250, "gold_add in the map scene: both");

    g_sys.cur_scene = SCENE_BATTLE;
    check(port_cheats_gold_set(1) == 0 && game_get_gold() == 4250 && strstr(port_cheats_message(), "battle") != NULL, "in a battle: refused, with the reason");
    port_cheats_status(&st);
    check(st.in_battle && !st.data_ok && st.why_not != NULL, "status in a battle: not ok");
    g_sys.cur_scene = SCENE_TITLE;
    check(port_cheats_gold_set(1) == 0 && game_get_gold() == 4250, "on the title screen: refused");
    g_sys.cur_scene = SCENE_TRANSITION;
    check(port_cheats_gold_set(1) == 0, "during a scene change: refused");
    g_sys.cur_scene = SCENE_HUB;
}

static void test_monsters(const int ids[3])
{
    ArmySlot* s0 = army_slot_get(SIDE_PLAYER, 0);
    MonsterRoster* r0 = roster_get(SIDE_PLAYER, ids[0]);
    MonsterRoster* r1 = roster_get(SIDE_PLAYER, ids[1]);
    ArmySlot s5_before;
    ArmySlot* s5 = army_slot_get(SIDE_PLAYER, 5);
    MonsterRoster before0 = *r0;
    MonsterStats expect;
    MonsterStats old_stats = s0->monster[0].stats;
    int outsider = -1;
    int unowned = -1;
    int i;
    int n;
    int sum_before;
    MonsterRoster unowned_before;

    g_sys.cur_scene = SCENE_HUB;
    port_cheats_set_enabled(1);
    memcpy(&s5_before, s5, sizeof(ArmySlot));
    for (i = 0; i < ROSTER_COUNT; i++) {
        if (i == ids[0] || i == ids[1] || i == ids[2]) {
            continue;
        }
        if (outsider < 0 && monster_is_owned(SIDE_PLAYER, i)) {
            outsider = i;
        }
        if (unowned < 0 && !monster_is_owned(SIDE_PLAYER, i)) {
            unowned = i;
        }
    }
    check(level_of_monster(ids[0]) == 5 && level_of_monster(ids[1]) == 5 && s0->monster[0].stats.level == 5, "setup: the team's monsters are level 5");
    check(outsider >= 0 && unowned >= 0, "setup: an owned monster outside the team and a monster that is not owned exist");
    unowned_before = *roster_get(SIDE_PLAYER, unowned);
    s0->monster[0].stats.hp = 7; /* current hit points: must stay */
    old_stats = s0->monster[0].stats;
    sum_before = before0.hp + before0.atk + before0.def;

    check(port_cheats_monster_level(PORT_CHEATS_ONE, ids[0], 30) == 1, "one monster to level 30: 1 raised");
    check(level_of_monster(ids[0]) == 30, "... its level is 30 (experience set, the game's level-up ran)");
    check(r0->hp + r0->atk + r0->def > sum_before && r0->hp >= before0.hp && r0->atk >= before0.atk && r0->def >= before0.def,
          "... its hit points, attack and defence grew (the game's own growth per level)");
    check(s0->monster[0].stats.level == 30, "the team's unit record shows level 30");
    check(s0->monster[0].stats.exp == r0->exp && s0->marshal.exp == s0->marshal_rec->exp, "... its experience copies match the roster (a battle counts up from them)");
    expect = s0->monster[0].stats;
    stats_compute(0, SIDE_PLAYER, s0->marshal_def, s0->marshal_rec, &s0->marshal.level, s0->monster[0].def, r0, &expect);
    check(memcmp(&expect, &s0->monster[0].stats, sizeof(expect)) == 0, "... and every derived stat is what the game computes from the roster now");
    check(s0->monster[0].stats.hp_max > old_stats.hp_max && s0->monster[0].stats.atk > old_stats.atk, "... maximum hit points and attack rose");
    check(s0->monster[0].stats.hp == 7, "... the current hit points stayed (the game's level-up does not heal either)");
    check(level_of_monster(ids[1]) == 5 && s0->monster[1].stats.level == 5, "the other monsters of the team are untouched");

    check(port_cheats_monster_level(PORT_CHEATS_ONE, ids[0], 10) == 0 && level_of_monster(ids[0]) == 30, "a level is never lowered (10 asked, still 30)");
    check(port_cheats_monster_level(PORT_CHEATS_ONE, 0xB1, 50) == -1, "an id past the roster is refused");
    check(port_cheats_monster_level(PORT_CHEATS_ONE, unowned, 50) == -1 && memcmp(&unowned_before, roster_get(SIDE_PLAYER, unowned), sizeof(MonsterRoster)) == 0,
          "a monster the player does not have is refused and untouched");

    n = port_cheats_monster_level(PORT_CHEATS_TEAMS, 0, 20);
    check(n == 2 && level_of_monster(ids[1]) == 20 && level_of_monster(ids[2]) == 20 && level_of_monster(ids[0]) == 30, "the teams' monsters to level 20: the two below it are raised, the one above stays");
    check(level_of_monster(outsider) == 5, "... a monster outside every team is untouched");
    check(s0->monster[1].stats.level == 20 && s0->monster[2].stats.level == 20, "... their unit records follow");

    n = port_cheats_monster_level(PORT_CHEATS_ALL, 0, 99);
    check(n >= 3 && level_of_monster(outsider) == 99 && level_of_monster(ids[0]) == 99 && level_of_monster(ids[2]) == 99, "every owned monster to level 99");
    check(memcmp(&unowned_before, roster_get(SIDE_PLAYER, unowned), sizeof(MonsterRoster)) == 0, "... a monster that is not owned is untouched");
    check(r0->hp <= 9999 && r0->atk <= 9999 && r0->def <= 9999, "... the stats stay within the game's cap of 9999");
    check(memcmp(&s5_before, s5, sizeof(ArmySlot)) == 0, "a unit record that was never built is not touched");
    check(port_cheats_monster_level(PORT_CHEATS_ALL, 0, 99) == 0, "again: nobody is below 99, nothing is raised");
    check(port_cheats_monster_level(PORT_CHEATS_ONE, ids[1], 500) == 0 && level_of_monster(ids[1]) == 99, "a level above 99 asks for 99");

    g_sys.cur_scene = SCENE_BATTLE;
    check(port_cheats_monster_level(PORT_CHEATS_ALL, 0, 99) == -1 && strstr(port_cheats_message(), "battle") != NULL, "in a battle: refused");
    g_sys.cur_scene = SCENE_HUB;
    (void)r1;
}

static void test_marshals(void)
{
    ArmySlot* s0 = army_slot_get(SIDE_PLAYER, 0);
    MarshalRec* rec0 = marshal_rec_get(SIDE_PLAYER, 0);
    MarshalRec* rec1 = marshal_rec_get(SIDE_PLAYER, 1);
    MarshalRec before0 = *rec0;
    MarshalRec locked_before;
    MarshalRec* rec2 = marshal_rec_get(SIDE_PLAYER, 2);
    int n;
    int lvl0 = exp_to_level(rec0->exp);

    g_sys.cur_scene = SCENE_HUB;
    port_cheats_set_enabled(1);
    check(lvl0 == 5 && s0->marshal.level == 5, "setup: the first marshal is level 5");
    check(port_cheats_marshal_level(PORT_CHEATS_ONE, 0, 60) == 1 && exp_to_level(rec0->exp) == 60, "one marshal to level 60");
    check(rec0->battle_power >= before0.battle_power && rec0->life_power >= before0.life_power && rec0->action_power >= before0.action_power &&
              rec0->battle_power + rec0->life_power + rec0->action_power > before0.battle_power + before0.life_power + before0.action_power,
          "... its stats grew by the game's own routine");
    check(s0->marshal.level == 60 && s0->marshal.exp == rec0->exp, "... the team's unit record shows level 60");
    check(exp_to_level(rec1->exp) == 5, "... another marshal is untouched");
    check(port_cheats_marshal_level(PORT_CHEATS_ONE, 0, 20) == 0 && exp_to_level(rec0->exp) == 60, "a level is never lowered");
    check(port_cheats_marshal_level(PORT_CHEATS_ONE, 12, 20) == 0, "a slot past the ten teams raises nobody");

    locked_before = *rec2;
    rec2->unlocked = 0;
    locked_before.unlocked = 0;
    n = port_cheats_marshal_level(PORT_CHEATS_ALL, 0, 25);
    check(n >= 1 && exp_to_level(rec1->exp) == 25, "all marshals to level 25: the unlocked ones below it are raised");
    check(exp_to_level(rec0->exp) == 60, "... the one above stays");
    check(memcmp(&locked_before, rec2, sizeof(MarshalRec)) == 0, "... a locked marshal is untouched");
}

static void test_names(void)
{
    PortCheatsMonster list[200];
    PortCheatsMarshal marshals[16];
    PortCheatsStatus st;
    int n;
    int nm;
    int named = 0;
    int i;

    g_sys.cur_scene = SCENE_HUB;
    port_cheats_status(&st);
    n = port_cheats_monster_list(list, 200);
    check(n == st.owned && n >= 3, "the roster list has the owned monsters (as many as the status says)");
    for (i = 0; i < n && i < 200; i++) {
        named += printable(list[i].name);
    }
    check(named == n, "every owned monster's name decodes to printable ASCII from the game's text bank");
    for (i = 0; i < 3 && i < n; i++) {
        printf("[selftest] cheats: monster #%d (card %d) is \"%s\", level %d\n", list[i].id, list[i].card, list[i].name, list[i].level);
    }
    nm = port_cheats_marshal_list(marshals, 16);
    check(nm >= 1 && nm <= 10 && printable(marshals[0].name), "the marshal list has the ten teams' marshals with names");
    if (nm >= 1) {
        printf("[selftest] cheats: team 0's marshal #%d is \"%s\", level %d\n", marshals[0].marshal, marshals[0].name, marshals[0].level);
    }
}

static void test_hook(void)
{
    BattleMonster* mine = &g_battle.side[0].monster[1];
    BattleMonster* foe = &g_battle.side[1].monster[2];
    BattleMonster elsewhere;
    PortCheatsStats stats0;
    PortCheatsStats stats1;

    memset(&elsewhere, 0, sizeof(elsewhere));
    port_cheats_set_enabled(1);
    port_cheats_stats(&stats0);

    check(port_cheats_invincible() == 0 && port_cheats_one_hit() == 0, "the battle switches are off until they are turned on");
    check(port_battle_hp_hook(mine, PORT_HP_HIT, 100, 40) == 40 && port_battle_hp_hook(foe, PORT_HP_HIT, 100, 40) == 40, "master on, switches off: the hook changes nothing");

    port_cheats_set_invincible(1);
    check(port_cheats_invincible() == 1, "invincible on");
    check(port_battle_hp_hook(mine, PORT_HP_HIT, 100, 40) == 100, "invincible: a hit on my monster leaves its 100 points");
    check(port_battle_hp_hook(mine, PORT_HP_HIT, 100, 0) == 100, "invincible: a hit that would defeat it leaves its points too");
    check(port_battle_hp_hook(mine, PORT_HP_STATUS, 100, 90) == 100, "invincible: damage over time as well");
    check(port_battle_hp_hook(mine, PORT_HP_DRAIN, 100, 50) == 100, "invincible: points a skill takes from my own monsters as well");
    check(port_battle_hp_hook(mine, PORT_HP_HIT, 100, 100) == 100 && port_battle_hp_hook(mine, PORT_HP_HIT, 100, 150) == 150, "invincible: no loss and gains pass through");
    check(port_battle_hp_hook(foe, PORT_HP_HIT, 100, 40) == 40, "invincible: a hit on an enemy monster is not touched");
    check(port_battle_hp_hook(&elsewhere, PORT_HP_HIT, 100, 40) == 40, "a BattleMonster that is not in the battle state is not touched");

    port_cheats_set_invincible(0);
    port_cheats_set_one_hit(1);
    check(port_cheats_one_hit() == 1, "one-hit on");
    check(port_battle_hp_hook(foe, PORT_HP_HIT, 100, 40) == 0, "one-hit: a hit on an enemy monster leaves it with 0");
    check(port_battle_hp_hook(foe, PORT_HP_HIT, 100, 100) == 0, "one-hit: even a hit that did no damage defeats it");
    check(port_battle_hp_hook(foe, PORT_HP_STATUS, 100, 90) == 90, "one-hit: damage over time is not a hit");
    check(port_battle_hp_hook(foe, PORT_HP_DRAIN, 100, 50) == 50, "one-hit: points an enemy skill takes from its own monsters are not a hit");
    check(port_battle_hp_hook(foe, PORT_HP_HIT, 0, 0) == 0, "one-hit: an enemy monster that is already defeated stays 0");
    check(port_battle_hp_hook(mine, PORT_HP_HIT, 100, 40) == 40, "one-hit alone: my monsters lose points as usual");

    port_cheats_set_invincible(1);
    check(port_battle_hp_hook(mine, PORT_HP_HIT, 100, 40) == 100 && port_battle_hp_hook(foe, PORT_HP_HIT, 100, 40) == 0, "both on: my side is safe and the enemy falls to one hit");

    port_cheats_stats(&stats1);
    check(stats1.blocked - stats0.blocked == 5 && stats1.one_hits - stats0.one_hits == 3, "the counters: 5 losses undone, 3 enemies defeated by a first hit");

    port_cheats_set_enabled(0);
    check(port_cheats_invincible() == 0 && port_cheats_one_hit() == 0 && port_battle_hp_hook(foe, PORT_HP_HIT, 100, 40) == 40,
          "the master switch off turns both off for good (they are off again when it is turned back on)");
    port_cheats_set_enabled(1);
    check(port_cheats_invincible() == 0 && port_cheats_one_hit() == 0, "... a switch is not remembered across the master switch");
}

/* The ops of --menu-script's cheat=<op> and --autoplay's CHEAT line (port_menu_cheat_op), which are what the flows drive. */
static void test_script_ops(void)
{
    char err[200];
    int ids[3];
    int outsider = -1;
    int i;
    MarshalRec* rec0;
    MarshalRec* rec1;

    if (!setup_game(ids)) {
        check(0, "script ops: a new game could be set up");
        return;
    }
    for (i = 0; i < ROSTER_COUNT && outsider < 0; i++) {
        if (i != ids[0] && i != ids[1] && i != ids[2] && monster_is_owned(SIDE_PLAYER, i)) {
            outsider = i;
        }
    }
    rec0 = marshal_rec_get(SIDE_PLAYER, 0);
    rec1 = marshal_rec_get(SIDE_PLAYER, 1);
    g_sys.cur_scene = SCENE_HUB;
    port_cheats_set_enabled(0);
    err[0] = '\0';
    check(port_menu_cheat_op("gold_set:1234", err, sizeof(err)) == 0 && game_get_gold() == 1000, "script: gold_set with the master switch off changes nothing");
    check(port_menu_cheat_op("on", err, sizeof(err)) == 0 && port_cheats_enabled() == 1, "script: on");
    check(port_menu_cheat_op("gold_set:1234", err, sizeof(err)) == 0 && game_get_gold() == 1234, "script: gold_set:1234");
    check(port_menu_cheat_op("gold_add:66", err, sizeof(err)) == 0 && game_get_gold() == 1300, "script: gold_add:66");
    {
        char op[40];

        snprintf(op, sizeof(op), "monster:%d:40", ids[0]);
        check(port_menu_cheat_op(op, err, sizeof(err)) == 0 && level_of_monster(ids[0]) == 40 && level_of_monster(ids[1]) == 5, "script: monster:ID:40 raises that monster only");
    }
    check(port_menu_cheat_op("monsters:teams:50", err, sizeof(err)) == 0 && level_of_monster(ids[1]) == 50 && level_of_monster(ids[2]) == 50 &&
              level_of_monster(ids[0]) == 50 && level_of_monster(outsider) == 5,
          "script: monsters:teams:50 raises the team's monsters and not the others");
    check(port_menu_cheat_op("monsters:all:60", err, sizeof(err)) == 0 && level_of_monster(outsider) == 60 && exp_to_level(rec0->exp) == 5,
          "script: monsters:all:60 raises every monster and leaves the marshals alone");
    check(port_menu_cheat_op("marshal:0:45", err, sizeof(err)) == 0 && exp_to_level(rec0->exp) == 45 && exp_to_level(rec1->exp) == 5 && level_of_monster(outsider) == 60,
          "script: marshal:0:45 raises team 0's marshal only");
    check(port_menu_cheat_op("marshals:all:55", err, sizeof(err)) == 0 && exp_to_level(rec0->exp) == 55 && exp_to_level(rec1->exp) == 55,
          "script: marshals:all:55 raises every marshal");
    check(port_menu_cheat_op("invincible:1", err, sizeof(err)) == 0 && port_cheats_invincible() == 1 && port_cheats_one_hit() == 0, "script: invincible:1");
    check(port_menu_cheat_op("onehit:1", err, sizeof(err)) == 0 && port_cheats_one_hit() == 1, "script: onehit:1");
    check(port_menu_cheat_op("onehit:0", err, sizeof(err)) == 0 && port_cheats_one_hit() == 0 && port_cheats_invincible() == 1, "script: onehit:0");
    check(port_menu_cheat_op("off", err, sizeof(err)) == 0 && port_cheats_enabled() == 0 && port_cheats_invincible() == 0, "script: off");
    err[0] = '\0';
    check(port_menu_cheat_op("frobnicate:1", err, sizeof(err)) == -1 && strstr(err, "unknown cheat") != NULL, "script: an unknown op is refused with a message");
    check(port_menu_set_script("3:cheat=gold_set:5,9:cheat=on,12:cheat=monsters:all:99", err, sizeof(err)) == 0, "--menu-script accepts cheat=... items");
    check(port_menu_set_script("3:cheat=nonsense", err, sizeof(err)) == -1 && strstr(err, "unknown cheat") != NULL, "--menu-script refuses an unknown cheat op when it is read");
    port_menu_set_script("", err, sizeof(err));
}

int port_selftest_cheats(void)
{
    int ids[3];

    failures = 0;
    save_state();
    port_cheats_set_enabled(0);
    if (!setup_game(ids)) {
        check(0, "setup: a new game with three owned monsters");
        restore_state();
        return failures;
    }
    test_off_state(ids);
    test_gold();
    test_monsters(ids);
    test_marshals();
    test_names();
    test_hook();
    test_script_ops();
    restore_state();
    check(port_cheats_enabled() == 0, "the cheats are off again after the test, and the game's data is put back");
    return failures;
}
