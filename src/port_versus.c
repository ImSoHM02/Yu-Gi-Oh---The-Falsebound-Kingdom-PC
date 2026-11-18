/*
 * The versus session in the game (port_versus.h, docs/versus-core.md).
 *
 * The run boots into the debug-menu root (scene -1; port_debug_menu.c asks port_vs_boot_pending), which is never shown: the backdrop
 * (port_versus_ui.cpp) covers the window and the local pad is blocked there, so the menu's LOAD/SAVE rows cannot be reached. Every
 * round is the debug menu's BATTLE row done by the port, as --start-battle does it (port_mission_select.c run_battle): both teams are
 * built with the game's own set-up calls (the ones debug_duel_setup makes for challenge mode's foes), the arena and the time go into the
 * debug values, both random states are set from the session seed, and scene 3 is pushed. Its end pops back to the root, where the
 * result is read (battle_get_winner, the scores, fled, the monsters standing) and the next round starts.
 *
 * The stat rolls: roster_init_from_def grows a monster's stats with HSD_Rand. Before each monster's roll the generator is set from
 * (seed, monster id, level), so a monster at a level has the same stats in every round of the series, on both sides (a mirror match is
 * fair) and on both PCs.
 */
#include "port_versus.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <game/battle.h>
#include <game/battle_types.h>
#include <game/card.h>
#include <game/card_data.h>
#include <game/dvd_file.h>
#include <game/event.h>
#include <game/fade.h>
#include <game/game.h>
#include <game/marshal.h>
#include <game/model.h>
#include <game/save.h>
#include <game/scene_def.h>
#include <game/scene.h>

#include "port_input.h"
#include "port_loop.h"
#include "port_menu.h"
#include "port_net.h"
#include "port_state_hash.h"
#include "port_vs_online.h"
#include "port_vs_view.h"

extern BattleState g_battle;
extern u32* HSD_RandSeedPtr;

#define VS_QUIET_TICKS 60 /* the root must be quiet (no scene switch, fade or load) this long before the first round */
#define VS_TICKS_PER_SECOND 30
#define VS_SIDE1_ARMY_SLOT PORT_VS_SIDE1_ARMY_SLOT
#define TAG_STAT 0x53544154u
#define TAG_HSD 0x48534452u
#define TAG_CRND 0x43524E44u

static struct {
    int phase;
    int local;
    PortVsSession s;
    PortVsSeries series;
    GameData* snapshot;
    int quiet;          /* consecutive quiet ticks at the root */
    int round;          /* rounds started */
    int battle_seen;    /* scene 3 was entered since the push */
    int push_frame;
    int cap_hit;        /* the stalemate cap answered 1 */
    int blocking;       /* the local pad is blocked by the session */
    int prev_slots[2][3]; /* the model slots of the last round's monsters (the reset empties them) */
    int have_prev_slots;
    int timer_acting;   /* the acting mask the turn timer counts for */
    int timer_ticks;
    int timer_fired;
    int quit;
    int exit_status;
    const PortVsObserver* obs;
    int forfeit_pending;  /* player + 1 whose forfeit waits for the battle's end (OV4: a disconnect during a battle) */
    int round_seed_set;   /* OV4: the next round's random states from round_seed */
    uint32_t round_seed;
    int local_side;       /* online: the side this PC's own player has (0 host, 1 guest; port_vs_set_local_side) */
    int forfeit_why;      /* PortVsGone: why the forfeiting player went (the end screen's and the backdrop's wording) */
    int gone_phase;       /* OV4X: the last battle phase the gone side was seen in by the menu-back hook (-1 none yet) */
    int gone_trail;       /* phase lines logged for it */
    int gone_backs;       /* frames the hook answered B */
} g;

void port_vs_set_observer(const PortVsObserver* o)
{
    g.obs = o;
}

/* ---- the battle hooks' port side -------------------------------------------------------------------------------------- */

static int in_battle_session(void)
{
    return g.phase == PORT_VS_BATTLE || g.phase == PORT_VS_STARTING;
}

int port_vs_battle_pad_port(int side)
{
    if (g.phase == PORT_VS_OFF) {
        return 0; /* the original: every battle read is port 0 */
    }
    if (!g.local && g.local_side == 1 && !port_net_lockstep_active()) {
        /* online, after the connection ended (a forfeit, a claim): the game reads this PC's own pads again, so the guest's controller
         * (port 0) goes on driving the guest's side, and the gone host's side reads port 1 (no controller, or a second local one) */
        return side ^ 1;
    }
    return side == 1 ? 1 : 0; /* side 0 = player 1 = port 0 (online: the host's stream), side 1 = player 2 = port 1 (the guest's) */
}

