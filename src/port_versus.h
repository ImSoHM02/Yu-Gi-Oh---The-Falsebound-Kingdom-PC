/*
 * The versus core (lane OV1, docs/versus-core.md): a 1v1 series of battles between two teams, built with the game's own set-up
 * calls and run one round after another from the debug-menu root behind an opaque backdrop. Shared by online versus (OV2 lockstep,
 * OV4 lobby) and local versus.
 *
 *   port_versus_record.c  the records (rules, teams, players), the text format, the validator, the series scoring: pure C, no game state
 *   port_versus.c         the session in the game: team build, round loop, result capture, the GameData snapshot, the battle hooks
 *   port_versus_ui.cpp    the backdrop (ImGui)
 *
 * Players are numbered 0 and 1 here and are the battle's sides 0 and 1 (player 0 = side 0 = the host online). The text format calls
 * them [player.1] and [player.2]. Plain C.
 */
#ifndef PORT_VERSUS_H
#define PORT_VERSUS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PORT_VS_NAME_MAX 24       /* bytes of a player's name, NUL included */
#define PORT_VS_ARENAS_MAX 8      /* arenas in the rotation */
#define PORT_VS_ROUNDS_MAX 99     /* counted rounds of a series at most (first-to-N with endless draws ends here) */
#define PORT_VS_RESULTS_MAX 128   /* round results kept (played rounds, replayed draws included) */
#define PORT_VS_TEXT_MAX 2048     /* port_vs_session_write's output at most */

typedef enum PortVsFormat {
    PORT_VS_SINGLE,   /* one counted round */
    PORT_VS_BEST_OF,  /* best of N: the first to more than N / 2 wins; after N counted rounds the leader wins (or it is drawn) */
    PORT_VS_FIRST_TO, /* the first to N wins */
} PortVsFormat;

typedef enum PortVsController {
    PORT_VS_HUMAN,    /* the game's command menu, from the player's own pad port (side 0: port 0, side 1: port 1) */
    PORT_VS_COMPUTER, /* the game's own computer player (battle_side_set_cpu(side, 1)) */
    PORT_VS_REMOTE,   /* a human on the other PC: the command menu, its pad from the lockstep stream (OV2) */
} PortVsController;

typedef enum PortVsChanges {
    PORT_VS_CHANGE_BOTH,  /* both players may change their monsters between rounds (R10) */
    PORT_VS_CHANGE_LOSER, /* only the loser of the last round */
    PORT_VS_CHANGE_NONE,
} PortVsChanges;

typedef enum PortVsLevels {
    PORT_VS_LEVELS_ANY,   /* 1..99 as each player picks */
    PORT_VS_LEVELS_FIXED, /* every monster and marshal at `level` */
    PORT_VS_LEVELS_CAP,   /* 1..`level` */
} PortVsLevels;

typedef enum PortVsArenaOrder {
    PORT_VS_ARENA_ROTATE, /* round k plays arena[k % count] (one entry: always that arena) */
    PORT_VS_ARENA_RANDOM, /* an entry of the list drawn from the seed per round */
} PortVsArenaOrder;

typedef enum PortVsAtEnd {
    PORT_VS_END_STAY,  /* the session stays at the backdrop with the result (the lobby's rematch and leave come later) */
    PORT_VS_END_TITLE, /* GameData restored, on to the title */
    PORT_VS_END_QUIT,  /* GameData restored, the program ends (exit status: port_vs_exit_status) */
} PortVsAtEnd;

/* The host's rules (R1-R12, docs/versus-mode.md section 9). */
typedef struct PortVsRules {
    uint8_t format;         /* PortVsFormat */
    uint8_t count;          /* N of best of / first to (1..99) */
    uint8_t levels;         /* PortVsLevels */
    uint8_t level;          /* the fixed level or the cap (1..99) */
    uint8_t gods;           /* 1: the Egyptian Gods 0xA1-0xA3 may be picked (R2; off by default) */
    uint8_t fusions;        /* 1: the twelve combination results may be picked (R2, their own toggle; off by default) */
    uint8_t cards;          /* cards per monster at most, 0..3 (R5) */
    uint8_t draw_replays;   /* a drawn round is played again this many times, then counts for nobody (R4: 1) */
    uint8_t changes;        /* PortVsChanges (R10) */
    uint8_t arena_order;    /* PortVsArenaOrder */
    uint8_t arena_count;    /* 1..PORT_VS_ARENAS_MAX */
    uint8_t time;           /* time of day 0 day, 1 evening, 2 night */
    uint8_t arena[PORT_VS_ARENAS_MAX];
    uint16_t stalemate_cap; /* the battle ends by score once this many queue rounds have started (R8); 0 = off, at most 255 */
    uint16_t turn_time;     /* seconds a human has in the command menu before the monster waits (counted in ticks); 0 = off */
} PortVsRules;

