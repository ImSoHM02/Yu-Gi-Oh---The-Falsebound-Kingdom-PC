/*
 * Online versus: the session process, the lobby and the series over the network (lane OV4, docs/versus-online.md). Built on the
 * versus core (port_versus.h: the session record, the team build, the round loop), the network layer (port_net.h: the connection, the
 * lockstep, the session messages) and the manifest (port_manifest.h: the game check).
 *
 *   Settings > Versus > Start online versus    the program restarts into a session process (--versus-lobby)
 *   Host / Join                                the connection (port_net), then both games' checks (manifests)
 *   Rules                                      the host edits them (R1-R12), the guest accepts or leaves
 *   Picks                                      commit-reveal: SHA-256(team record || nonce), then the revealed teams validated
 *   Seed                                       commit-reveal: SHA-256(host nonce || guest nonce)
 *   Round start                                round 1: the lockstep's start (tick 0); later rounds: a tick the host proposes and holds
 *                                              until the guest has answered (port_net_lockstep_hold)
 *   Between rounds, the end                    the picks again (both or the loser, R10), the results compared, rematch or leave
 *
 * Nothing in the session process saves to the memory card: it boots into the debug-menu root behind the versus backdrop and never
 * loads or writes a save (port_versus.c). Leaving goes back to the title through port_vs_end (GameData restored).
 *
 * Plain C; the Versus tab (port_menu_versus.cpp) reads port_vso_view and calls the action functions.
 */
#ifndef PORT_VS_ONLINE_H
#define PORT_VS_ONLINE_H

#include <stddef.h>
#include <stdint.h>

#include "port_manifest.h"
#include "port_versus.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PORT_VSO_TEAM_BYTES 21  /* a team record on the wire: marshal, its level, 3 x (id u16, level, 3 cards), the computer flag */
#define PORT_VSO_NONCE 32

typedef enum PortVsoPhase {
    PORT_VSO_OFF,        /* not an online session */
    PORT_VSO_START,      /* the Host / Join panel */
    PORT_VSO_HOSTING,    /* listening for the guest */
    PORT_VSO_JOINING,    /* connecting, the handshake */
    PORT_VSO_CHECK,      /* connected: the two games' checks are exchanged */
    PORT_VSO_MISMATCH,   /* the games differ: the panel (OV3), then back to the start */
    PORT_VSO_RULES,      /* the host edits the rules; the guest waits for them, then accepts or leaves */
    PORT_VSO_PICK,       /* the team picks (before the first round, between rounds, after a rematch) */
    PORT_VSO_STARTING,   /* teams and seed agreed: the round start is being agreed */
    PORT_VSO_BATTLE,     /* a round runs */
    PORT_VSO_END,        /* the series is over: the end screen */
    PORT_VSO_CLOSED,     /* the session ended (left, lost, out of step, a broken rule): the reason and [Back to the game] */
} PortVsoPhase;

/* Session message types (byte 0 of a port_net_session_send message; docs/versus-online.md "Messages"). */
enum {
    PORT_VSO_M_MANIFEST = 0x01,    /* the game check (port_manifest_serialize, compact) */
    PORT_VSO_M_RULES = 0x02,       /* host: revision (u32), the rules (PORT_VSO_RULES_BYTES) */
    PORT_VSO_M_ACCEPT = 0x03,      /* guest: the revision it accepts */
    PORT_VSO_M_LEAVE = 0x04,       /* either: why (u8), a sentence */
    PORT_VSO_M_TEAM_COMMIT = 0x05, /* stage (u16), SHA-256(team record || nonce) */
    PORT_VSO_M_TEAM_REVEAL = 0x06, /* stage, team record (PORT_VSO_TEAM_BYTES), nonce (32) */
    PORT_VSO_M_SEED_COMMIT = 0x07, /* stage, SHA-256(nonce) */
    PORT_VSO_M_SEED_REVEAL = 0x08, /* stage, nonce */
    PORT_VSO_M_READY = 0x09,       /* guest: stage; everything of the stage is applied, its root is quiet */
    PORT_VSO_M_ROUND = 0x0A,       /* host: stage, the lockstep tick the round starts on (u32) */
    PORT_VSO_M_ROUND_ACK = 0x0B,   /* guest: stage, tick, 1 = it starts there too, 0 = too late (the host proposes again) */
    PORT_VSO_M_RESULT = 0x0C,      /* either: round (u16), winner, how, both scores (u32), the state hash at the round's end (u64) */
    PORT_VSO_M_REMATCH = 0x0D,     /* either: wants a rematch with the same rules */
    PORT_VSO_M_NEW_RULES = 0x0E,   /* host: back to the rules screen */
};
#define PORT_VSO_RULES_BYTES 24