void port_vs_set_local_side(int side)
{
    g.local_side = side == 1 ? 1 : 0;
}

int port_vs_battle_pad_mask(void)
{
    return g.phase == PORT_VS_OFF ? 0x1 : 0x3;
}

int port_vs_battle_force_end(void)
{
    /* order_head counts the queue rounds started (battle_queue_next increments it each time the queue is rebuilt; 0 at battle_enter).
     * With the cap at N the battle ends, by score through its own result path, when round N + 1 would start. */
    if (in_battle_session() && g.forfeit_pending != 0) {
        /* a player left: the battle ends by score before the next turn (battle_queue_next asks battle_can_continue). Not while a
         * computer side decides (0x10-0x12): battle_update takes `acting` from battle_queue_next every tick, and phase 0x12 waits
         * for the command banner, which fades in only while `acting` is set, so a 0 there held the battle in 0x12 for ever (OV6's
         * disconnect run: both sides computers, the guest killed in its 0x12). The decision ends in a few ticks and the force-end
         * then takes effect as during any action. */
        return !(g_battle.phase >= 0x10 && g_battle.phase <= 0x12);
    }
    if (!in_battle_session() || g.s.rules.stalemate_cap == 0 || g_battle.order_head <= g.s.rules.stalemate_cap) {
        return 0;
    }
    if (!g.cap_hit) {
        printf("[versus] round %d: the stalemate cap (%d queue rounds) ends the battle\n", g.round, g.s.rules.stalemate_cap);
    }
    g.cap_hit = 1;
    return 1;
}

int port_vs_battle_turn_timeout(int side)
{
    if (!in_battle_session() || g.s.rules.turn_time == 0 || side < 0 || side > 1) {
        return 0;
    }
    if (g.s.player[side].controller == PORT_VS_COMPUTER || ((g.timer_acting >> (side * 8)) & 7) == 0) {
        return 0;
    }
    if (g.timer_ticks < g.s.rules.turn_time * VS_TICKS_PER_SECOND) {
        return 0;
    }
    if (!g.timer_fired) {
        g.timer_fired = 1;
        printf("[versus] round %d: side %d's turn time (%d s) is up: the monster waits\n", g.round, side, g.s.rules.turn_time);
    }
    return 1;
}

/* The phases in which a side is choosing (its rows, target markers or formation window draw): the command menu 5 and its steps 6-7,
 * the card list 8, the information window 9 / 0x7D / 0x7E, an item card's target 0xD, the target choice 0x13-0x16. */
static int choosing_phase(int phase)
{
    return (phase >= 5 && phase <= 9) || phase == 0xD || (phase >= 0x13 && phase <= 0x16) || phase == 0x7D || phase == 0x7E;
}

int port_vs_battle_hide_menu(int side)
{
    if (!in_battle_session() || side < 0 || side > 1 || g.s.player[side].hide_menu == 0) {
        return 0;
    }
    /* DVSVIEW also hides the pointing hand (model slot 0x27, asked every tick) with this answer: only while that side is choosing, or
     * while its command block still fades out (info_fade / info_detail_fade), so during its action the hand shows as for a computer side. The
     * rows and markers draw only in these phases, so they stay hidden; the hand's flag is read by its draw alone (no state effect). */
    return choosing_phase(g_battle.phase) || g_battle.info_fade != 0 || g_battle.info_detail_fade != 0;
}

int port_vs_battle_skip_results(void)
{
    /* D4 (DVSVIEW): no side-0 result view in online versus, the win screen (port_vs_view.c) instead. Constant for the whole battle and
     * the same on both PCs: it changes the ticks before the pop and the level-up draws. */
    return in_battle_session() && port_vso_active();
}

int port_vs_battle_view_side(void)
{
    return port_vs_view_side(); /* D7: draw only, it differs between the two PCs */
}

int port_vs_cpu_back_phase(int phase)
{
    /* the command sub-menus that wait on the pad (battle_turn_step): 8 the card list, 0x13-0x16 the target choice, 0x7D the information
     * window and 0x7E its detail page; their B goes back towards 5. Never 5 itself (B is Wait there) nor the computer's or action phases */
    return phase == 8 || (phase >= 0x13 && phase <= 0x16) || phase == 0x7D || phase == 0x7E;
}