typedef struct PortVsMonster {
    uint16_t id;      /* monster id (16-bit on PC: mod monsters included) */
    uint8_t level;    /* 1..99 */
    uint8_t card[3];  /* SkillDef ids, 0xFF = none */
} PortVsMonster;

/* A team (sent to the other PC online, a few dozen bytes). */
typedef struct PortVsTeam {
    uint8_t marshal;        /* MarshalDef id 0..0x38 */
    uint8_t marshal_level;  /* 1..99 */
    PortVsMonster monster[3];
} PortVsTeam;

typedef struct PortVsPlayer {
    char name[PORT_VS_NAME_MAX]; /* shown in place of the marshal's name later (R9) */
    uint8_t controller;          /* PortVsController */
    uint8_t hide_menu;           /* 1: this side's command menu is not drawn (online: the remote side's, a "choosing..." note instead) */
    PortVsTeam team;
} PortVsPlayer;

/* A whole session: what the lobby writes to the session file, and what a replay keeps. */
typedef struct PortVsSession {
    uint32_t seed;            /* the shared seed: every stat roll and every round's random states come from it */
    PortVsRules rules;
    PortVsPlayer player[2];
    uint8_t at_end;           /* PortVsAtEnd */
    uint8_t round_reset;      /* 1 (default): the battle's monster model slots are emptied before every round (docs/versus-core.md) */
    uint8_t test_same_seed;   /* test only: every round from round 1's random states (the determinism soak) */
} PortVsSession;

/* How a round ended. */
typedef enum PortVsHow {
    PORT_VS_HOW_WIPEOUT,  /* one side has no monster standing */
    PORT_VS_HOW_SCORE,    /* both sides standing, no monster can act: the higher score */
    PORT_VS_HOW_ALL_DOWN, /* no monster standing on either side: the higher score */
    PORT_VS_HOW_FLED,     /* a side fled: it conceded (R7) */
    PORT_VS_HOW_CAP,      /* the stalemate cap ended it: the higher score */
} PortVsHow;

typedef struct PortVsRoundResult {
    int8_t winner;       /* 0, 1, or 2 = a draw */
    uint8_t how;         /* PortVsHow */
    uint8_t counted;     /* 0: a draw that is played again */
    uint8_t arena;
    uint32_t score[2];
    uint8_t standing[2]; /* monsters with HP left, per side */
    uint8_t fled[2];
    uint16_t queue_rounds; /* BattleState.order_head at the end */
    uint32_t ticks;      /* game ticks from the push to the pop */
} PortVsRoundResult;

typedef enum PortVsOutcome {
    PORT_VS_ONGOING,
    PORT_VS_WON,     /* `winner` won the series */
    PORT_VS_DRAWN,   /* a best of N ended level, or PORT_VS_ROUNDS_MAX was reached level */
    PORT_VS_FORFEIT, /* `forfeit` gave up (a disconnect after its grace timer, or leaving); `winner` is the other */
    PORT_VS_ABORTED, /* ended by port_vs_end before a result */
} PortVsOutcome;

typedef struct PortVsSeries {
    uint8_t outcome;     /* PortVsOutcome */
    int8_t winner;       /* -1 none */
    int8_t forfeit;      /* -1 none */
    uint8_t wins[2];
    uint8_t nobody;      /* counted rounds that went to nobody (draws after their replays) */
    uint8_t counted;     /* counted rounds */
    uint8_t replays;     /* replays used by the current round's draws */
    int8_t last_loser;   /* -1 none (the first round, a draw) */
    uint16_t played;     /* rounds played, replays included */
    uint16_t result_count;
    PortVsRoundResult result[PORT_VS_RESULTS_MAX];
} PortVsSeries;

/* ---- records (port_versus_record.c) ----------------------------------------------------------------------------------- */

void port_vs_session_default(PortVsSession* s); /* single round, arena 3, day, cap 30 queue rounds, both computers, no teams */
void port_vs_team_clear(PortVsTeam* t);         /* no marshal, no monsters (fails validation) */

/* The session file (docs/versus-core.md "Session file"). Unknown keys are errors. 1 = read; 0 = `err` says why (with the line). */
int port_vs_session_parse(const char* text, PortVsSession* out, char* err, int errlen);
int port_vs_session_load(const char* path, PortVsSession* out, char* err, int errlen);
/* The canonical text of a session (parses back to the same record). Returns its length, or -1 if `size` is too small. */
int port_vs_session_write(const PortVsSession* s, char* out, int size);

/* A team line "M@lv; id@lv+card+card, id@lv, id@lv" (the format of the team keys) and back. */
int port_vs_team_parse(const char* text, PortVsTeam* out, char* err, int errlen);
int port_vs_team_write(const PortVsTeam* t, char* out, int size);