/* LEAVE reasons (byte 1 of PORT_VSO_M_LEAVE). The format is the same for all; a program that does not know a reason shows the sentence. */
enum {
    PORT_VSO_LEAVE_LEFT = 0,       /* the player left */
    PORT_VSO_LEAVE_CHECK = 1,      /* the game check failed or the results differ */
    PORT_VSO_LEAVE_SETUP = 2,
    PORT_VSO_LEAVE_RULE = 3,       /* a broken rule */
    PORT_VSO_LEAVE_UNEXPECTED = 4, /* an unexpected message */
    PORT_VSO_LEAVE_CLAIM = 5,      /* the sender claimed the win: this side did not answer for the stall timeout (Claim the win) */
};
#define PORT_VSO_STALL_TIMEOUT_MS 30000 /* a lockstep wait this long shows "<name> is not responding" with [Keep waiting] [Claim the win] */

typedef struct PortVsoView {
    int phase;              /* PortVsoPhase */
    int session_process;    /* this run is a session process (--versus-lobby) */
    int is_host;
    int lockstep_started;   /* the lockstep has run in this process (a new connection needs a fresh process) */
    char my_name[PORT_VS_NAME_MAX];
    char peer_name[PORT_VS_NAME_MAX];
    char code[16];          /* host: the join code to give the guest, "XXXX-XXXX" */
    char address[96];       /* host: what the guest types ("127.0.0.1:7777" in tests; the panel names the PC's addresses) */
    char status[200];       /* one line: what happens now */
    char closed[240];       /* PORT_VSO_CLOSED: why */
    /* the game check */
    int check_ready;        /* both manifests here and compared */
    float check_progress;   /* this PC's manifest being built (0..1) */
    const PortManifest* mine;
    const PortManifest* theirs;
    const PortManifestDiff* diff;
    /* rules */
    PortVsRules rules;      /* host: the rules being edited; guest: the host's */
    int rules_received;     /* guest: the host's rules are here */
    int rules_sent;         /* host: sent, waiting for Accept */
    /* picks */
    int stage;
    int may_pick[2];        /* per player (0 host, 1 guest): this stage lets them pick */
    int locked[2];          /* committed */
    PortVsTeam my_team;
    char pick_error[200];   /* why the team in the panel does not validate ("" = fine) */
    /* the series */
    const PortVsSession* session;
    const PortVsSeries* series;
    int my_side;            /* 0 host, 1 guest */
    int rematch[2];
    /* during a battle */
    char waiting[96];       /* "Waiting for <name>..." during a lockstep stall past the notice time */
    int not_responding;     /* the stall passed the stall timeout (again after each Keep waiting) */
    int can_claim;          /* not_responding, and a series is being played: [Keep waiting] [Claim the win] are offered */
    int stall_s;            /* how long the current wait has lasted (seconds) */
    int stall_timeout_s;    /* the stall timeout (seconds): when the buttons show, and again after each Keep waiting */
    char choosing[96];      /* "<name> is choosing..." while the other side's command menu is open (hidden) */
    int banner;             /* the guest's "You are the top side" banner is up */
    char forfeit_note[160]; /* the other player left during the battle */
    /* the connection */
    double rtt_ms;
    int delay;
    /* the router's port mapping (Try UPnP, docs/upnp.md): the hosting screen's status */
    int upnp;               /* this host asked for one (0 = the box was not ticked) */
    int upnp_state;         /* PortUpnpState */
    char upnp_address[96];  /* MAPPED: the router's internet address and the port, the first address to give */
    char upnp_text[300];    /* one line: searching, mapped (lease), or the reason it failed */
} PortVsoView;

/* Settings (versus.name, versus.port, versus.delay, versus.address): call with the other define functions. */
void port_vso_define_settings(void);

/* Command line: --versus-lobby (this run is a session process), --vs-auto <file> (the test hooks, docs/versus-online.md). Returns 1 when
 * argv[*i] was consumed, 0 when not one, -1 on a bad value. */
int port_vso_parse_arg(int argc, char** argv, int* i);
int port_vso_cli_active(void);
/* pc_main, once the tables and the mods are in: queues the versus session (port_vs_begin, online), locks the cheats. 0 and err on failure. */
int port_vso_begin_process(char* err, int errlen);
int port_vso_active(void);        /* an online session process with its lobby running (not after Back to the game) */
uint64_t port_vso_state_hash(void); /* the hash the lockstep checks every 30 ticks (the replays keep it too, OV5) */
int port_vso_my_side(void);       /* OV6: this PC's player (0 host, 1 guest), -1 outside a session */
int port_vso_phase(void);         /* OV6: the lobby's PortVsoPhase (cheap; port_vso_view fills the whole view) */
int port_vso_locks_pacing(void);  /* fast forward and PORT_TURBO are held off (the session process; the test hooks may allow turbo) */