int port_vs_battle_cpu_menu_back(int side, int phase)
{
    int answer;

    /* only the side whose player went (a forfeit during the battle: Leave, a lost connection, a claim), which port_vs_forfeit handed to
     * the computer; a side that was the computer from the start never enters a sub-menu */
    if (!in_battle_session() || side < 0 || side > 1 || g.forfeit_pending != side + 1) {
        return 0;
    }
    answer = port_vs_cpu_back_phase(phase);
    if (answer) {
        g.gone_backs++;
    }
    if (phase != g.gone_phase && g.gone_trail < 24) {
        /* the trail of the gone side (the tests read it): a sub-menu, back to 5, then the computer's 0x10-0x12 */
        printf("[versus] round %d: side %d (handed to the computer) in phase %02X%s\n", g.round, side, (unsigned)phase,
               answer ? ": the frame reads as B" : phase == 5 ? ": the command menu, the computer takes the turn" : "");
        g.gone_phase = phase;
        g.gone_trail++;
    }
    return answer;
}

/* DVSHOOKS: the decomp's optional hook pointers (battle.h, TARGET_PC; NULL keeps the original). They are set only while a session
 * runs and cleared at its end, so story and challenge battles never see them. */
static s32 hook_pad_port(s32 side)
{
    return port_vs_battle_pad_port(side);
}

static u32 hook_pad_mask(void)
{
    return (u32)port_vs_battle_pad_mask();
}

static s32 hook_force_end(void)
{
    return port_vs_battle_force_end();
}

static s32 hook_hide_menu(s32 side)
{
    return port_vs_battle_hide_menu(side);
}

static s32 hook_skip_results(void)
{
    return port_vs_battle_skip_results();
}

static s32 hook_view_side(void)
{
    return port_vs_battle_view_side();
}

static MtxPtr hook_screen_view(MtxPtr view)
{
    return port_vs_view_screen_view(view); /* D9: the turned guest's popups and target markers (draw only) */
}

static s32 hook_turn_timeout(s32 side)
{
    return port_vs_battle_turn_timeout(side);
}

static s32 hook_cpu_menu_back(s32 side, s32 phase)
{
    return port_vs_battle_cpu_menu_back(side, phase);
}

static void install_hooks(int on)
{
    battle_pad_port_hook = on ? hook_pad_port : NULL;
    battle_pad_mask_hook = on ? hook_pad_mask : NULL;
    battle_force_end_hook = on ? hook_force_end : NULL;
    battle_hide_menu_hook = on ? hook_hide_menu : NULL;
    battle_turn_timeout_hook = on ? hook_turn_timeout : NULL;
    battle_cpu_menu_back_hook = on ? hook_cpu_menu_back : NULL; /* DVSBACK: a gone side inside a sub-menu backs out to phase 5 */
    battle_skip_results_hook = on ? hook_skip_results : NULL;   /* DVSVIEW D4: the win screen instead of side 0's result windows */
    battle_view_side_hook = on ? hook_view_side : NULL;         /* DVSVIEW D7: the guest's plates at the bottom */
    battle_screen_view_hook = on ? hook_screen_view : NULL;     /* D9: the popups and markers follow the turned view */
}

/* The turn timer: logic ticks since the command menu opened for the acting monster (both PCs count the same in lockstep). */
static int menu_phase(int phase)
{
    return phase == 5 || phase == 6 || phase == 7 || phase == 8 || (phase >= 0x13 && phase <= 0x16) || phase == 0x7E;
}

static void timer_tick(void)
{
    if (g_sys.cur_scene != SCENE_BATTLE || !menu_phase(g_battle.phase)) {
        g.timer_acting = 0;
        g.timer_ticks = 0;
    } else if (g_battle.acting != g.timer_acting) {
        /* a new turn counts from its first tick in phase 5, the command menu (the computer's turns pass the target phases, never 5) */
        g.timer_acting = g_battle.phase == 5 ? g_battle.acting : 0;
        g.timer_ticks = 0;
        g.timer_fired = 0;
        if (g.timer_acting != 0 && g.s.rules.turn_time != 0 && g.s.player[(g.timer_acting & 0x700) != 0].controller != PORT_VS_COMPUTER) {
            printf("[versus] frame %d: the command menu is open for acting mask %X: the turn time runs\n", g_port_game_frame,
                   (unsigned)g_battle.acting);
        }
    } else {
        g.timer_ticks++;
    }
}

/* ---- the team build ------------------------------------------------------------------------------------------------- */