/* The rules alone (counts, levels, arenas, caps). */
int port_vs_rules_validate(const PortVsRules* r, char* err, int errlen);
/* A team under the rules: a marshal, three monsters each once, ids that exist (mod monsters too), levels, the Gods and fusion toggles,
 * the card limit, cards that can be carried. Online the other player's team goes through this too. Needs the game's tables. */
int port_vs_team_validate(const PortVsRules* r, const PortVsTeam* t, char* err, int errlen);
int port_vs_session_validate(const PortVsSession* s, char* err, int errlen);

/* Which monster ids the two toggles cover. Gods: 0xA1-0xA3. Fusions: the combination results of the disc's pair and trio tables
 * (battle_combo_pair at 0x8017A6C4, battle_combo_trio at 0x8017A6E0 in main.dol; twelve on the retail disc). */
int port_vs_is_god(int id);
int port_vs_is_fusion(int id);
int port_vs_fusion_ids(uint16_t* out, int max); /* the fusion ids in table order; returns how many */

/* Series scoring (R4, R7). */
void port_vs_series_reset(PortVsSeries* s);
/* Records a round's result (`counted` is set here) and updates the score and the outcome. */
void port_vs_series_add(PortVsSeries* s, const PortVsRules* r, PortVsRoundResult* res);
void port_vs_series_forfeit(PortVsSeries* s, int player);
/* Whether `player` may change monsters before the next round (R10). */
int port_vs_may_change(const PortVsSeries* s, const PortVsRules* r, int player);
/* The arena of the next round. */
int port_vs_next_arena(const PortVsSession* s, const PortVsSeries* series);
/* A 32-bit value derived from the seed (splitmix): the stat rolls, the round seeds, the random arena. */
uint32_t port_vs_derive(uint32_t seed, uint32_t what, uint32_t a, uint32_t b);

/* ---- the session in the game (port_versus.c) ------------------------------------------------------------------------- */

typedef enum PortVsPhase {
    PORT_VS_OFF,      /* no session */
    PORT_VS_BOOTING,  /* waiting for the debug-menu root and the boot's own loads */
    PORT_VS_READY,    /* at the root between rounds: port_vs_request_round starts the next (local sessions start it themselves) */
    PORT_VS_STARTING, /* the round was requested; it starts in the next port_vs_frame */
    PORT_VS_BATTLE,   /* scene 3 pushed; waiting for its pop back to the root */
    PORT_VS_OVER,     /* the series has an outcome */
} PortVsPhase;

typedef struct PortVsStatus {
    uint8_t phase;      /* PortVsPhase */
    uint8_t local;      /* 1: rounds start themselves (--versus); 0: port_vs_request_round starts each (--versus-online) */
    uint8_t can_start;  /* at the root, quiet, no load queued: a round may start now */
    uint16_t round;     /* the round being played or the next one, from 1 (replays included) */
    const PortVsSession* session;
    const PortVsSeries* series;
} PortVsStatus;

/* Queue a session: the run boots into the debug-menu root (no title, no save) and the session starts there. `local` 1: rounds start
 * on their own; 0: each waits for port_vs_request_round. Returns 0 (err) when the session does not validate. Call before game_init
 * (the command line) or at any time from the root. */
int port_vs_begin(const PortVsSession* s, int local, char* err, int errlen);
int port_vs_active(void);           /* a session is queued or running */
int port_vs_boot_pending(void);     /* the boot should start in the debug menu (port_debug_menu.c) */
void port_vs_status(PortVsStatus* out);
/* Between rounds (PORT_VS_READY): a player's new team (refused when the rules do not allow a change now, or it does not validate). */
int port_vs_set_team(int player, const PortVsTeam* t, char* err, int errlen);
/* Start the next round in the next port_vs_frame (online: both PCs call it on the same lockstep tick). 0 when not PORT_VS_READY. */
int port_vs_request_round(void);
/* A player gave up the series (OV2's disconnect after its grace timer, OV4's Leave). During a battle the player's side is handed to the
 * computer and the battle ends through its own result path before the next turn (the stalemate hook); the series is forfeited then. */
void port_vs_forfeit(int player);
/* Why a player went (OV4X): the end screen's heading and the backdrop follow it. port_vs_forfeit is port_vs_forfeit_why(p, LEFT). */
typedef enum PortVsGone {
    PORT_VS_GONE_LEFT,           /* Leave: "left" / "gave up" */
    PORT_VS_GONE_NOT_RESPONDING, /* the other player claimed the win: "was not responding" */
    PORT_VS_GONE_CONNECTION,     /* the connection was lost (the grace timer): "lost the connection" */
} PortVsGone;
void port_vs_forfeit_why(int player, int why);
int port_vs_forfeit_reason(void);       /* PortVsGone of the series' forfeit */
const char* port_vs_gone_text(int why); /* "left", "was not responding", "lost the connection" */
/* A forfeited series' verdict, the one wording of the end screen's heading and the backdrop: "Alice wins: Bob left" (": Bob was not
 * responding", ": Bob lost the connection"); empty when the series did not end by a forfeit. */