/* The loop: every pass after port_net_poll (also while the lockstep waits): messages, the lobby's state, the test hooks. */
void port_vso_frame(void);
/* Inside a tick, right before port_vs_frame: the agreed round start. */
void port_vso_tick(void);
/* The test hooks' stall (stall_tick, stall_ms): this side stops the whole program for a while at that lockstep tick, so the other side
 * waits and shows "Waiting for <name>...". Called by the loop before the stall check. */
int port_vso_test_stall(void); /* 1: hold this pass (stall_live: the program runs, polls and draws nothing new, no tick; like a
                                * minimised window) */
/* The test hooks' presses of the stall buttons through the real input path (port_menu_versus.cpp): which 0 Keep waiting, 1 Claim the
 * win; via 0 keyboard, 1 gamepad (a virtual SDL gamepad), 2 mouse. */
void port_menu_versus_stall_test_press(int which, int via);
/* The test hooks' activate press on a lobby screen (end_press, closed_press): Enter (via 0, the keyboard) or A (via 1, the virtual
 * gamepad) without moving the navigation first, so it presses the item a tab opened by itself has the navigation on. */
void port_menu_versus_test_activate(int via);
/* How many times the Host / Join panel has been drawn (the test hooks wait for it after the closed screen's press). */
unsigned port_menu_versus_start_draws(void);
/* How many times the end screen or the closed screen has been drawn (the test hooks' end_press / closed_press wait for it). */
unsigned port_menu_versus_screen_draws(void);
/* 1 when the run should end (the test hooks' end, or a restart into another process); the exit status. */
int port_vso_quit_requested(void);
int port_vso_exit_code(void);
/* At exit: the goodbye, then the restart into the session process or back to the normal game when one was asked for. */
void port_vso_shutdown(void);

/* The view for the Versus tab and the overlays. */
void port_vso_view(PortVsoView* out);

/* ---- actions (the Versus tab's buttons; the test hooks call the same) ---------------------------------------------------- */
void port_vso_request_session_process(void); /* the normal game: restart into a session process */
int port_vso_host(int port, const char* bind_address, const char* code, char* err, int errlen); /* bind NULL = all interfaces */
int port_vso_join(const char* address_port, const char* code, char* err, int errlen);
void port_vso_cancel(void);                  /* stop hosting or joining, back to the Host / Join panel */
void port_vso_set_rules(const PortVsRules* r); /* host, rules screen: the rules being edited */
int port_vso_send_rules(char* err, int errlen); /* host: offer them to the guest */
void port_vso_accept(void);                  /* guest: accept the host's rules */
void port_vso_set_team(const PortVsTeam* t, int computer); /* the team in the panel (computer: the test hooks only) */
int port_vso_lock_in(char* err, int errlen); /* commit the team */
void port_vso_rematch(void);
void port_vso_change_rules(void);            /* host, end screen */
void port_vso_leave(void);                   /* leave the session: a goodbye, then back to the game (or the end screen's Leave) */
void port_vso_back_to_game(void);            /* after the session ended: back to the title (or a restart when the lockstep ran) */
/* "<name> is not responding" (view.can_claim): Keep waiting hides the buttons for another full stall timeout; Claim the win ends the
 * session as a forfeit by the silent player (LEAVE reason PORT_VSO_LEAVE_CLAIM, then the same path as a disconnect). */
void port_vso_keep_waiting(void);
void port_vso_claim_win(void);

/* The team panel's lists under the rules in force: monsters (id, name), marshals, cards. Return how many. */
typedef struct PortVsoChoice {
    int id;
    char name[40];
} PortVsoChoice;
int port_vso_monster_choices(const PortVsRules* r, PortVsoChoice* out, int max);
int port_vso_marshal_choices(PortVsoChoice* out, int max);
int port_vso_card_choices(PortVsoChoice* out, int max);
int port_vso_arena_usable(int arena);

/* ---- wire formats (also the self test) ---------------------------------------------------------------------------------- */
void port_vso_rules_pack(const PortVsRules* r, uint8_t out[PORT_VSO_RULES_BYTES]);
int port_vso_rules_unpack(const uint8_t in[PORT_VSO_RULES_BYTES], PortVsRules* r);
void port_vso_team_pack(const PortVsTeam* t, int computer, uint8_t out[PORT_VSO_TEAM_BYTES]);
int port_vso_team_unpack(const uint8_t in[PORT_VSO_TEAM_BYTES], PortVsTeam* t, int* computer);
/* SHA-256(record || nonce) */
void port_vso_commit(const uint8_t* record, size_t n, const uint8_t nonce[PORT_VSO_NONCE], uint8_t out[32]);
/* The seed from both nonces: the first four bytes of SHA-256(host nonce || guest nonce), little-endian. */
uint32_t port_vso_seed(const uint8_t host_nonce[PORT_VSO_NONCE], const uint8_t guest_nonce[PORT_VSO_NONCE]);
int port_selftest_vs_online(void); /* the wire formats and the commit-reveal (in --selftest) */

#ifdef __cplusplus
}
#endif

#endif