static void build_team(int side, const PortVsTeam* t, int army_slot)
{
    int i;
    int k;

    /* the side's whole roster at level 1 and no formation, as the game's own reset of a side does (debug_duel_setup) */
    MON_FOR_ROSTER(i) {
        roster_init_from_def(1, monster_def_get(i), roster_get(side, i));
    }
    for (i = 0; i < MARSHAL_SLOTS; i++) {
        marshal_set_unlocked(side, i, 0);
        marshal_set_army_slot(side, i, 8);
        formation_set(side, i, MARSHAL_COUNT, MONSTER_NONE, MONSTER_NONE, MONSTER_NONE);
    }
    marshal_init_level(t->marshal_level, marshal_def_get(t->marshal), marshal_rec_get(side, 0));
    for (k = 0; k < 3; k++) {
        const PortVsMonster* m = &t->monster[k];
        MonsterRoster* r = roster_get(side, m->id);
        int n = 0;
        int c;

        *HSD_RandSeedPtr = port_vs_derive(g.s.seed, TAG_STAT, m->id, m->level); /* the roll of this monster at this level */
        roster_init_from_def(m->level, monster_def_get(m->id), r);
        for (c = 0; c < 3 && r != NULL; c++) {
            const SkillDef* sk = m->card[c] != 0xFF ? skill_def_get(m->card[c]) : NULL;

            if (sk != NULL) {
                r->skill[n].id = m->card[c];
                r->skill[n].uses = sk->max_uses; /* full uses, as the game's own set-ups give them */
                n++;
            }
        }
    }
    formation_set(side, 0, t->marshal, t->monster[0].id, t->monster[1].id, t->monster[2].id);
    marshal_set_unlocked(side, 0, 1);
    marshal_set_army_slot(side, 0, army_slot);
    for (k = 0; k < 3; k++) {
        monster_set_owned(side, t->monster[k].id, 1);
        roster_set_formation(side, t->monster[k].id, 0);
    }
    army_slot_refresh(side, army_slot, 0, 1); /* init 1: full HP and card uses (stats_compute) */
    battle_side_set_army_slot(side, army_slot);
}

/* The self test's view of the build (port_selftest_versus.c): both teams of `s` into GameData, as a round does. */
void port_vs_test_build(const PortVsSession* s)
{
    PortVsSession saved = g.s;

    g.s = *s;
    build_team(0, &s->player[0].team, 0);
    build_team(1, &s->player[1].team, VS_SIDE1_ARMY_SLOT);
    g.s = saved;
}

/* ---- the round loop -------------------------------------------------------------------------------------------------- */

static int root_quiet(void)
{
    const GameSysState* s = &g_sys;

    return s->cur_scene == SCENE_DEBUG_MENU && s->cur_scene == s->scene_stack[s->stack_depth] && s->fade_state == 0 &&
           fade_frames_left(0) < 0 && sys_paused_get() == 0 && s->save_busy == 0 && evt_is_running() == 0 &&
           dvd_request_find(0, 1) == NULL && dvd_any_pending() == 0;
}

static void set_blocking(int on)
{
    if (on == g.blocking) {
        if (on) {
            port_input_set_blocked(1); /* again every tick: the settings menu sets its own value when it draws */
        }
        return;
    }
    g.blocking = on;
    if (on) {
        port_input_set_blocked(1);
    } else if (!port_menu_is_open()) {
        port_input_set_blocked(0);
    }
}