void port_vs_forfeit_verdict(char* out, int size);
/* Online (OV4): a new series in the same session process, from PORT_VS_READY before the first round or from PORT_VS_OVER (rematch,
 * changed rules): the record replaced, the series reset, back to PORT_VS_READY. 0 (err) when it does not validate or a round runs. */
int port_vs_restart(const PortVsSession* s, char* err, int errlen);
/* Online (OV4): the next round's random states come from this seed (the round's commit-reveal) instead of (session seed, round index).
 * Used once, by the next round start. */
void port_vs_set_round_seed(uint32_t seed);
/* OV6's win screen: after the battle's result popups (phases 0x82-0x83, before the pop that ends the round) the round's result as it will be
 * recorded and the series with it added (copies; nothing is recorded). 0 outside them, or when a forfeit ends the round unscored. */
int port_vs_round_preview(PortVsRoundResult* res, PortVsSeries* after);
/* The player whose forfeit waits for the battle's end (-1 none). */
int port_vs_forfeit_pending(void);
/* End the session now: GameData restored, the hooks removed; `to_title` 1 replaces the root with the title. */
void port_vs_end(int to_title);

/* Once per game tick, before the game's own frame (port_loop.c). Returns 1 when the program should end (PORT_VS_END_QUIT). */
int port_vs_frame(int frame);
int port_vs_exit_status(void); /* 0, or 1 when a self-test session found a failure */

/* The backdrop: drawn over the whole window while this is 1 (the session runs and no battle is on the screen). */
int port_vs_backdrop_visible(void);
/* Its text: two lines (title and detail). */
void port_vs_backdrop_text(char* title, int title_size, char* detail, int detail_size);
void port_vs_draw_backdrop(void); /* port_versus_ui.cpp, from port_menu_frame_draw */

/* The battle hooks' port side (the decomp's DVSHOOKS: NULL there means the original behaviour). Outside a session they give the
 * original answers. */
int port_vs_battle_pad_port(int side);   /* the pad port side `side`'s commands are read from: side 0 port 0, side 1 port 1 */
int port_vs_battle_pad_mask(void);       /* the ports battle_update's shared reads take: ports 0 and 1 (0x3) */
/* Online: the side this PC's own player has (0 host, 1 guest). Once the lockstep has ended during a battle (a forfeit), the guest's own
 * controller (local port 0) still drives side 1 and the gone side reads port 1. */
void port_vs_set_local_side(int side);
int port_vs_battle_force_end(void);      /* 1 once the stalemate cap is reached */
int port_vs_battle_turn_timeout(int side); /* 1 when the acting human of `side` has used up the turn time */
int port_vs_battle_hide_menu(int side);  /* 1 when `side`'s command menu is hidden (and its pointing hand while it chooses, DVSVIEW) */
int port_vs_battle_skip_results(void);   /* DVSVIEW D4: 1 in every online versus battle (the win screen replaces side 0's result view) */
int port_vs_battle_view_side(void);      /* DVSVIEW D7: the side drawn at the bottom on this PC (port_vs_view_side) */
/* DVSBACK (OV4X): 1 when `side` was handed to the computer because its player went (a forfeit during the battle) and `phase` is one
 * of the command sub-menus (port_vs_cpu_back_phase): that frame reads as B, which takes the side back to phase 5, where the computer
 * takes the turn. Never in phase 5 (B is Wait there). */
int port_vs_battle_cpu_menu_back(int side, int phase);
int port_vs_cpu_back_phase(int phase); /* 8, 0x13-0x16, 0x7D, 0x7E */

/* Self test hooks (port_selftest_versus.c). The observer sees every tick of a round from its push (t 0) to its result, each result,
 * and the series' end (its return value is the program's exit status). */
typedef struct PortVsObserver {
    void (*tick)(int round, int t);
    void (*round_over)(int round, const PortVsRoundResult* r);
    int (*series_over)(void);
} PortVsObserver;
void port_vs_set_observer(const PortVsObserver* o);
void port_vs_test_build(const PortVsSession* s); /* both teams into GameData (army slots 0 and 1), as a round builds them */
#define PORT_VS_SIDE1_ARMY_SLOT 1                /* side 1's army slot (slot 0 would play the boss theme, battle_start_music) */
int port_selftest_versus_records(void);   /* the parser, writer, validator and scoring (in --selftest) */
int port_selftest_versus_soak_begin(void); /* --selftest-versus: queue the soak's session (pc_main.c) */

#ifdef __cplusplus
}
#endif

#endif