static void begin_round(int frame)
{
    const PortVsRules* r = &g.s.rules;
    int arena = port_vs_next_arena(&g.s, &g.series);
    uint32_t idx;
    uint32_t hsd;
    uint32_t crand;
    int side;
    int i;

    if (g.s.round_reset && g.have_prev_slots) {
        /* The per-round reset: battle_setup_models loads a model only when its slot holds another one (model_get_id), so the last round's
         * monsters stay resident with their fade-in finished, and the intro's wait (battle_update, fl.wait_load: every living monster's
         * alpha at 0x80) ends early, which shifts the random stream (docs/multiplayer-plan.md section 1). Emptying the slots with the
         * game's own call for an unused one (model_empty(slot, MODEL_ID_NONE), as battle_setup_models does for a missing monster) makes
         * every round load and fade in its monsters as the first did. */
        for (side = 0; side < 2; side++) {
            for (i = 0; i < 3; i++) {
                model_empty(g.prev_slots[side][i], MODEL_ID_NONE);
            }
        }
    }
    build_team(0, &g.s.player[0].team, 0);
    build_team(1, &g.s.player[1].team, VS_SIDE1_ARMY_SLOT);
    for (side = 0; side < 2; side++) {
        battle_side_set_cpu(side, g.s.player[side].controller == PORT_VS_COMPUTER);
    }
    game_set_terrain(7);
    game_set_terrain_bonus(7); /* the neutral terrain as the debug menu's ROUTE row leaves it; battle_enter sets the arena's */
    game_set_time_of_day(r->time);
    dbg_var_set(3, arena);
    dbg_var_set(7, r->time);
    idx = g.s.test_same_seed ? 0u : (uint32_t)g.series.played;
    hsd = port_vs_derive(g.s.seed, TAG_HSD, idx, 0);
    crand = port_vs_derive(g.s.seed, TAG_CRND, idx, 0);
    if (g.round_seed_set) {
        /* online: the round's own commit-reveal seed (port_vs_set_round_seed), so neither player knows the round's rolls before both have
         * committed to their teams */
        hsd = port_vs_derive(g.round_seed, TAG_HSD, 0, 0);
        crand = port_vs_derive(g.round_seed, TAG_CRND, 0, 0);
        g.round_seed_set = 0;
    }
    port_state_rand_set(hsd, crand); /* last: nothing between here and the push draws */
    install_hooks(1);
    scene_request_push(SCENE_BATTLE, 0); /* the BATTLE row's own request: scene_enter calls battle_enter(kind, debug_var[3], debug_var[7] % 3) */
    g.round++;
    g.phase = PORT_VS_BATTLE;
    g.battle_seen = 0;
    g.push_frame = frame;
    g.cap_hit = 0;
    g.timer_acting = 0;
    g.timer_ticks = 0;
    printf("[versus] round %d starts: arena %d, %s, %s (%s) against %s (%s), random states %08X/%08X\n", g.round, arena,
           r->time == 0 ? "day" : r->time == 1 ? "evening" : "night", g.s.player[0].name,
           g.s.player[0].controller == PORT_VS_COMPUTER ? "computer" : "human", g.s.player[1].name,
           g.s.player[1].controller == PORT_VS_COMPUTER ? "computer" : "human", (unsigned)hsd, (unsigned)crand);
}

static void restore_game(void)
{
    if (g.snapshot != NULL) {
        memcpy(&g_game, g.snapshot, sizeof(g_game));
        free(g.snapshot);
        g.snapshot = NULL;
    }
}

static void finish_series(void)
{
    const PortVsSeries* s = &g.series;

    g.phase = PORT_VS_OVER;
    printf("[versus] series over: %s; %d-%d, %d for nobody, %d rounds played\n",
           s->outcome == PORT_VS_WON       ? (s->winner == 0 ? "player 1 wins" : "player 2 wins")
           : s->outcome == PORT_VS_DRAWN   ? "drawn"
           : s->outcome == PORT_VS_FORFEIT ? (s->forfeit == 0 ? "player 1 forfeits" : "player 2 forfeits")
                                           : "ended",
           s->wins[0], s->wins[1], s->nobody, s->played);
    if (s->outcome == PORT_VS_FORFEIT && s->forfeit >= 0 && s->forfeit <= 1) {
        char title[96];
        char detail[160];

        char heading[160];

        /* the wording the end screen's heading (port_menu_versus.cpp draw_end) and the backdrop show (the tests read it): one verdict */
        port_vs_forfeit_verdict(heading, (int)sizeof(heading));
        port_vs_backdrop_text(title, (int)sizeof(title), detail, (int)sizeof(detail));
        printf("[versus] forfeit wording: heading \"%s\", backdrop \"%s\"\n", heading, title);
    }
    if (g.obs != NULL && g.obs->series_over != NULL) {
        g.exit_status = g.obs->series_over();
    }
    if (g.s.at_end == PORT_VS_END_TITLE) {
        port_vs_end(1);
    } else if (g.s.at_end == PORT_VS_END_QUIT) {
        port_vs_end(0);
        g.quit = 1;
    }
}

static const char* how_text(int how)
{
    static const char* const k[] = { "one side has no monster standing", "both sides standing, no monster can act: the higher score",
                                     "no monster standing: the higher score", "a side fled and conceded", "the stalemate cap: the higher score" };

    return how >= 0 && how <= PORT_VS_HOW_CAP ? k[how] : "?";
}

/* The round's result as the battle state holds it (from phase 0x7F on, until the next battle_enter); reads only. */
static void read_result(PortVsRoundResult* res, int frame)
{
    const BattleState* b = &g_battle;
    int side;
    int i;

    memset(res, 0, sizeof(*res));
    res->winner = (int8_t)battle_get_winner();
    res->arena = b->arena;
    for (side = 0; side < 2; side++) {
        res->score[side] = b->side[side].score;
        res->fled[side] = b->side[side].fled;
        for (i = 0; i < 3; i++) {
            res->standing[side] += battle_mon_is_alive(side, i) != 0;
        }
    }
    res->queue_rounds = b->order_head;
    res->ticks = (uint32_t)(frame - g.push_frame);
    if (res->fled[0] || res->fled[1]) {
        res->how = PORT_VS_HOW_FLED;
    } else if (g.cap_hit) {
        res->how = PORT_VS_HOW_CAP;
    } else if (res->standing[0] != 0 && res->standing[1] != 0) {
        res->how = PORT_VS_HOW_SCORE;
    } else if (res->standing[0] == 0 && res->standing[1] == 0) {
        res->how = PORT_VS_HOW_ALL_DOWN;
    } else {
        res->how = PORT_VS_HOW_WIPEOUT;
    }
}

int port_vs_round_preview(PortVsRoundResult* res, PortVsSeries* after)
{
    /* after the result popups (phase 0x81 waits for them): 0x82 the game's own windows, 0x83 the wait before the pop (straight after the
     * popups with DVSVIEW's D4); battle_update's phase 0x7F has set the winner */
    if (g.phase != PORT_VS_BATTLE || !g.battle_seen || g.forfeit_pending != 0 || g_sys.cur_scene != SCENE_BATTLE ||
        g_battle.phase < 0x82 || g_battle.phase > 0x83) {
        return 0;
    }
    read_result(res, g.push_frame);
    *after = g.series;
    port_vs_series_add(after, &g.s.rules, res);
    return 1;
}

static void end_round(int frame)
{
    PortVsRoundResult res;
    int side;
    int i;

    memset(&res, 0, sizeof(res));
    if (g.forfeit_pending != 0) {
        /* the round a player left is not scored: the series is theirs to lose (owner answer 5) */
        int p = g.forfeit_pending - 1;

        for (side = 0; side < 2; side++) {
            for (i = 0; i < 3; i++) {
                g.prev_slots[side][i] = battle_mon_model_slot(side, i);
            }
        }
        g.have_prev_slots = 1;
        g.forfeit_pending = 0;
        printf("[versus] round %d ended after player %d left (%s; the menu-back hook answered B on %d frames)\n", g.round, p + 1,
               port_vs_gone_text(g.forfeit_why), g.gone_backs);
        port_vs_series_forfeit(&g.series, p);
        finish_series();
        return;
    }
    read_result(&res, frame);
    for (side = 0; side < 2; side++) {
        for (i = 0; i < 3; i++) {
            g.prev_slots[side][i] = battle_mon_model_slot(side, i);
        }
    }
    g.have_prev_slots = 1;
    port_vs_series_add(&g.series, &g.s.rules, &res);
    printf("[versus] round %d over after %u ticks: %s (%s), scores %u-%u, standing %d-%d, %d queue rounds%s; series %d-%d\n", g.round,
           (unsigned)res.ticks, res.winner == 2 ? "a draw" : res.winner == 0 ? "player 1 wins" : "player 2 wins", how_text(res.how),
           (unsigned)res.score[0], (unsigned)res.score[1], res.standing[0], res.standing[1], res.queue_rounds,
           res.counted ? "" : " (played again)", g.series.wins[0], g.series.wins[1]);
    if (g.obs != NULL && g.obs->round_over != NULL) {
        g.obs->round_over(g.round, &res);
    }
    if (g.series.outcome != PORT_VS_ONGOING) {
        finish_series();
    } else {
        g.phase = PORT_VS_READY;
    }
}

int port_vs_frame(int frame)
{
    port_vs_view_tick(frame); /* OV6: the guest's mirrored view and pad swap for this tick (presentation, port_vs_view.c) */
    if (g.phase == PORT_VS_OFF) {
        return g.quit;
    }
    set_blocking(g_sys.cur_scene != SCENE_BATTLE); /* the debug-menu root never sees the pads (its LOAD/SAVE rows) */
    switch (g.phase) {
    case PORT_VS_BOOTING:
        g.quiet = root_quiet() ? g.quiet + 1 : 0;
        if (g.quiet >= VS_QUIET_TICKS) {
            g.snapshot = (GameData*)malloc(sizeof(GameData)); /* the safety net: nothing on the path saves, and it is put back at the end */
            if (g.snapshot != NULL) {
                memcpy(g.snapshot, &g_game, sizeof(GameData));
            }
            g.phase = PORT_VS_READY;
            printf("[versus] frame %d: the debug-menu root is quiet, the session is ready\n", frame);
        }
        break;
    case PORT_VS_READY:
        if (g.local && root_quiet()) {
            g.phase = PORT_VS_STARTING;
        }
        break;
    case PORT_VS_BATTLE:
        if (g_sys.cur_scene == SCENE_BATTLE) {
            g.battle_seen = 1;
        }
        timer_tick();
        if (g.obs != NULL && g.obs->tick != NULL) {
            g.obs->tick(g.round, frame - g.push_frame);
        }
        if (g.battle_seen && root_quiet()) {
            end_round(frame);
        }
        break;
    default:
        break;
    }
    if (g.phase == PORT_VS_STARTING) {
        begin_round(frame);
        if (g.obs != NULL && g.obs->tick != NULL) {
            g.obs->tick(g.round, 0);
        }
    }
    return g.quit;
}

/* ---- the API ------------------------------------------------------------------------------------------------------------ */

int port_vs_begin(const PortVsSession* s, int local, char* err, int errlen)
{
    if (g.phase != PORT_VS_OFF) {
        snprintf(err, (size_t)errlen, "a versus session is already running");
        return 0;
    }
    if (!port_vs_session_validate(s, err, errlen)) {
        return 0;
    }
    memset(&g.series, 0, sizeof(g.series));
    g.s = *s;
    g.local = local != 0;
    port_vs_series_reset(&g.series);
    g.phase = PORT_VS_BOOTING;
    g.quiet = 0;
    g.round = 0;
    g.have_prev_slots = 0;
    g.quit = 0;
    g.forfeit_why = PORT_VS_GONE_LEFT;
    printf("[versus] session queued (%s): %s against %s, seed %08X\n", g.local ? "local" : "online", s->player[0].name, s->player[1].name,
           (unsigned)s->seed);
    return 1;
}

int port_vs_active(void)
{
    return g.phase != PORT_VS_OFF;
}

int port_vs_boot_pending(void)
{
    return g.phase == PORT_VS_BOOTING;
}

void port_vs_status(PortVsStatus* out)
{
    memset(out, 0, sizeof(*out));
    out->phase = (uint8_t)g.phase;
    out->local = (uint8_t)g.local;
    out->can_start = g.phase == PORT_VS_READY && root_quiet();
    out->round = (uint16_t)(g.phase == PORT_VS_BATTLE ? g.round : g.round + 1);
    out->session = g.phase != PORT_VS_OFF ? &g.s : NULL;
    out->series = g.phase != PORT_VS_OFF ? &g.series : NULL;
}

int port_vs_set_team(int player, const PortVsTeam* t, char* err, int errlen)
{
    if (g.phase != PORT_VS_READY || player < 0 || player > 1) {
        snprintf(err, (size_t)errlen, "teams change only between rounds");
        return 0;
    }
    if (!port_vs_may_change(&g.series, &g.s.rules, player)) {
        snprintf(err, (size_t)errlen, "the rules do not let player %d change monsters now", player + 1);
        return 0;
    }
    if (!port_vs_team_validate(&g.s.rules, t, err, errlen)) {
        return 0;
    }
    g.s.player[player].team = *t;
    return 1;
}

int port_vs_request_round(void)
{
    if (g.phase != PORT_VS_READY) {
        return 0;
    }
    g.phase = PORT_VS_STARTING;
    return 1;
}

void port_vs_forfeit(int player)
{
    port_vs_forfeit_why(player, PORT_VS_GONE_LEFT);
}

void port_vs_forfeit_why(int player, int why)
{
    if (g.phase == PORT_VS_OFF || g.phase == PORT_VS_OVER) {
        return;
    }
    if (g.phase == PORT_VS_BATTLE || g.phase == PORT_VS_STARTING) {
        /* The battle cannot be left mid-way without the original's path: the player's side goes to the computer (the game reads
         * battle_side_is_cpu every turn and in the command menu) and the stalemate hook ends the battle before the next turn. The series
         * is forfeited when the battle has popped back to the root (end_round). */
        if (g.forfeit_pending == 0 && player >= 0 && player <= 1) {
            g.forfeit_pending = player + 1;
            g.forfeit_why = why;
            g.gone_phase = -1;
            g.gone_trail = 0;
            g.gone_backs = 0;
            if (g.phase == PORT_VS_BATTLE) {
                battle_side_set_cpu(player, 1);
            }
            printf("[versus] player %d forfeits during round %d: the battle ends before the next turn\n", player + 1, g.round);
        }
        return;
    }
    g.forfeit_why = why;
    port_vs_series_forfeit(&g.series, player);
    finish_series();
}

int port_vs_forfeit_reason(void)
{
    return g.forfeit_why;
}

const char* port_vs_gone_text(int why)
{
    return why == PORT_VS_GONE_NOT_RESPONDING ? "was not responding" : why == PORT_VS_GONE_CONNECTION ? "lost the connection" : "left";
}

void port_vs_forfeit_verdict(char* out, int size)
{
    const PortVsSeries* s = &g.series;

    if (size <= 0) {
        return;
    }
    out[0] = '\0';
    if (s->outcome == PORT_VS_FORFEIT && s->forfeit >= 0 && s->forfeit <= 1) {
        snprintf(out, (size_t)size, "%s wins: %s %s", g.s.player[s->forfeit ^ 1].name, g.s.player[s->forfeit].name,
                 port_vs_gone_text(g.forfeit_why));
    }
}

int port_vs_forfeit_pending(void)
{
    return g.forfeit_pending - 1;
}

int port_vs_restart(const PortVsSession* s, char* err, int errlen)
{
    if (g.phase != PORT_VS_READY && g.phase != PORT_VS_OVER) {
        snprintf(err, (size_t)errlen, "a new series starts only at the root, between rounds or after the end");
        return 0;
    }
    if (!port_vs_session_validate(s, err, errlen)) {
        return 0;
    }
    g.s = *s;
    memset(&g.series, 0, sizeof(g.series));
    port_vs_series_reset(&g.series);
    g.round = 0;
    g.forfeit_pending = 0;
    g.forfeit_why = PORT_VS_GONE_LEFT;
    g.round_seed_set = 0;
    g.phase = PORT_VS_READY;
    printf("[versus] new series: %s against %s, seed %08X\n", s->player[0].name, s->player[1].name, (unsigned)s->seed);
    return 1;
}

void port_vs_set_round_seed(uint32_t seed)
{
    g.round_seed = seed;
    g.round_seed_set = 1;
}

void port_vs_end(int to_title)
{
    if (g.phase == PORT_VS_OFF) {
        return;
    }
    if (g.series.outcome == PORT_VS_ONGOING) {
        g.series.outcome = PORT_VS_ABORTED;
    }
    install_hooks(0);
    restore_game();
    set_blocking(0);
    g.phase = PORT_VS_OFF;
    g.forfeit_pending = 0;
    g.round_seed_set = 0;
    if (to_title && g_sys.cur_scene == SCENE_DEBUG_MENU) {
        scene_request_replace(SCENE_TITLE, 0);
    }
    printf("[versus] session ended%s\n", to_title ? ": on to the title" : "");
}

int port_vs_exit_status(void)
{
    return g.exit_status;
}

/* ---- the backdrop -------------------------------------------------------------------------------------------------------- */

int port_vs_backdrop_visible(void)
{
    return g.phase != PORT_VS_OFF && g_sys.cur_scene != SCENE_BATTLE;
}

void port_vs_backdrop_text(char* title, int title_size, char* detail, int detail_size)
{
    const PortVsSeries* s = &g.series;
    const char* n0 = g.s.player[0].name;
    const char* n1 = g.s.player[1].name;

    snprintf(title, (size_t)title_size, "%s  %d - %d  %s", n0, s->wins[0], s->wins[1], n1);
    switch (g.phase) {
    case PORT_VS_BOOTING:
        snprintf(detail, (size_t)detail_size, "Getting ready...");
        break;
    case PORT_VS_OVER:
        if (s->outcome == PORT_VS_WON) {
            snprintf(detail, (size_t)detail_size, "%s wins the series", s->winner == 0 ? n0 : n1);
        } else if (s->outcome == PORT_VS_FORFEIT) {
            /* the verdict as the end screen's heading says it (OV4X's reasons: "left", "was not responding", "lost the connection"),
             * alone: no score over a forfeit (often 0 - 0) */
            port_vs_forfeit_verdict(title, title_size);
            detail[0] = '\0';
        } else {
            snprintf(detail, (size_t)detail_size, "The series is drawn");
        }
        break;
    case PORT_VS_BATTLE:
    case PORT_VS_STARTING:
        snprintf(detail, (size_t)detail_size, "Round %d", g.round + (g.phase == PORT_VS_STARTING));
        break;
    default:
        snprintf(detail, (size_t)detail_size, "Round %d is next", g.round + 1);
        break;
    }
}
