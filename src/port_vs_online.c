/*
 * Online versus: the session process, the lobby, the commit-reveal picks and seeds, the round starts and the results
 * (port_vs_online.h, docs/versus-online.md).
 *
 * Everything runs on the main thread. The network layer calls back inside port_net_poll; the callbacks only queue what came (the session
 * messages, the end), and port_vso_frame handles it at the top of the next loop pass, so no state changes in the middle of a tick.
 *
 * What both PCs must do at the same lockstep tick is only the round start (port_vso_tick): the session record (rules, teams, seeds) is
 * agreed before it and is not game state. Round 1 starts with the lockstep itself (tick 0 on both); a later round on a tick the host
 * proposes and holds (port_net_lockstep_hold) until the guest has answered that it is not past it.
 */
#include "port_vs_online.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <game/battle.h>
#include <game/battle_types.h>
#include <game/card.h>
#include <game/card_data.h>
#include <game/game.h>
#include <game/marshal.h>

#include "port_arena_check.h"
#include "port_cheats.h"
#include "port_input.h"
#include "port_loop.h"
#include "port_menu.h"
#include "port_net.h"
#include "port_relaunch.h"
#include "port_screenshot.h"
#include "port_settings.h"
#include "port_sha256.h"
#include "port_state_hash.h"
#include "port_time.h"
#include "port_upnp.h"
#include "port_vs_replay.h"
#include "port_vs_view.h"

#if __has_include("port_version.h")
#include "port_version.h"
#endif
#ifndef PORT_VERSION_STRING
#define PORT_VERSION_STRING "unknown"
#endif

extern BattleState g_battle;

#define VSO_INBOX 64
#define VSO_GRACE_MS 10000      /* a silent connection is given up after this long: the disconnect's grace timer (owner answer 5) */
#define VSO_BANNER_MS 5000      /* the guest's "You are the top side" banner at the battle intro */
#define VSO_START_MARGIN 12     /* ticks past the input delay a proposed round start lies ahead */
#define VSO_TICKS_PER_SECOND 30

typedef struct Msg {
    uint8_t* data;
    size_t len;
} Msg;

/* The test hooks (--vs-auto <file>): a scripted player for the two-program tests (tools/checks/vs_online_test.py). */
typedef struct Auto {
    int on;
    int role;                 /* 1 host, 2 join */
    int port;
    char address[96];
    char code[16];
    char name[PORT_VS_NAME_MAX];
    PortVsSession sess;       /* the rules (host) and this side's team: the session file's player of this side */
    int computer;             /* this side's monsters are played by the computer */
    int change_after;         /* after this round (1..), this side picks change_team */
    PortVsTeam change_team;
    char leave[16];           /* "rules": the guest leaves at the rules screen; "pick": at the picks; "" never */
    int rematch;              /* rematches to ask for at the end */
    uint32_t stall_tick;      /* this side stops for stall_ms at this lockstep tick (the other side's "Waiting for" test) */
    int stall_ms;
    int stall_done;
    int stall_pick;           /* stall_tick = pick: the stall starts at the first lockstep tick of the picks between rounds */
    int stall_live;           /* the stall keeps the program running (events, the connection, no tick), like a minimised window */
    uint64_t stall_end_ns;
    int stall_timeout_ms;     /* the "not responding" time (default PORT_VSO_STALL_TIMEOUT_MS) */
    int nr_action;            /* not_responding: 1 Keep waiting, 2 Claim the win, pressed each time the buttons show */
    char nr_via[64];          /* how: "direct" (the action call), or key / pad / mouse in turn through the real input path */
    int nr_presses;           /* buttons pressed so far */
    int nr_pending;           /* a press is on its way through the input path */
    /* SMALLFIX: end_press / closed_press = key | pad: on the first end screen / the closed screen this side presses Enter or A once
     * through the real input path instead of calling the action, so the press lands on the item the opened tab put the navigation on */
    int end_press, closed_press; /* 0 none, 1 key, 2 pad */
    int end_press_done, closed_press_done;
    uint64_t closed_press_screen_ns; /* the pressed closed screen's phase_since_ns */
    uint64_t start_seen_ns;   /* the Host / Join panel after that press: its phase_since_ns, and the panel's draw count then */
    unsigned start_draws;
    /* OVFOCUS: the end or closed screen the press waits for: its phase_since_ns once the win screen has gone, and the screen's draw
     * count then (the press comes only after the opened tab has drawn it twice, so the navigation is on its button) */
    uint64_t screen_seen_ns, end_press_ns;
    unsigned screen_draws;
    int nr_shot_done;
    uint64_t nr_seen_ns;      /* the buttons showed (the press waits until a frame with them was drawn) */
    int upnp;                 /* Try UPnP is ticked for this run's hosting (only with PORT_UPNP_IGD_URL: discovery is forbidden) */
    int leave_hosting;        /* the host stops hosting once the UPnP result is on the hosting screen (no guest) */
    int upnp_shot;            /* the UPnP state whose screenshot was taken */
    char shots[400];          /* a screenshot of every new screen, into this folder */
    int turbo;                /* PORT_TURBO stays on (unpaced) */
    int timeout_ms;           /* the disconnect grace (default VSO_GRACE_MS) */
    int retries;              /* join: connection attempts left */
    uint64_t next_try_ns;
    int expect_closed;        /* the run ends in CLOSED on purpose (the leaver) */
    int save_replay;          /* OV5: 1 = press [Save replay] at the end screen (2 saved, a screenshot due; 3 done) */
    uint32_t seeds[8];        /* replay a logged run: stage N's agreed seed is replaced by seeds[N - 1] (both sides give the same list) */
    int seed_count;
    int shot_n;
    int shot_phase;           /* the phase whose screenshot is due */
    uint64_t shot_at_ns;
    char shot_tag[48];
    int wait_shot_done;
    int choosing_shot_done;
    int banner_shot_done;
    int rules_shot_done;
    uint64_t phase_since_ns;
    /* OV4X: a side played by scripted presses (presses = [!]PHASE:BUTTON,...): each item once, in order, when this side's monster acts
     * and the battle has stayed in PHASE for AUTO_PRESS_SETTLE ticks; "!" waits until the other player has gone. The presses go in
     * as this PC's own pad (port 0, a virtual status, as --input-script does), so the lockstep carries them like a player's. */
    struct {
        int phase;
        unsigned button;
        int after_gone;
    } press[8];
    int press_n;
    int press_i;
    int press_hold;           /* ticks the current press is still held */
    unsigned press_button;
    int phase_seen;           /* the battle phase and acting mask of the last tick, and how long they have stayed */
    uint32_t acting_seen;
    int phase_ticks;
    int when_side;            /* stall_tick = SIDE:PHASE: the stall starts when that side acts in that phase (-1: not used) */
    int when_phase;
    int when_ready;
    int trail;                /* phase lines logged (from the first press, the stall or the other player's going) */
} Auto;

#define AUTO_PRESS_SETTLE 20  /* ticks in a phase before a scripted press (the windows open) */
#define AUTO_WHEN_SETTLE 30   /* ticks in a phase before stall_tick = SIDE:PHASE fires */
#define AUTO_TRAIL_MAX 200

static struct {
    int process;              /* --versus-lobby: this run is a session process */
    int phase;
    int is_host;
    int my_side;              /* 0 host, 1 guest */
    char my_name[PORT_VS_NAME_MAX];
    char peer_name[PORT_VS_NAME_MAX];
    char code[16];
    char address[96];
    char status[200];
    char closed[240];
    int lockstep_started;
    int locks_held;           /* the cheats locked */

    Msg inbox[VSO_INBOX];
    int inbox_n;
    int net_ended;            /* on_ended came */
    int net_end;
    char net_text[160];
    int stall_timed_out;
    int stall_timeout_ms;     /* the "not responding" time */
    uint32_t keep_until_ms;   /* Keep waiting: the buttons come back when the wait reaches this (0 = at the stall timeout) */
    int peer_claimed;         /* the other side claimed the win (its LEAVE, reason PORT_VSO_LEAVE_CLAIM) */
    uint64_t last_frame_ns;   /* this program's last port_vso_frame */
    uint64_t froze_at_ns;     /* this program did not run for longer than the grace timer (a frozen program) */
    uint32_t froze_ms;
    uint64_t unblock_ns;      /* the pads and mouse stay blocked until then after a stall button (the press must not reach the game) */
    /* the router's port mapping (Try UPnP) */
    int upnp_on;
    int upnp_port;
    int upnp_logged;          /* the state last written to the log */

    /* the game check */
    int manifest_sent;
    PortManifest* theirs;
    int have_theirs;
    const PortManifest* mine;
    PortManifestDiff diff;
    int check_ready;
    float check_progress;

    /* rules */
    PortVsRules rules;
    uint32_t rules_rev;
    int rules_sent;
    int rules_received;
    int accepted;

    /* the stage: one round of picks (before the first round, between rounds, after a rematch or new rules) */
    int stage;
    int new_series;           /* this stage starts a series: both pick, the seed is the series seed */
    int may[2];
    PortVsTeam team[2];       /* [my_side] the panel's; the other's once revealed */
    int cpu[2];
    int my_commit_sent, my_reveal_sent;
    uint8_t my_nonce[PORT_VSO_NONCE];
    uint8_t my_record[PORT_VSO_TEAM_BYTES];
    int t_commit_stage, t_reveal_stage;
    uint8_t t_commit[32];
    uint8_t t_record[PORT_VSO_TEAM_BYTES];
    uint8_t t_nonce[PORT_VSO_NONCE];
    int t_revealed;           /* this stage's team of the other side is checked */
    int t_reveal_early;       /* the other side's reveal came before this side entered its stage */
    int s_commit_sent, s_reveal_sent;
    uint8_t s_nonce[PORT_VSO_NONCE];
    int ts_commit_stage, ts_reveal_stage;
    uint8_t ts_commit[32];
    uint8_t ts_nonce[PORT_VSO_NONCE];
    int seed_ready;
    uint32_t seed;
    int applied;              /* the stage whose record is applied to the versus core */
    int ready_sent;
    int peer_ready_stage;
    int proposed;
    uint32_t proposed_tick;
    int armed;
    uint32_t armed_tick;
    char pick_error[200];

    /* rounds */
    int round_done;           /* the observer saw a round end */
    PortVsRoundResult last;
    int last_round;
    uint64_t last_hash;
    int result_sent_round;
    int t_result_round;
    uint8_t t_result[32];
    int rounds_compared;
    int rematch[2];
    int series_over_seen;
    int connection_gone;      /* the other player is gone (the end screen offers Leave only) */
    char forfeit_note[160];
    uint64_t battle_since_ns;

    int quit;
    int exit_code;
    Auto au;
} g;

/* ---- small helpers ------------------------------------------------------------------------------------------------------------- */

static void say(char* err, int errlen, const char* fmt, ...)
{
    va_list ap;

    if (err == NULL || errlen <= 0) {
        return;
    }
    va_start(ap, fmt);
    vsnprintf(err, (size_t)errlen, fmt, ap);
    va_end(ap);
}

static void copy_name(char* dst, const char* src)
{
    snprintf(dst, PORT_VS_NAME_MAX, "%s", src != NULL && src[0] != '\0' ? src : "Player");
}

static void put16(uint8_t* p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static uint32_t get16(const uint8_t* p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8);
}

static void put32(uint8_t* p, uint32_t v)
{
    put16(p, v);
    put16(p + 2, v >> 16);
}

static uint32_t get32(const uint8_t* p)
{
    return get16(p) | (get16(p + 2) << 16);
}

static void put64(uint8_t* p, uint64_t v)
{
    put32(p, (uint32_t)v);
    put32(p + 4, (uint32_t)(v >> 32));
}

static uint64_t get64(const uint8_t* p)
{
    return (uint64_t)get32(p) | ((uint64_t)get32(p + 4) << 32);
}

static int random_bytes(uint8_t* out, size_t n)
{
    /* the system's random source (the join code's): the nonces must not be guessable */
    extern int net_system_random(void* out, size_t n);

    return net_system_random(out, n);
}

static const char* phase_name(int p)
{
    static const char* const k[] = { "off", "start", "hosting", "joining", "check", "mismatch", "rules", "pick", "starting", "battle", "end",
                                     "closed" };

    return p >= 0 && p <= PORT_VSO_CLOSED ? k[p] : "?";
}

static void set_phase(int p)
{
    if (g.phase != p) {
        printf("[vso] %s -> %s\n", phase_name(g.phase), phase_name(p));
        g.phase = p;
        g.au.phase_since_ns = port_clock_ns();
        if (p != PORT_VSO_BATTLE && p != PORT_VSO_OFF && p != PORT_VSO_STARTING && !port_vs_view_win_up()) {
            /* every lobby screen is the Versus tab (a round closed the menu); after a round OV6's win screen opens it when it goes */
            port_menu_open_tab("versus");
        }
        if (g.au.on && g.au.shots[0] != '\0') {
            g.au.shot_phase = p;
            g.au.shot_at_ns = port_clock_ns() + 900000000ull; /* the screen has settled (the menu opened, the text in) */
            snprintf(g.au.shot_tag, sizeof(g.au.shot_tag), "%s", phase_name(p));
        }
    }
}

static int send_msg(const uint8_t* m, size_t n)
{
    if (port_net_session_send(m, n) != 0) {
        printf("[vso] a session message (type %u) could not be sent\n", (unsigned)m[0]);
        return -1;
    }
    return 0;
}

/* ---- the router's port mapping (Try UPnP, docs/upnp.md) ------------------------------------------------------------------------- */

static void upnp_begin(int port)
{
    if (!port_settings_get_int("versus.upnp")) {
        return;
    }
    if (g.au.on) {
        port_upnp_forbid_discovery(1); /* the test hooks never search the real network: only the mock router of PORT_UPNP_IGD_URL */
    }
    if (port_upnp_start((unsigned short)port, NULL) == 0) {
        g.upnp_on = 1;
        g.upnp_port = port;
        g.upnp_logged = -1;
        printf("[vso] UPnP: asking the router to forward UDP port %d\n", port);
    }
}

static void upnp_end(void)
{
    if (g.upnp_on) {
        g.upnp_on = 0;
        port_upnp_stop(); /* removed in the background; program exit waits for it (port_upnp_shutdown, atexit) */
        printf("[vso] UPnP: hosting ended, the forwarding is removed\n");
    }
}

static void upnp_step(void)
{
    PortUpnpStatus u;

    if (!g.upnp_on) {
        return;
    }
    if (port_net_state() == PORT_NET_IDLE || port_net_state() == PORT_NET_ENDED || g.phase == PORT_VSO_OFF || g.phase == PORT_VSO_START ||
        g.phase == PORT_VSO_CLOSED) {
        upnp_end(); /* hosting ended (a lost connection, a closed session) */
        return;
    }
    port_upnp_poll(&u);
    if ((int)u.state != g.upnp_logged) {
        g.upnp_logged = (int)u.state;
        if (u.state == PORT_UPNP_MAPPED) {
            printf("[vso] UPnP: mapped: the router forwards UDP %d; its internet address %s, this PC %s, lease %d s\n", g.upnp_port,
                   u.external_ip[0] != '\0' ? u.external_ip : "(not given)", u.lan_ip, u.lease_s);
        } else if (u.state == PORT_UPNP_FAILED) {
            printf("[vso] UPnP: failed (fail %d, code %d): %s\n", (int)u.fail, u.code, u.reason);
        } else {
            printf("[vso] UPnP: %s\n", port_upnp_state_name(u.state));
        }
    }
}

static void upnp_view(PortVsoView* v)
{
    PortUpnpStatus u;

    if (!g.upnp_on) {
        return;
    }
    port_upnp_poll(&u);
    v->upnp = 1;
    v->upnp_state = (int)u.state;
    switch (u.state) {
    case PORT_UPNP_SEARCHING:
        snprintf(v->upnp_text, sizeof(v->upnp_text), "UPnP: asking the router to forward UDP port %d...", g.upnp_port);
        break;
    case PORT_UPNP_MAPPED:
        if (u.external_ip[0] != '\0') {
            snprintf(v->upnp_address, sizeof(v->upnp_address), "%s:%d", u.external_ip, g.upnp_port);
        }
        snprintf(v->upnp_text, sizeof(v->upnp_text), "UPnP: the router forwards UDP port %d to this PC%s%s", g.upnp_port,
                 u.lease_s > 0 ? " until you stop hosting." : " (a permanent forwarding: it is removed when you stop hosting).",
                 u.external_ip[0] != '\0' ? "" : " The router did not say its internet address: search \"what is my IP\".");
        break;
    case PORT_UPNP_FAILED:
        snprintf(v->upnp_text, sizeof(v->upnp_text),
                 "UPnP did not work: %s Hosting goes on; online-connect.md has the other ways (forwarding the port by hand, a VPN).",
                 u.reason);
        break;
    default:
        break;
    }
}

/* ---- the silent player (the stall buttons) ---------------------------------------------------------------------------------------- */

/* [Keep waiting] [Claim the win] are offered while a series is being played: not before the lockstep, not at the end screen. */
static int claimable(void)
{
    PortVsStatus st;

    if (!g.lockstep_started || g.connection_gone || !port_net_lockstep_active() ||
        (g.phase != PORT_VSO_BATTLE && g.phase != PORT_VSO_PICK && g.phase != PORT_VSO_STARTING)) {
        return 0;
    }
    port_vs_status(&st);
    return st.series != NULL && st.series->outcome == PORT_VS_ONGOING;
}

/* A button of the stall frame was pressed: the pads and the mouse stay away from the game for half a second, so a press still held
 * when the game goes on is not read as a press in the battle. */
static void block_input_briefly(void)
{
    g.unblock_ns = port_clock_ns() + 500000000ull;
    port_input_set_blocked(1);
}

static void close_session(const char* fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(g.closed, sizeof(g.closed), fmt, ap);
    va_end(ap);
    printf("[vso] closed: %s\n", g.closed);
    if (port_net_state() != PORT_NET_IDLE && port_net_state() != PORT_NET_ENDED) {
        port_net_cancel();
    }
    upnp_end();
    g.armed = 0;
    port_net_lockstep_release();
    set_phase(PORT_VSO_CLOSED);
}

static void send_leave(int why, const char* text)
{
    uint8_t m[160];
    size_t n = strlen(text);

    if (n > sizeof(m) - 2) {
        n = sizeof(m) - 2;
    }
    m[0] = PORT_VSO_M_LEAVE;
    m[1] = (uint8_t)why;
    memcpy(m + 2, text, n);
    if (port_net_state() == PORT_NET_MEASURING || port_net_state() == PORT_NET_READY || port_net_state() == PORT_NET_LOCKSTEP) {
        port_net_session_send(m, n + 2);
    }
}

/* ---- settings --------------------------------------------------------------------------------------------------------------- */

static const PortSettingDef k_settings[] = {
    { "versus.name", PORT_SETTING_STRING, "Versus", "Your name", 0, 0, "", 0, 0, 0, 0, NULL,
      "shown to the other player in online versus (up to 23 bytes)" },
    { "versus.port", PORT_SETTING_INT, "Versus", "Port", 7777, 0, NULL, 1024, 65535, 0, 0, NULL,
      "the UDP port the host listens on (forward it on the router, or use a VPN)" },
    { "versus.delay", PORT_SETTING_INT, "Versus", "Input delay", 0, 0, NULL, 0, PORT_NET_MAX_DELAY, 0, 0, NULL,
      "ticks between a press and the tick it acts in, on both PCs: 0 = Auto (from the measured round trip)" },
    { "versus.address", PORT_SETTING_STRING, "Versus", "Last address", 0, 0, "", 0, 0, 0, 0, NULL, "the host's address you joined last" },
    { "versus.upnp", PORT_SETTING_BOOL, "Versus", "Try UPnP", 0, 0, NULL, 0, 0, 0, 0, NULL,
      "when hosting: ask the router to forward the port (UPnP); leave it off over a VPN or with a forwarding made by hand" },
};

void port_vso_define_settings(void)
{
    size_t i;

    for (i = 0; i < sizeof(k_settings) / sizeof(k_settings[0]); i++) {
        port_settings_define(&k_settings[i]);
    }
}

/* ---- wire formats --------------------------------------------------------------------------------------------------------------- */

void port_vso_rules_pack(const PortVsRules* r, uint8_t out[PORT_VSO_RULES_BYTES])
{
    int i;

    memset(out, 0, PORT_VSO_RULES_BYTES);
    out[0] = r->format;
    out[1] = r->count;
    out[2] = r->levels;
    out[3] = r->level;
    out[4] = r->gods;
    out[5] = r->fusions;
    out[6] = r->cards;
    out[7] = r->draw_replays;
    out[8] = r->changes;
    out[9] = r->arena_order;
    out[10] = r->arena_count;
    out[11] = r->time;
    for (i = 0; i < PORT_VS_ARENAS_MAX; i++) {
        out[12 + i] = r->arena[i];
    }
    put16(out + 20, r->stalemate_cap);
    put16(out + 22, r->turn_time);
}

int port_vso_rules_unpack(const uint8_t in[PORT_VSO_RULES_BYTES], PortVsRules* r)
{
    char err[160];
    int i;

    memset(r, 0, sizeof(*r));
    r->format = in[0];
    r->count = in[1];
    r->levels = in[2];
    r->level = in[3];
    r->gods = in[4];
    r->fusions = in[5];
    r->cards = in[6];
    r->draw_replays = in[7];
    r->changes = in[8];
    r->arena_order = in[9];
    r->arena_count = in[10];
    r->time = in[11];
    for (i = 0; i < PORT_VS_ARENAS_MAX; i++) {
        r->arena[i] = in[12 + i];
    }
    r->stalemate_cap = (uint16_t)get16(in + 20);
    r->turn_time = (uint16_t)get16(in + 22);
    return port_vs_rules_validate(r, err, (int)sizeof(err));
}

void port_vso_team_pack(const PortVsTeam* t, int computer, uint8_t out[PORT_VSO_TEAM_BYTES])
{
    int k;

    out[0] = t->marshal;
    out[1] = t->marshal_level;
    for (k = 0; k < 3; k++) {
        uint8_t* p = out + 2 + k * 6;

        put16(p, t->monster[k].id);
        p[2] = t->monster[k].level;
        p[3] = t->monster[k].card[0];
        p[4] = t->monster[k].card[1];
        p[5] = t->monster[k].card[2];
    }
    out[20] = (uint8_t)(computer != 0);
}

int port_vso_team_unpack(const uint8_t in[PORT_VSO_TEAM_BYTES], PortVsTeam* t, int* computer)
{
    int k;

    memset(t, 0, sizeof(*t));
    t->marshal = in[0];
    t->marshal_level = in[1];
    for (k = 0; k < 3; k++) {
        const uint8_t* p = in + 2 + k * 6;

        t->monster[k].id = (uint16_t)get16(p);
        t->monster[k].level = p[2];
        t->monster[k].card[0] = p[3];
        t->monster[k].card[1] = p[4];
        t->monster[k].card[2] = p[5];
    }
    *computer = in[20] != 0;
    return in[20] <= 1;
}

void port_vso_commit(const uint8_t* record, size_t n, const uint8_t nonce[PORT_VSO_NONCE], uint8_t out[32])
{
    PortSha256 c;

    port_sha256_init(&c);
    if (n != 0) {
        port_sha256_update(&c, record, n);
    }
    port_sha256_update(&c, nonce, PORT_VSO_NONCE);
    port_sha256_final(&c, out);
}

uint32_t port_vso_seed(const uint8_t host_nonce[PORT_VSO_NONCE], const uint8_t guest_nonce[PORT_VSO_NONCE])
{
    PortSha256 c;
    uint8_t d[32];

    port_sha256_init(&c);
    port_sha256_update(&c, host_nonce, PORT_VSO_NONCE);
    port_sha256_update(&c, guest_nonce, PORT_VSO_NONCE);
    port_sha256_final(&c, d);
    return get32(d);
}

/* ---- the team panel's lists ------------------------------------------------------------------------------------------------- */

int port_vso_monster_choices(const PortVsRules* r, PortVsoChoice* out, int max)
{
    int n = 0;
    int i;

    MON_FOR_ROSTER(i) {
        if (!MON_IS_ROSTER(i) || monster_def_get(i) == NULL) {
            continue;
        }
        if ((port_vs_is_god(i) && !r->gods) || (port_vs_is_fusion(i) && !r->fusions)) {
            continue;
        }
        if (n < max) {
            out[n].id = i;
            port_cheats_monster_name(i, out[n].name, (int)sizeof(out[n].name));
            if (out[n].name[0] == '\0') {
                snprintf(out[n].name, sizeof(out[n].name), "Monster %d", i);
            }
        }
        n++;
    }
    return n < max ? n : max;
}

int port_vso_marshal_choices(PortVsoChoice* out, int max)
{
    int n = 0;
    int i;

    for (i = 0; i <= 0x38 && n < max; i++) {
        if (marshal_def_get(i) == NULL) {
            continue;
        }
        out[n].id = i;
        port_cheats_message_text(0x172 + i, out[n].name, (int)sizeof(out[n].name)); /* marshal names follow the monsters' */
        if (out[n].name[0] == '\0') {
            snprintf(out[n].name, sizeof(out[n].name), "Marshal %d", i);
        }
        n++;
    }
    return n;
}

int port_vso_card_choices(PortVsoChoice* out, int max)
{
    int count = port_cheats_skill_count();
    int n = 0;
    int i;

    for (i = 0; i < count && i < 0xFF && n < max; i++) {
        const SkillDef* sk = skill_def_get(i);

        if (sk == NULL || sk->req_level == 0 || sk->category == 3) {
            continue; /* the validator's rule: cards that can be carried into a battle */
        }
        out[n].id = i;
        port_cheats_skill_name(i, out[n].name, (int)sizeof(out[n].name));
        if (out[n].name[0] == '\0') {
            snprintf(out[n].name, sizeof(out[n].name), "Card %d", i);
        }
        n++;
    }
    return n;
}

int port_vso_arena_usable(int arena)
{
    char why[160];

    return port_arena_usable(arena, why, sizeof(why));
}

/* ---- the network's callbacks: queue only ------------------------------------------------------------------------------------ */

static void on_session_msg(const uint8_t* data, size_t len, void* user)
{
    (void)user;
    if (g.inbox_n >= VSO_INBOX) {
        printf("[vso] the inbox is full: a session message was dropped\n");
        return;
    }
    g.inbox[g.inbox_n].data = (uint8_t*)malloc(len);
    if (g.inbox[g.inbox_n].data == NULL) {
        return;
    }
    memcpy(g.inbox[g.inbox_n].data, data, len);
    g.inbox[g.inbox_n].len = len;
    g.inbox_n++;
}

static void on_net_ended(PortNetEnd end, const char* text, void* user)
{
    (void)user;
    g.net_ended = 1;
    g.net_end = (int)end;
    snprintf(g.net_text, sizeof(g.net_text), "%s", text != NULL ? text : "");
}

static void on_stall_timeout(uint32_t tick, uint32_t waited_ms, void* user)
{
    (void)user;
    printf("[vso] tick %u: the other player has not answered for %u ms\n", (unsigned)tick, (unsigned)waited_ms);
    g.stall_timed_out = 1;
}

static uint64_t net_hash(void)
{
    /* OV1's state hash for OV2's check every 30 ticks: the battle's logic, both random states and the scene */
    PortStateHash h;
    uint64_t x;

    port_state_hash_get(&h);
    x = h.logic ^ ((uint64_t)h.hsd_rand << 32 | h.c_rand) * 0x9E3779B97F4A7C15ull;
    return x ^ (uint64_t)(uint32_t)g_sys.cur_scene * 0xC2B2AE3D27D4EB4Full;
}

uint64_t port_vso_state_hash(void)
{
    return net_hash();
}

static void on_desync(uint32_t tick, uint64_t mine, uint64_t theirs, void* user)
{
    (void)user;
    port_vs_replay_note_desync(tick, mine, theirs); /* OV5: the desync report next to the replay */
}

static void install_net_callbacks(void)
{
    PortNetCallbacks cb;

    memset(&cb, 0, sizeof(cb));
    cb.on_ended = on_net_ended;
    cb.on_stall_timeout = on_stall_timeout;
    cb.on_session = on_session_msg;
    cb.on_desync = on_desync;
    port_net_set_callbacks(&cb);
    port_net_set_hash_fn(net_hash);
}

/* ---- the versus core's observer: the round results --------------------------------------------------------------------------- */

static void obs_round_over(int round, const PortVsRoundResult* r)
{
    PortStateHash h;

    port_state_hash_get(&h);
    g.round_done = 1;
    g.last = *r;
    g.last_round = round;
    g.last_hash = h.logic ^ ((uint64_t)h.hsd_rand << 32 | h.c_rand);
    port_vs_replay_note_result(round, r, g.last_hash);
}

static int obs_series_over(void)
{
    return 0;
}

static const PortVsObserver k_observer = { NULL, obs_round_over, obs_series_over };

/* ---- the stage: picks, seed, apply, round start --------------------------------------------------------------------------------- */

static void stage_begin(int new_series)
{
    PortVsStatus st;
    int p;

    port_vs_status(&st);
    g.stage++;
    g.new_series = new_series;
    for (p = 0; p < 2; p++) {
        g.may[p] = new_series ? 1 : (st.series != NULL && port_vs_may_change(st.series, &g.rules, p));
    }
    if (g.t_reveal_stage == g.stage && g.t_reveal_early && g.may[g.my_side]) {
        send_leave(4, "a team revealed before both had locked in");
        close_session("%s's game showed its team before this one had locked in.", g.peer_name);
        return;
    }
    g.my_commit_sent = g.my_reveal_sent = 0;
    g.t_revealed = 0;
    g.s_commit_sent = g.s_reveal_sent = 0;
    g.seed_ready = 0;
    g.ready_sent = 0;
    g.proposed = 0;
    g.armed = 0;
    g.rematch[0] = g.rematch[1] = 0;
    if (new_series) {
        /* a rematch numbers its rounds from 1 again: without this the other side's round-1 result, if it came first, was compared
         * with this side's round 1 of the last series (and closed the session as out of step) */
        g.result_sent_round = 0;
        g.rounds_compared = 0;
    }
    g.pick_error[0] = '\0';
    printf("[vso] stage %d: %s; picks: %s %s, %s %s\n", g.stage, new_series ? "a new series" : "between rounds", g.my_name,
           g.may[g.my_side] ? "picks" : "keeps the team", g.peer_name, g.may[g.my_side ^ 1] ? "picks" : "keeps the team");
    set_phase(PORT_VSO_PICK);
}

static void send_staged(int type, const uint8_t* body, size_t n)
{
    uint8_t m[96];

    m[0] = (uint8_t)type;
    put16(m + 1, (uint32_t)g.stage);
    memcpy(m + 3, body, n);
    send_msg(m, n + 3);
}

static int build_session(PortVsSession* s, char* err, int errlen)
{
    int p;

    port_vs_session_default(s);
    s->seed = g.seed;
    s->rules = g.rules;
    for (p = 0; p < 2; p++) {
        PortVsPlayer* pl = &s->player[p];

        copy_name(pl->name, p == g.my_side ? g.my_name : g.peer_name);
        pl->controller = (uint8_t)(g.cpu[p] ? PORT_VS_COMPUTER : p == g.my_side ? PORT_VS_HUMAN : PORT_VS_REMOTE);
        /* owner answer 3: the remote side's command menu is not drawn here ("<name> is choosing..." instead); draw only, so the two
         * PCs' records may differ in it */
        pl->hide_menu = (uint8_t)(p != g.my_side && !g.cpu[p]);
        pl->team = g.team[p];
    }
    s->at_end = PORT_VS_END_STAY;
    s->round_reset = 1;
    return port_vs_session_validate(s, err, errlen);
}

/* Applies the agreed stage to the versus core (at the root, between rounds). 1 when applied. */
static int apply_stage(void)
{
    PortVsStatus st;
    char err[200];
    int p;

    port_vs_status(&st);
    if (st.phase != PORT_VS_READY && st.phase != PORT_VS_OVER) {
        return 0;
    }
    if (g.new_series) {
        PortVsSession s;

        if (!build_session(&s, err, (int)sizeof(err)) || !port_vs_restart(&s, err, (int)sizeof(err))) {
            send_leave(2, "the session could not be set up");
            close_session("The session could not be set up: %s", err);
            return 0;
        }
    } else {
        for (p = 0; p < 2; p++) {
            if (g.may[p] && !port_vs_set_team(p, &g.team[p], err, (int)sizeof(err))) {
                send_leave(2, "a team change was refused");
                close_session("A team change was refused: %s", err);
                return 0;
            }
        }
        port_vs_set_round_seed(g.seed);
    }
    g.applied = g.stage;
    {
        PortVsStatus now;

        port_vs_status(&now);
        port_vs_replay_note_stage(g.stage, g.new_series, now.session, g.team, g.may, g.seed); /* OV5: the replay's session record */
    }
    printf("[vso] stage %d applied: seed %08X\n", g.stage, (unsigned)g.seed);
    return 1;
}

static void step_stage(void)
{
    PortVsStatus st;
    PortNetStatus ns;
    int other = g.my_side ^ 1;
    int teams_done;

    /* reveal my team once the other side has committed (or does not pick) */
    if (g.my_commit_sent && !g.my_reveal_sent && (!g.may[other] || g.t_commit_stage == g.stage)) {
        uint8_t body[PORT_VSO_TEAM_BYTES + PORT_VSO_NONCE];

        memcpy(body, g.my_record, PORT_VSO_TEAM_BYTES);
        memcpy(body + PORT_VSO_TEAM_BYTES, g.my_nonce, PORT_VSO_NONCE);
        send_staged(PORT_VSO_M_TEAM_REVEAL, body, sizeof(body));
        g.my_reveal_sent = 1;
    }
    /* check the other side's revealed team */
    if (g.may[other] && !g.t_revealed && g.t_reveal_stage == g.stage && g.t_commit_stage == g.stage) {
        uint8_t h[32];
        PortVsTeam t;
        int cpu;
        char err[200];

        port_vso_commit(g.t_record, PORT_VSO_TEAM_BYTES, g.t_nonce, h);
        if (memcmp(h, g.t_commit, 32) != 0) {
            send_leave(3, "the revealed team does not match its commitment");
            close_session("%s's revealed team does not match what they locked in.", g.peer_name);
            return;
        }
        if (!port_vso_team_unpack(g.t_record, &t, &cpu) || !port_vs_team_validate(&g.rules, &t, err, (int)sizeof(err))) {
            send_leave(3, "the revealed team breaks the rules");
            close_session("%s's team breaks the rules: %s", g.peer_name, err);
            return;
        }
        g.team[other] = t;
        g.cpu[other] = cpu;
        g.t_revealed = 1;
        {
            char line[160];

            port_vs_team_write(&t, line, (int)sizeof(line));
            printf("[vso] stage %d: %s's team revealed and valid: %s%s\n", g.stage, g.peer_name, line, cpu ? " (computer)" : "");
        }
    }
    teams_done = (!g.may[g.my_side] || g.my_reveal_sent) && (!g.may[other] || g.t_revealed);
    if (!teams_done) {
        return;
    }
    /* the seed: commit, then reveal once the other's commitment is here */
    if (!g.s_commit_sent) {
        uint8_t h[32];

        random_bytes(g.s_nonce, PORT_VSO_NONCE);
        port_vso_commit(NULL, 0, g.s_nonce, h);
        send_staged(PORT_VSO_M_SEED_COMMIT, h, 32);
        g.s_commit_sent = 1;
        set_phase(PORT_VSO_STARTING);
    }
    if (!g.s_reveal_sent && g.ts_commit_stage == g.stage) {
        send_staged(PORT_VSO_M_SEED_REVEAL, g.s_nonce, PORT_VSO_NONCE);
        g.s_reveal_sent = 1;
    }
    if (!g.seed_ready && g.s_reveal_sent && g.ts_reveal_stage == g.stage) {
        uint8_t h[32];

        port_vso_commit(NULL, 0, g.ts_nonce, h);
        if (memcmp(h, g.ts_commit, 32) != 0) {
            send_leave(3, "the revealed seed does not match its commitment");
            close_session("%s's seed does not match what they committed to.", g.peer_name);
            return;
        }
        g.seed = g.is_host ? port_vso_seed(g.s_nonce, g.ts_nonce) : port_vso_seed(g.ts_nonce, g.s_nonce);
        g.seed_ready = 1;
        if (g.stage >= 1 && g.stage <= g.au.seed_count) {
            g.seed = g.au.seeds[g.stage - 1]; /* test hooks: a logged run's seed (the commitments were still checked) */
            printf("[vso] test hooks: stage %d's seed set from the seeds list\n", g.stage);
        }
        printf("[vso] stage %d: the seed is %08X\n", g.stage, (unsigned)g.seed);
    }
    if (!g.seed_ready) {
        return;
    }
    if (g.applied != g.stage && !apply_stage()) {
        return;
    }
    port_vs_status(&st);
    port_net_get_status(&ns);
    if (!st.can_start) {
        return; /* the boot's own loads, or the last round's end: the root must be quiet */
    }
    if (!g.is_host) {
        if (!g.ready_sent) {
            send_staged(PORT_VSO_M_READY, NULL, 0);
            g.ready_sent = 1;
            if (!port_net_lockstep_active()) {
                g.armed = 1; /* round 1: the round starts with the lockstep (the host's START), at tick 0 */
                g.armed_tick = 0;
            }
            printf("[vso] stage %d: ready (guest)\n", g.stage);
        }
        return;
    }
    if (g.peer_ready_stage != g.stage || g.proposed || g.armed) {
        return;
    }
    if (!port_net_lockstep_active()) {
        if (ns.state != PORT_NET_READY) {
            return; /* the round trip is still being measured */
        }
        g.armed = 1;
        g.armed_tick = 0;
        if (port_net_lockstep_start() != 0) {
            close_session("The game could not be started.");
            return;
        }
        g.lockstep_started = 1;
        printf("[vso] stage %d: the lockstep starts; round %d at tick 0\n", g.stage, st.round);
        return;
    }
    {
        uint8_t body[4];

        g.proposed_tick = ns.tick + (uint32_t)(2 * ns.delay + VSO_START_MARGIN);
        port_net_lockstep_hold(g.proposed_tick);
        put32(body, g.proposed_tick);
        send_staged(PORT_VSO_M_ROUND, body, 4);
        g.proposed = 1;
        printf("[vso] stage %d: round %d proposed for tick %u (now %u)\n", g.stage, st.round, (unsigned)g.proposed_tick, (unsigned)ns.tick);
    }
}

/* ---- incoming messages -------------------------------------------------------------------------------------------------------- */

static int stage_of(const uint8_t* m, size_t len, size_t body)
{
    if (len != 3 + body) {
        return -1;
    }
    return (int)get16(m + 1);
}

/* A staged message for this stage or the next one (the other PC may be a little ahead); anything else breaks the protocol. */
static int stage_ok(int s)
{
    return s == g.stage || s == g.stage + 1;
}

static void handle(const uint8_t* m, size_t len)
{
    int s;

    switch (m[0]) {
    case PORT_VSO_M_MANIFEST: {
        char why[200];

        if (g.theirs == NULL) {
            g.theirs = (PortManifest*)calloc(1, sizeof(PortManifest));
        } else {
            port_manifest_free(g.theirs);
        }
        if (g.theirs == NULL || !port_manifest_parse((const char*)m + 1, len - 1, g.theirs, why, sizeof(why))) {
            send_leave(1, "the game check could not be read");
            close_session("%s's game check could not be read (%s).", g.peer_name, g.theirs != NULL ? why : "out of memory");
            return;
        }
        g.have_theirs = 1;
        printf("[vso] %s's game check is here (%d mods)\n", g.peer_name, g.theirs->n_mods);
        break;
    }
    case PORT_VSO_M_RULES:
        if (g.is_host || len != 5 + PORT_VSO_RULES_BYTES) {
            break;
        }
        if (!port_vso_rules_unpack(m + 5, &g.rules)) {
            send_leave(3, "rules out of range");
            close_session("The host's rules are out of range.");
            return;
        }
        g.rules_rev = get32(m + 1);
        g.rules_received = 1;
        g.accepted = 0;
        printf("[vso] the host's rules (revision %u) are here\n", (unsigned)g.rules_rev);
        break;
    case PORT_VSO_M_ACCEPT:
        if (g.is_host && len == 5 && get32(m + 1) == g.rules_rev && g.rules_sent && g.phase == PORT_VSO_RULES) {
            printf("[vso] %s accepts the rules\n", g.peer_name);
            stage_begin(1);
        }
        break;
    case PORT_VSO_M_LEAVE: {
        char text[160];
        size_t n = len > 2 ? len - 2 : 0;

        if (n > sizeof(text) - 1) {
            n = sizeof(text) - 1;
        }
        memcpy(text, m + 2, n);
        text[n] = '\0';
        printf("[vso] %s leaves (%u: %s)\n", g.peer_name, len > 1 ? (unsigned)m[1] : 0u, text);
        g.connection_gone = 1;
        if (len > 1 && m[1] == PORT_VSO_LEAVE_CLAIM) {
            g.peer_claimed = 1; /* this program stopped answering for the stall timeout and the other player claimed the win */
        }
        break; /* the connection's end that follows decides what happens (on_ended) */
    }
    case PORT_VSO_M_TEAM_COMMIT:
        s = stage_of(m, len, 32);
        if (!stage_ok(s)) {
            goto bad;
        }
        g.t_commit_stage = s;
        memcpy(g.t_commit, m + 3, 32);
        printf("[vso] stage %d: %s locked in\n", s, g.peer_name);
        break;
    case PORT_VSO_M_TEAM_REVEAL:
        s = stage_of(m, len, PORT_VSO_TEAM_BYTES + PORT_VSO_NONCE);
        if (!stage_ok(s) || g.t_commit_stage != s || (s == g.stage && g.may[g.my_side] && !g.my_commit_sent)) {
            goto bad; /* a reveal before both commitments would let the other side choose after seeing ours */
        }
        g.t_reveal_early = s != g.stage; /* for the next stage: only fine when this side does not pick in it (stage_begin) */
        g.t_reveal_stage = s;
        memcpy(g.t_record, m + 3, PORT_VSO_TEAM_BYTES);
        memcpy(g.t_nonce, m + 3 + PORT_VSO_TEAM_BYTES, PORT_VSO_NONCE);
        break;
    case PORT_VSO_M_SEED_COMMIT:
        s = stage_of(m, len, 32);
        if (!stage_ok(s)) {
            goto bad;
        }
        g.ts_commit_stage = s;
        memcpy(g.ts_commit, m + 3, 32);
        break;
    case PORT_VSO_M_SEED_REVEAL:
        s = stage_of(m, len, PORT_VSO_NONCE);
        if (s != g.stage || g.ts_commit_stage != s || !g.s_commit_sent) {
            goto bad;
        }
        g.ts_reveal_stage = s;
        memcpy(g.ts_nonce, m + 3, PORT_VSO_NONCE);
        break;
    case PORT_VSO_M_READY:
        s = stage_of(m, len, 0);
        if (!g.is_host || s != g.stage) {
            goto bad;
        }
        g.peer_ready_stage = s;
        printf("[vso] stage %d: %s is ready\n", s, g.peer_name);
        break;
    case PORT_VSO_M_ROUND: {
        PortNetStatus ns;
        uint8_t body[5];
        uint32_t t;
        int ok;

        s = stage_of(m, len, 4);
        if (g.is_host || s != g.stage || !g.ready_sent) {
            goto bad;
        }
        t = get32(m + 3);
        port_net_get_status(&ns);
        ok = port_net_lockstep_active() && ns.tick <= t && !g.armed;
        if (ok) {
            g.armed = 1;
            g.armed_tick = t;
        }
        put32(body, t);
        body[4] = (uint8_t)ok;
        send_staged(PORT_VSO_M_ROUND_ACK, body, 5);
        printf("[vso] stage %d: the host proposes tick %u (here %u): %s\n", s, (unsigned)t, (unsigned)ns.tick, ok ? "agreed" : "too late");
        break;
    }
    case PORT_VSO_M_ROUND_ACK:
        s = stage_of(m, len, 5);
        if (!g.is_host || s != g.stage || !g.proposed || get32(m + 3) != g.proposed_tick) {
            goto bad;
        }
        if (m[7]) {
            g.armed = 1;
            g.armed_tick = g.proposed_tick;
        } else {
            g.proposed = 0; /* proposed again in the next pass */
        }
        port_net_lockstep_release();
        break;
    case PORT_VSO_M_RESULT:
        if (len != 1 + 2 + 1 + 1 + 4 + 4 + 8) {
            goto bad;
        }
        g.t_result_round = (int)get16(m + 1);
        memcpy(g.t_result, m + 3, len - 3);
        break;
    case PORT_VSO_M_REMATCH:
        g.rematch[g.my_side ^ 1] = 1;
        printf("[vso] %s wants a rematch\n", g.peer_name);
        break;
    case PORT_VSO_M_NEW_RULES:
        if (g.is_host) {
            goto bad;
        }
        g.rules_received = 0;
        g.accepted = 0;
        set_phase(PORT_VSO_RULES);
        break;
    default:
    bad:
        printf("[vso] an unexpected session message (type %u, %u bytes) in %s\n", (unsigned)m[0], (unsigned)len, phase_name(g.phase));
        send_leave(4, "an unexpected message");
        close_session("%s's game sent something this one does not expect.", g.peer_name);
        break;
    }
}

/* ---- the round's result -------------------------------------------------------------------------------------------------------- */

static void send_result(void)
{
    uint8_t m[1 + 2 + 1 + 1 + 4 + 4 + 8];

    m[0] = PORT_VSO_M_RESULT;
    put16(m + 1, (uint32_t)g.last_round);
    m[3] = (uint8_t)g.last.winner;
    m[4] = g.last.how;
    put32(m + 5, g.last.score[0]);
    put32(m + 9, g.last.score[1]);
    put64(m + 13, g.last_hash);
    send_msg(m, sizeof(m));
    g.result_sent_round = g.last_round;
}

static void compare_result(void)
{
    uint8_t mine[18];

    if (g.t_result_round != g.result_sent_round || g.result_sent_round == 0) {
        return;
    }
    mine[0] = (uint8_t)g.last.winner;
    mine[1] = g.last.how;
    put32(mine + 2, g.last.score[0]);
    put32(mine + 6, g.last.score[1]);
    put64(mine + 10, g.last_hash);
    g.t_result_round = 0;
    if (memcmp(mine, g.t_result, sizeof(mine)) != 0) {
        send_leave(1, "the round results differ");
        close_session("The two games disagree on the result of round %d (out of step).", g.result_sent_round);
        return;
    }
    g.rounds_compared++;
    printf("[vso] round %d: both games have the same result (winner %d, %s, %u-%u) and state hash %016llX\n", g.result_sent_round,
           g.last.winner, g.last.counted ? "counted" : "played again", (unsigned)g.last.score[0], (unsigned)g.last.score[1],
           (unsigned long long)g.last_hash);
}

/* ---- the connection's end ------------------------------------------------------------------------------------------------------ */

static void on_connection_end(void)
{
    PortVsStatus st;
    int other = g.my_side ^ 1;
    int left = g.net_end == PORT_NET_END_PEER_LEFT || g.net_end == PORT_NET_END_DISCONNECT;

    g.net_ended = 0;
    port_net_lockstep_release();
    g.armed = 0;
    if (g.phase == PORT_VSO_CLOSED || g.phase == PORT_VSO_OFF || g.net_end == PORT_NET_END_CANCELLED) {
        return;
    }
    port_vs_status(&st);
    g.connection_gone = 1;
    if (g.peer_claimed) {
        /* the other player pressed Claim the win while this program sent nothing (minimised, stopped): the series is theirs. During a
         * battle the way out is the closed screen's Back to the game, which starts the program again (owner answer, 2026-11-02). */
        close_session("%s claimed the win: this game stopped responding for over %d s.", g.peer_name, g.stall_timeout_ms / 1000);
        return;
    }
    if (g.net_end == PORT_NET_END_DISCONNECT && g.froze_at_ns != 0 && g.lockstep_started && st.series != NULL &&
        st.series->outcome == PORT_VS_ONGOING) {
        /* this program did not run for longer than the grace timer (a hang, a debugger): the other side has given the connection up and
         * won the series by forfeit; saying "you win" here would give both players the win */
        close_session("This game stopped responding for %u s and lost the connection to %s: %s wins the series.",
                      (unsigned)(g.froze_ms / 1000), g.peer_name, g.peer_name);
        return;
    }
    if (g.phase == PORT_VSO_END) {
        snprintf(g.forfeit_note, sizeof(g.forfeit_note), "%s has left.", g.peer_name);
        return;
    }
    if (left && g.lockstep_started && st.series != NULL && st.series->outcome == PORT_VS_ONGOING) {
        /* owner answer 5: after the grace timer (the connection's timeout) a disconnect forfeits the series; leaving does too */
        snprintf(g.forfeit_note, sizeof(g.forfeit_note), "%s %s: you win the series.", g.peer_name,
                 g.net_end == PORT_NET_END_DISCONNECT ? "lost the connection" : "left");
        printf("[vso] %s\n", g.forfeit_note);
        port_vs_forfeit_why(other, g.net_end == PORT_NET_END_DISCONNECT ? PORT_VS_GONE_CONNECTION : PORT_VS_GONE_LEFT);
        port_vs_replay_note_forfeit(other, g.net_end == PORT_NET_END_DISCONNECT ? PORT_VS_GONE_CONNECTION : PORT_VS_GONE_LEFT);
        if (g.phase != PORT_VSO_BATTLE) {
            set_phase(PORT_VSO_END);
        }
        return;
    }
    if (g.net_end == PORT_NET_END_DESYNC) {
        close_session("%s", g.net_text[0] != '\0' ? g.net_text : "The games went out of step.");
        return;
    }
    close_session("%s", g.net_text[0] != '\0' ? g.net_text : "The connection ended.");
}

/* ---- the frame ------------------------------------------------------------------------------------------------------------------- */

static void auto_frame(void);

static void step(void)
{
    PortNetStatus ns;
    PortVsStatus st;
    int i;

    port_net_get_status(&ns);
    port_vs_status(&st);
    if (port_net_lockstep_active()) {
        g.lockstep_started = 1; /* this process's history is shared with this peer from here on */
    }
    if (ns.peer_name[0] != '\0') {
        copy_name(g.peer_name, ns.peer_name);
    }
    for (i = 0; i < g.inbox_n; i++) {
        if (g.phase != PORT_VSO_CLOSED) {
            handle(g.inbox[i].data, g.inbox[i].len);
        }
        free(g.inbox[i].data);
    }
    g.inbox_n = 0;
    if (g.net_ended) {
        on_connection_end();
    }
    upnp_step();
    if (!port_net_lockstep_active() || ns.stall_ms == 0) {
        g.keep_until_ms = 0; /* the wait is over: the next one shows the buttons after the full stall timeout again */
    }
    switch (g.phase) {
    case PORT_VSO_HOSTING:
    case PORT_VSO_JOINING:
        if (ns.state == PORT_NET_MEASURING || ns.state == PORT_NET_READY) {
            set_phase(PORT_VSO_CHECK);
        }
        break;
    case PORT_VSO_CHECK: {
        char msg[200];
        int r = port_manifest_local_poll(&g.mine, &g.check_progress, msg, sizeof(msg));

        if (r < 0) {
            send_leave(1, "the game check failed");
            close_session("This game's check could not be made: %s", msg);
            break;
        }
        if (r > 0 && !g.manifest_sent) {
            size_t n = 0;
            char* text = port_manifest_serialize(g.mine, 0, &n);
            uint8_t* m = text != NULL ? (uint8_t*)malloc(n + 1) : NULL;

            if (m != NULL) {
                m[0] = PORT_VSO_M_MANIFEST;
                memcpy(m + 1, text, n);
                send_msg(m, n + 1);
                g.manifest_sent = 1;
                printf("[vso] this game's check sent (%u bytes)\n", (unsigned)(n + 1));
            }
            free(m);
            free(text);
        }
        if (g.manifest_sent && g.have_theirs && !g.check_ready) {
            port_manifest_compare(g.mine, g.theirs, g.peer_name, &g.diff);
            g.check_ready = 1;
            if (g.diff.same) {
                port_vs_replay_note_lobby(g.my_side, g.mine); /* OV5: the replay keeps this game's check */
            }
            printf("[vso] the game check: %s (%d differences)\n", g.diff.same ? "the same game" : "the games differ", g.diff.n);
            if (!g.diff.same) {
                for (i = 0; i < g.diff.n; i++) {
                    printf("[vso]   %s: %s\n", port_manifest_area_name(g.diff.line[i].area), g.diff.line[i].text);
                }
                set_phase(PORT_VSO_MISMATCH);
            } else {
                set_phase(PORT_VSO_RULES);
            }
        }
        break;
    }
    case PORT_VSO_PICK:
    case PORT_VSO_STARTING:
        step_stage();
        break;
    case PORT_VSO_BATTLE:
        if (g.round_done) {
            g.round_done = 0;
            if (!g.connection_gone) {
                send_result();
            }
        }
        compare_result();
        if (g.phase != PORT_VSO_BATTLE) {
            break;
        }
        if (st.phase == PORT_VS_OVER) {
            set_phase(PORT_VSO_END);
        } else if (st.phase == PORT_VS_READY && g.result_sent_round != 0 && g.rounds_compared >= g.result_sent_round) {
            stage_begin(0); /* between rounds */
        }
        break;
    case PORT_VSO_END:
        compare_result();
        if (!g.connection_gone && g.rematch[0] && g.rematch[1]) {
            printf("[vso] both want a rematch\n");
            stage_begin(1);
        }
        break;
    default:
        break;
    }
    if (g.phase == PORT_VSO_STARTING && st.phase == PORT_VS_BATTLE) {
        set_phase(PORT_VSO_BATTLE);
    }
    if (g.phase == PORT_VSO_BATTLE && g_sys.cur_scene == SCENE_BATTLE && g.battle_since_ns == 0) {
        g.battle_since_ns = port_clock_ns();
    } else if (g_sys.cur_scene != SCENE_BATTLE) {
        g.battle_since_ns = 0;
    }
    /* the status line */
    switch (g.phase) {
    case PORT_VSO_HOSTING:
        snprintf(g.status, sizeof(g.status), "Waiting for a guest...");
        break;
    case PORT_VSO_JOINING:
        snprintf(g.status, sizeof(g.status), "%s", ns.state == PORT_NET_HANDSHAKE ? "Checking the join code..." : "Connecting...");
        break;
    case PORT_VSO_CHECK:
        snprintf(g.status, sizeof(g.status), "Comparing the two games... %.0f%%", g.check_progress * 100.0f);
        break;
    case PORT_VSO_STARTING:
        snprintf(g.status, sizeof(g.status), "Starting round %d...", st.round);
        break;
    default:
        g.status[0] = '\0';
        break;
    }
}

void port_vso_frame(void)
{
    uint64_t now = port_clock_ns();
    int grace = g.au.on && g.au.timeout_ms > 0 ? g.au.timeout_ms : VSO_GRACE_MS;

    if (g.phase == PORT_VSO_OFF) {
        return;
    }
    if (g.last_frame_ns != 0 && now - g.last_frame_ns >= (uint64_t)grace * 1000000ull && g.lockstep_started) {
        g.froze_at_ns = now;
        g.froze_ms = (uint32_t)((now - g.last_frame_ns) / 1000000ull);
        printf("[vso] this program did not run for %u ms (longer than the grace timer)\n", (unsigned)g.froze_ms);
    } else if (g.froze_at_ns != 0 && now - g.froze_at_ns > (uint64_t)(grace + 5000) * 1000000ull) {
        g.froze_at_ns = 0; /* the connection outlived it */
    }
    g.last_frame_ns = now;
    if (g.unblock_ns != 0 && now >= g.unblock_ns) {
        g.unblock_ns = 0;
        port_input_set_blocked(0); /* the settings menu and the versus root set their own value again on their next pass */
    }
    step();
    if (g.au.on) {
        auto_frame();
    }
}

/* The test hooks' battle side (OV4X), once per game tick after the pads' script step and before the game reads them: the phase trail,
 * stall_tick = SIDE:PHASE, and the scripted presses of a human side (presses). */
static void auto_battle_tick(void)
{
    Auto* a = &g.au;
    int in_battle = g.phase == PORT_VSO_BATTLE && g_sys.cur_scene == SCENE_BATTLE;
    int phase = in_battle ? (int)g_battle.phase : -1;
    uint32_t acting = in_battle ? (uint32_t)g_battle.acting : 0;
    int mine = ((acting >> (g.my_side * 8)) & 7u) != 0;
    PortNetStatus ns;
    char when[24];

    if (!a->on) {
        return;
    }
    port_net_get_status(&ns);
    if (port_net_lockstep_active()) {
        snprintf(when, sizeof(when), "tick %u", (unsigned)ns.tick);
    } else {
        snprintf(when, sizeof(when), "frame %d", g_port_game_frame);
    }
    if (phase != a->phase_seen || acting != a->acting_seen) {
        if (in_battle && a->trail > 0 && a->trail < AUTO_TRAIL_MAX) {
            printf("[vso] test hooks: phase %02X -> %02X, acting %X (%s%s)\n", (unsigned)(a->phase_seen & 0xFF), (unsigned)phase,
                   (unsigned)acting, when, port_net_lockstep_active() ? "" : ", after the lockstep");
            a->trail++;
        }
        a->phase_seen = phase;
        a->acting_seen = acting;
        a->phase_ticks = 0;
    } else {
        a->phase_ticks++;
    }
    if (a->trail == 0 && in_battle && g.connection_gone) {
        a->trail = 1; /* the other player went: the trail shows what this side does next */
        printf("[vso] test hooks: the other player has gone: phase %02X, acting %X (%s)\n", (unsigned)phase, (unsigned)acting, when);
    }
    /* stall_tick = SIDE:PHASE: port_vso_test_stall starts the stall at the next pass */
    if (a->when_side >= 0 && !a->when_ready && in_battle && port_net_lockstep_active() && phase == a->when_phase &&
        ((acting >> (a->when_side * 8)) & 7u) != 0 && a->phase_ticks >= AUTO_WHEN_SETTLE) {
        a->when_ready = 1;
        if (a->trail == 0) {
            a->trail = 1;
        }
        printf("[vso] test hooks: side %d has been in phase %02X for %d ticks (acting %X, %s): the stall starts\n", a->when_side,
               (unsigned)phase, a->phase_ticks, (unsigned)acting, when);
    }
    if (a->press_n == 0) {
        return;
    }
    if (!in_battle) {
        a->press_hold = 0;
        return;
    }
    if (a->press_hold > 0) {
        a->press_hold--;
        port_input_set_virtual(a->press_button, 0, 0, 0, 0, 0, 0);
        return;
    }
    port_input_set_virtual(0, 0, 0, 0, 0, 0, 0); /* neutral between presses: the run owns its pad */
    if (a->press_i < a->press_n && mine && phase == a->press[a->press_i].phase && a->phase_ticks >= AUTO_PRESS_SETTLE &&
        (!a->press[a->press_i].after_gone || g.connection_gone)) {
        a->press_button = a->press[a->press_i].button;
        a->press_hold = 2; /* this tick and two more: one rising edge */
        port_input_set_virtual(a->press_button, 0, 0, 0, 0, 0, 0);
        printf("[vso] test hooks: side %d presses %X in phase %02X (acting %X, %s%s; press %d of %d)\n", g.my_side,
               a->press_button, (unsigned)phase, (unsigned)acting, when,
               port_net_lockstep_active() ? "" : ", its own pad after the lockstep", a->press_i + 1, a->press_n);
        a->press_i++;
        a->phase_ticks = 0;
        if (a->trail == 0) {
            a->trail = 1;
        }
    }
}

void port_vso_tick(void)
{
    PortNetStatus ns;

    auto_battle_tick();
    if (g.phase == PORT_VSO_OFF || !g.armed || !port_net_lockstep_active()) {
        return;
    }
    port_net_get_status(&ns);
    if (ns.tick == g.armed_tick) {
        g.armed = 0;
        if (port_vs_request_round()) {
            PortVsStatus st;

            port_vs_status(&st);
            port_vs_replay_note_round(ns.tick, st.round); /* OV5 */
            printf("[vso] round starts at lockstep tick %u\n", (unsigned)ns.tick);
            port_menu_set_open(0); /* the battle reads the pad: the settings menu would block it */
            if (g.phase != PORT_VSO_BATTLE) {
                set_phase(PORT_VSO_BATTLE);
            }
        } else {
            printf("[vso] tick %u: the round could not start (the versus core is not ready)\n", (unsigned)ns.tick);
        }
    } else if (ns.tick > g.armed_tick) {
        g.armed = 0;
        printf("[vso] tick %u: the agreed start tick %u has passed\n", (unsigned)ns.tick, (unsigned)g.armed_tick);
    }
}

/* ---- actions --------------------------------------------------------------------------------------------------------------------- */

static void reset_connection_state(void)
{
    int i;

    for (i = 0; i < g.inbox_n; i++) {
        free(g.inbox[i].data);
    }
    g.inbox_n = 0;
    g.net_ended = 0;
    g.manifest_sent = 0;
    g.have_theirs = 0;
    g.check_ready = 0;
    g.rules_sent = g.rules_received = g.accepted = 0;
    g.stage = 0;
    g.applied = 0;
    g.peer_ready_stage = 0;
    g.t_commit_stage = g.t_reveal_stage = g.ts_commit_stage = g.ts_reveal_stage = 0;
    g.result_sent_round = g.t_result_round = 0;
    g.rounds_compared = 0;
    g.connection_gone = 0;
    g.forfeit_note[0] = '\0';
    g.closed[0] = '\0';
    g.peer_name[0] = '\0';
    g.stall_timed_out = 0;
    g.keep_until_ms = 0;
    g.peer_claimed = 0;
    g.froze_at_ns = 0;
}

static void net_config(PortNetConfig* cfg)
{
    port_net_config_defaults(cfg);
    cfg->name = g.my_name;
    cfg->build_id = PORT_VERSION_STRING;
    cfg->delay = port_settings_get_int("versus.delay");
    cfg->timeout_ms = g.au.on && g.au.timeout_ms > 0 ? g.au.timeout_ms : VSO_GRACE_MS;
    g.stall_timeout_ms = g.au.on && g.au.stall_timeout_ms > 0 ? g.au.stall_timeout_ms : PORT_VSO_STALL_TIMEOUT_MS;
    cfg->stall_timeout_ms = g.stall_timeout_ms;
}

int port_vso_host(int port, const char* bind_address, const char* code, char* err, int errlen)
{
    PortNetConfig cfg;
    PortNetStatus ns;
    char c[PORT_NET_CODE_LEN + 1];

    if (g.phase != PORT_VSO_START) {
        say(err, errlen, "not at the Host / Join panel");
        return -1;
    }
    if (port_net_state() != PORT_NET_IDLE) {
        port_net_reset();
    }
    reset_connection_state();
    copy_name(g.my_name, port_settings_get_string("versus.name"));
    net_config(&cfg);
    if (code == NULL || code[0] == '\0') {
        port_net_new_code(c);
        code = c;
    }
    cfg.code = code;
    cfg.bind_address = bind_address;
    install_net_callbacks();
    if (port_net_host((unsigned short)port, &cfg, err, errlen) != 0) {
        return -1;
    }
    port_net_get_status(&ns);
    snprintf(g.code, sizeof(g.code), "%.4s-%.4s", ns.code, ns.code + 4);
    if (bind_address != NULL && strcmp(bind_address, "127.0.0.1") == 0) {
        snprintf(g.address, sizeof(g.address), "127.0.0.1:%d", port);
    } else {
        port_net_local_addresses(g.address, sizeof(g.address), port);
    }
    g.is_host = 1;
    g.my_side = 0;
    port_vs_set_local_side(0);
    {
        PortVsSession d;

        port_vs_session_default(&d);
        g.rules = d.rules;
    }
    printf("[vso] hosting on port %d (%s), join code %s\n", port, bind_address != NULL ? bind_address : "all interfaces", g.code);
    upnp_begin(port); /* Try UPnP (versus.upnp): the same port as the network layer's */
    set_phase(PORT_VSO_HOSTING);
    return 0;
}

int port_vso_join(const char* address_port, const char* code, char* err, int errlen)
{
    PortNetConfig cfg;

    if (g.phase != PORT_VSO_START) {
        say(err, errlen, "not at the Host / Join panel");
        return -1;
    }
    if (code == NULL || code[0] == '\0') {
        say(err, errlen, "type the join code the host's screen shows");
        return -1;
    }
    if (port_net_state() != PORT_NET_IDLE) {
        port_net_reset();
    }
    reset_connection_state();
    copy_name(g.my_name, port_settings_get_string("versus.name"));
    net_config(&cfg);
    cfg.code = code;
    install_net_callbacks();
    if (port_net_join(address_port, &cfg, err, errlen) != 0) {
        return -1;
    }
    port_settings_set_string("versus.address", address_port);
    g.is_host = 0;
    g.my_side = 1;
    port_vs_set_local_side(1);
    printf("[vso] joining %s\n", address_port);
    set_phase(PORT_VSO_JOINING);
    return 0;
}

void port_vso_cancel(void)
{
    if (g.phase == PORT_VSO_HOSTING || g.phase == PORT_VSO_JOINING || g.phase == PORT_VSO_MISMATCH || g.phase == PORT_VSO_CHECK ||
        (g.phase == PORT_VSO_CLOSED && !g.lockstep_started)) {
        if (port_net_state() != PORT_NET_IDLE) {
            send_leave(0, "back to the start");
            port_net_cancel();
            port_net_reset();
        }
        upnp_end();
        reset_connection_state();
        set_phase(PORT_VSO_START);
    }
}

void port_vso_set_rules(const PortVsRules* r)
{
    if (g.is_host && g.phase == PORT_VSO_RULES) {
        if (memcmp(&g.rules, r, sizeof(*r)) != 0) {
            g.rules = *r;
            g.rules_sent = 0; /* edited again: offered again */
        }
    }
}

int port_vso_send_rules(char* err, int errlen)
{
    uint8_t m[5 + PORT_VSO_RULES_BYTES];

    if (!g.is_host || g.phase != PORT_VSO_RULES) {
        say(err, errlen, "only the host sets the rules");
        return -1;
    }
    if (!port_vs_rules_validate(&g.rules, err, errlen)) {
        return -1;
    }
    g.rules_rev++;
    m[0] = PORT_VSO_M_RULES;
    put32(m + 1, g.rules_rev);
    port_vso_rules_pack(&g.rules, m + 5);
    if (send_msg(m, sizeof(m)) != 0) {
        say(err, errlen, "not connected");
        return -1;
    }
    g.rules_sent = 1;
    printf("[vso] rules offered (revision %u)\n", (unsigned)g.rules_rev);
    return 0;
}

void port_vso_accept(void)
{
    uint8_t m[5];

    if (g.is_host || g.phase != PORT_VSO_RULES || !g.rules_received || g.accepted) {
        return;
    }
    m[0] = PORT_VSO_M_ACCEPT;
    put32(m + 1, g.rules_rev);
    if (send_msg(m, sizeof(m)) == 0) {
        g.accepted = 1;
        printf("[vso] rules accepted\n");
        stage_begin(1);
    }
}

void port_vso_set_team(const PortVsTeam* t, int computer)
{
    char err[200];

    if (g.phase != PORT_VSO_PICK || g.my_commit_sent) {
        return;
    }
    g.team[g.my_side] = *t;
    g.cpu[g.my_side] = computer != 0;
    if (!port_vs_team_validate(&g.rules, t, err, (int)sizeof(err))) {
        snprintf(g.pick_error, sizeof(g.pick_error), "%s", err);
    } else {
        g.pick_error[0] = '\0';
    }
}

int port_vso_lock_in(char* err, int errlen)
{
    uint8_t h[32];

    if (g.phase != PORT_VSO_PICK || !g.may[g.my_side] || g.my_commit_sent) {
        say(err, errlen, "nothing to lock in now");
        return -1;
    }
    if (!port_vs_team_validate(&g.rules, &g.team[g.my_side], err, errlen)) {
        return -1;
    }
    port_vso_team_pack(&g.team[g.my_side], g.cpu[g.my_side], g.my_record);
    random_bytes(g.my_nonce, PORT_VSO_NONCE);
    port_vso_commit(g.my_record, PORT_VSO_TEAM_BYTES, g.my_nonce, h);
    send_staged(PORT_VSO_M_TEAM_COMMIT, h, 32);
    g.my_commit_sent = 1;
    {
        char line[160];

        port_vs_team_write(&g.team[g.my_side], line, (int)sizeof(line));
        printf("[vso] stage %d: locked in: %s%s\n", g.stage, line, g.cpu[g.my_side] ? " (computer)" : "");
    }
    return 0;
}

void port_vso_rematch(void)
{
    uint8_t m[1] = { PORT_VSO_M_REMATCH };

    if (g.phase != PORT_VSO_END || g.connection_gone || g.rematch[g.my_side]) {
        return;
    }
    if (send_msg(m, 1) == 0) {
        g.rematch[g.my_side] = 1;
        printf("[vso] rematch asked\n");
    }
}

void port_vso_change_rules(void)
{
    uint8_t m[1] = { PORT_VSO_M_NEW_RULES };

    if (!g.is_host || g.phase != PORT_VSO_END || g.connection_gone) {
        return;
    }
    if (send_msg(m, 1) == 0) {
        g.rules_sent = 0;
        set_phase(PORT_VSO_RULES);
    }
}

void port_vso_leave(void)
{
    if (g.phase == PORT_VSO_OFF) {
        return;
    }
    printf("[vso] leaving the session\n");
    send_leave(0, "left");
    port_vso_back_to_game();
}

void port_vso_back_to_game(void)
{
    PortVsStatus st;

    port_vs_status(&st);
    printf("[vso] back to the game (from %s)\n", phase_name(g.phase));
    if (port_net_state() != PORT_NET_IDLE) {
        port_net_cancel();
    }
    port_net_lockstep_release();
    upnp_end();
    port_vs_replay_stop("left the session"); /* OV5: the replay's last record */
    if (g.au.on) {
        /* the test hooks end the run here (their exit status says whether the end was the expected one) */
        g.quit = 1;
        g.exit_code = g.phase == PORT_VSO_CLOSED && !g.au.expect_closed ? 3 : 0;
        return;
    }
    if (st.phase == PORT_VS_BATTLE || st.phase == PORT_VS_STARTING) {
        /* in the middle of a battle there is no way back to the title without the battle's own end: a fresh start of the program */
        port_relaunch_request(PORT_RELAUNCH_NORMAL);
        g.quit = 1;
        return;
    }
    port_net_reset();
    port_vs_end(1); /* GameData restored, on to the title */
    if (g.locks_held) {
        port_cheats_unlock();
        g.locks_held = 0;
    }
    reset_connection_state();
    g.phase = PORT_VSO_OFF;
    port_menu_set_open(0);
    printf("[vso] back to the game\n");
}

void port_vso_keep_waiting(void)
{
    PortNetStatus ns;

    port_net_get_status(&ns);
    if (!port_net_lockstep_active() || ns.stall_ms == 0) {
        return;
    }
    g.keep_until_ms = ns.stall_ms + (uint32_t)g.stall_timeout_ms;
    printf("[vso] Keep waiting: %s has not answered for %u ms; asked again after another %d s\n", g.peer_name, (unsigned)ns.stall_ms,
           g.stall_timeout_ms / 1000);
    block_input_briefly();
}

void port_vso_claim_win(void)
{
    PortVsoView v;
    PortNetStatus ns;
    int other = g.my_side ^ 1;

    port_vso_view(&v);
    if (!v.can_claim) {
        return;
    }
    port_net_get_status(&ns);
    printf("[vso] Claim the win: %s has not answered for %u ms (lockstep tick %u)\n", g.peer_name, (unsigned)ns.stall_ms,
           (unsigned)ns.tick);
    /* the same as a disconnect after the grace timer (on_connection_end), with the reason the other side shows if it comes back */
    send_leave(PORT_VSO_LEAVE_CLAIM, "claimed the win: this game stopped responding");
    port_net_cancel();
    port_net_lockstep_release();
    g.armed = 0;
    g.connection_gone = 1;
    upnp_end();
    snprintf(g.forfeit_note, sizeof(g.forfeit_note), "%s was not responding: you win the series.", g.peer_name);
    printf("[vso] %s\n", g.forfeit_note);
    port_vs_forfeit_why(other, PORT_VS_GONE_NOT_RESPONDING); /* during a battle: that side goes to the computer and the battle ends before the next turn */
    port_vs_replay_note_forfeit(other, PORT_VS_GONE_NOT_RESPONDING);
    if (g.phase != PORT_VSO_BATTLE) {
        set_phase(PORT_VSO_END);
    }
    block_input_briefly();
}

void port_vso_request_session_process(void)
{
    if (g.process && g.phase != PORT_VSO_OFF) {
        return; /* already one (the restarted program keeps the arguments, a --menu-script with versus=start among them) */
    }
    port_relaunch_request(PORT_RELAUNCH_VERSUS);
    g.quit = 1;
}

/* ---- the view ---------------------------------------------------------------------------------------------------------------------- */

static int menu_phase(int phase)
{
    return phase == 5 || phase == 6 || phase == 7 || phase == 8 || (phase >= 0x13 && phase <= 0x16) || phase == 0x7E;
}

void port_vso_view(PortVsoView* v)
{
    PortNetStatus ns;
    PortVsStatus st;

    memset(v, 0, sizeof(*v));
    v->phase = g.phase;
    v->session_process = g.process;
    v->is_host = g.is_host;
    v->lockstep_started = g.lockstep_started;
    copy_name(v->my_name, g.my_name[0] != '\0' ? g.my_name : port_settings_get_string("versus.name"));
    snprintf(v->peer_name, sizeof(v->peer_name), "%s", g.peer_name);
    snprintf(v->code, sizeof(v->code), "%s", g.code);
    snprintf(v->address, sizeof(v->address), "%s", g.address);
    snprintf(v->status, sizeof(v->status), "%s", g.status);
    snprintf(v->closed, sizeof(v->closed), "%s", g.closed);
    v->check_ready = g.check_ready;
    v->check_progress = g.check_progress;
    v->mine = g.mine;
    v->theirs = g.have_theirs ? g.theirs : NULL;
    v->diff = g.check_ready ? &g.diff : NULL;
    v->rules = g.rules;
    v->rules_received = g.rules_received;
    v->rules_sent = g.rules_sent;
    v->stage = g.stage;
    v->may_pick[0] = g.may[0];
    v->may_pick[1] = g.may[1];
    v->locked[g.my_side] = g.my_commit_sent;
    v->locked[g.my_side ^ 1] = g.t_commit_stage == g.stage && g.stage != 0;
    v->my_team = g.team[g.my_side];
    snprintf(v->pick_error, sizeof(v->pick_error), "%s", g.pick_error);
    port_vs_status(&st);
    v->session = st.session;
    v->series = st.series;
    v->my_side = g.my_side;
    v->rematch[0] = g.rematch[0];
    v->rematch[1] = g.rematch[1];
    snprintf(v->forfeit_note, sizeof(v->forfeit_note), "%s", g.forfeit_note);
    port_net_get_status(&ns);
    v->rtt_ms = ns.rtt_ms;
    v->delay = ns.delay;
    if (port_net_lockstep_active() && ns.waiting[0] != '\0') {
        uint32_t after = g.keep_until_ms != 0 ? g.keep_until_ms : (uint32_t)g.stall_timeout_ms;

        snprintf(v->waiting, sizeof(v->waiting), "%s", ns.waiting);
        v->stall_s = (int)(ns.stall_ms / 1000);
        v->stall_timeout_s = g.stall_timeout_ms / 1000;
        v->not_responding = ns.stall_ms >= after;
        v->can_claim = v->not_responding && claimable();
    } else {
        g.stall_timed_out = 0;
    }
    upnp_view(v);
    if (g.phase == PORT_VSO_BATTLE && g_sys.cur_scene == SCENE_BATTLE && st.session != NULL) {
        /* the masks hold bit side * 8 + monster (battle_mask_pop takes the lowest); the note follows the hook: the acting monster and the
         * one whose rows the menu draws (menu_actor, which lags a turn change by a few ticks) both on the other side */
        int acting_side = ((uint32_t)g_battle.acting & 7u) != 0 ? 0 : 1;
        int menu_side = ((uint32_t)g_battle.menu_actor & 7u) != 0 ? 0 : 1;
        int other = g.my_side ^ 1;

        if (g_battle.acting != 0 && g_battle.menu_actor != 0 && acting_side == other && menu_side == other && menu_phase(g_battle.phase) &&
            st.session->player[other].hide_menu) {
            snprintf(v->choosing, sizeof(v->choosing), "%s is choosing...", g.peer_name);
        }
        v->banner = !g.is_host && g.battle_since_ns != 0 && port_clock_ns() - g.battle_since_ns < (uint64_t)VSO_BANNER_MS * 1000000ull;
    }
}

int port_vso_active(void)
{
    return g.phase != PORT_VSO_OFF;
}

int port_vso_my_side(void)
{
    return g.phase != PORT_VSO_OFF ? g.my_side : -1;
}

int port_vso_phase(void)
{
    return g.phase;
}

int port_vso_locks_pacing(void)
{
    return g.phase != PORT_VSO_OFF && !(g.au.on && g.au.turbo);
}

int port_vso_quit_requested(void)
{
    return g.quit;
}

int port_vso_exit_code(void)
{
    return g.exit_code;
}

void port_vso_shutdown(void)
{
    int i;

    if (g.phase != PORT_VSO_OFF && port_net_state() != PORT_NET_IDLE && port_net_state() != PORT_NET_ENDED) {
        send_leave(0, "the program was closed");
        port_net_cancel();
    }
    upnp_end(); /* the removal itself: port_upnp_shutdown at exit waits for it */
    for (i = 0; i < g.inbox_n; i++) {
        free(g.inbox[i].data);
    }
    g.inbox_n = 0;
    if (g.theirs != NULL) {
        port_manifest_free(g.theirs);
        free(g.theirs);
        g.theirs = NULL;
    }
    if (g.locks_held) {
        port_cheats_unlock();
        g.locks_held = 0;
    }
}

/* ---- the session process --------------------------------------------------------------------------------------------------------- */

static int load_auto(const char* path, char* err, int errlen);

static int g_cli_lobby;
static const char* g_cli_auto;

int port_vso_parse_arg(int argc, char** argv, int* i)
{
    if (strcmp(argv[*i], "--versus-lobby") == 0) {
        g_cli_lobby = 1;
        return 1;
    }
    if (strcmp(argv[*i], "--vs-auto") == 0) {
        if (*i + 1 >= argc) {
            fprintf(stderr, "--vs-auto needs a file\n");
            return -1;
        }
        g_cli_auto = argv[++*i];
        g_cli_lobby = 1;
        return 1;
    }
    return 0;
}

int port_vso_cli_active(void)
{
    return g_cli_lobby;
}

int port_vso_begin_process(char* err, int errlen)
{
    PortVsSession s;

    if (!g_cli_lobby) {
        return 1;
    }
    if (g_cli_auto != NULL && !load_auto(g_cli_auto, err, errlen)) {
        return 0;
    }
    /* A placeholder session for the boot (the versus core needs a valid record to queue); the lobby replaces it before the first round
     * (port_vs_restart). Two teams any disc has. */
    port_vs_session_default(&s);
    if (!port_vs_team_parse("1@30; 1@30, 8@30, 3@30", &s.player[0].team, err, errlen) ||
        !port_vs_team_parse("2@30; 4@30, 5@30, 6@30", &s.player[1].team, err, errlen)) {
        return 0;
    }
    s.player[0].controller = PORT_VS_COMPUTER;
    s.player[1].controller = PORT_VS_COMPUTER;
    if (!port_vs_begin(&s, 0, err, errlen)) {
        return 0;
    }
    port_vs_set_observer(&k_observer);
    port_cheats_lock("off in online versus");
    g.locks_held = 1;
    g.process = 1;
    copy_name(g.my_name, g.au.on && g.au.name[0] != '\0' ? g.au.name : port_settings_get_string("versus.name"));
    if (g.au.on && g.au.name[0] != '\0') {
        port_settings_set_string("versus.name", g.au.name);
    }
    port_manifest_local_begin(); /* the game check is built in the background while the player picks Host or Join */
    g.phase = PORT_VSO_START;
    g.au.phase_since_ns = port_clock_ns();
    port_menu_open_tab("versus"); /* the Host / Join panel is the first thing the session process shows */
    if (g.au.on && g.au.shots[0] != '\0') {
        g.au.shot_phase = PORT_VSO_START;
        g.au.shot_at_ns = port_clock_ns() + 8000000000ull; /* the window is up and the boot's loads are past */
        snprintf(g.au.shot_tag, sizeof(g.au.shot_tag), "start");
    }
    printf("[vso] online versus session process: the lobby is up\n");
    return 1;
}

/* ---- the test hooks (--vs-auto) -------------------------------------------------------------------------------------------------- */

static char* trim(char* s)
{
    char* e;

    while (*s == ' ' || *s == '\t') {
        s++;
    }
    e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) {
        *--e = '\0';
    }
    return s;
}

static int auto_parse_presses(Auto* a, const char* v)
{
    static const struct {
        const char* name;
        unsigned bits;
    } k[] = { { "A", 0x100 }, { "B", 0x200 },  { "X", 0x400 },    { "Y", 0x800 },  { "Z", 0x10 },   { "R", 0x20 },
              { "L", 0x40 },  { "START", 0x1000 }, { "UP", 0x8 }, { "DOWN", 0x4 }, { "LEFT", 0x1 }, { "RIGHT", 0x2 } };
    const char* p = v;

    a->press_n = 0;
    while (*p != '\0') {
        char item[32];
        size_t len = strcspn(p, ",");
        char* c;
        size_t i;

        if (len == 0 || len >= sizeof(item) || a->press_n >= (int)(sizeof(a->press) / sizeof(a->press[0]))) {
            return 0;
        }
        memcpy(item, p, len);
        item[len] = '\0';
        p += len + (p[len] == ',');
        c = strchr(item, ':');
        if (c == NULL) {
            return 0;
        }
        *c++ = '\0';
        a->press[a->press_n].after_gone = item[0] == '!';
        a->press[a->press_n].phase = (int)strtol(item + (item[0] == '!'), NULL, 16);
        a->press[a->press_n].button = 0;
        for (i = 0; i < sizeof(k) / sizeof(k[0]); i++) {
            if (strcmp(c, k[i].name) == 0) {
                a->press[a->press_n].button = k[i].bits;
            }
        }
        if (a->press[a->press_n].button == 0) {
            return 0;
        }
        a->press_n++;
    }
    return a->press_n > 0;
}

static int load_auto(const char* path, char* err, int errlen)
{
    FILE* f = fopen(path, "rb");
    char line[512];
    int n = 0;
    Auto* a = &g.au;

    if (f == NULL) {
        say(err, errlen, "--vs-auto: cannot read %s", path);
        return 0;
    }
    memset(a, 0, sizeof(*a));
    a->on = 1;
    a->port = 47821;
    a->retries = 20;
    a->when_side = -1;
    a->phase_seen = -1;
    port_vs_session_default(&a->sess);
    while (fgets(line, sizeof(line), f) != NULL) {
        char* k;
        char* v;
        char* eq;

        n++;
        k = trim(line);
        if (*k == '\0' || *k == '#' || *k == ';') {
            continue;
        }
        eq = strchr(k, '=');
        if (eq == NULL) {
            say(err, errlen, "--vs-auto %s line %d: key = value expected", path, n);
            fclose(f);
            return 0;
        }
        *eq = '\0';
        v = trim(eq + 1);
        k = trim(k);
        if (strcmp(k, "role") == 0) {
            a->role = strcmp(v, "host") == 0 ? 1 : strcmp(v, "join") == 0 ? 2 : 0;
        } else if (strcmp(k, "port") == 0) {
            a->port = atoi(v);
        } else if (strcmp(k, "address") == 0) {
            snprintf(a->address, sizeof(a->address), "%s", v);
        } else if (strcmp(k, "code") == 0) {
            snprintf(a->code, sizeof(a->code), "%s", v);
        } else if (strcmp(k, "name") == 0) {
            snprintf(a->name, sizeof(a->name), "%s", v);
        } else if (strcmp(k, "session") == 0) {
            if (!port_vs_session_load(v, &a->sess, err, errlen)) {
                fclose(f);
                return 0;
            }
        } else if (strcmp(k, "computer") == 0) {
            a->computer = atoi(v);
        } else if (strcmp(k, "change_after") == 0) {
            a->change_after = atoi(v);
        } else if (strcmp(k, "change_team") == 0) {
            if (!port_vs_team_parse(v, &a->change_team, err, errlen)) {
                fclose(f);
                return 0;
            }
        } else if (strcmp(k, "leave") == 0) {
            snprintf(a->leave, sizeof(a->leave), "%s", v);
            a->expect_closed = 1;
        } else if (strcmp(k, "rematch") == 0) {
            a->rematch = atoi(v);
        } else if (strcmp(k, "stall_tick") == 0) {
            a->stall_pick = strcmp(v, "pick") == 0;
            a->stall_tick = a->stall_pick ? 0 : (uint32_t)strtoul(v, NULL, 0);
            if (strchr(v, ':') != NULL) {
                /* SIDE:PHASE (hex phase): when that side's monster acts in that battle phase */
                a->when_side = atoi(v);
                a->when_phase = (int)strtol(strchr(v, ':') + 1, NULL, 16);
                a->stall_tick = 0;
            }
        } else if (strcmp(k, "presses") == 0) {
            if (!auto_parse_presses(a, v)) {
                say(err, errlen, "--vs-auto %s line %d: presses = [!]PHASE:BUTTON,... (hex phase; A B X Y Z L R START UP DOWN LEFT RIGHT)",
                    path, n);
                fclose(f);
                return 0;
            }
        } else if (strcmp(k, "stall_ms") == 0) {
            a->stall_ms = atoi(v);
        } else if (strcmp(k, "stall_live") == 0) {
            a->stall_live = atoi(v);
        } else if (strcmp(k, "stall_timeout") == 0) {
            a->stall_timeout_ms = atoi(v);
        } else if (strcmp(k, "not_responding") == 0) {
            a->nr_action = strcmp(v, "wait") == 0 ? 1 : strcmp(v, "claim") == 0 ? 2 : 0;
            if (a->nr_action == 0) {
                say(err, errlen, "--vs-auto %s line %d: not_responding = wait or claim", path, n);
                fclose(f);
                return 0;
            }
        } else if (strcmp(k, "press_via") == 0) {
            snprintf(a->nr_via, sizeof(a->nr_via), "%s", v);
        } else if (strcmp(k, "end_press") == 0 || strcmp(k, "closed_press") == 0) {
            int via = strcmp(v, "key") == 0 ? 1 : strcmp(v, "pad") == 0 ? 2 : 0;

            if (via == 0) {
                say(err, errlen, "--vs-auto %s line %d: %s = key or pad", path, n, k);
                fclose(f);
                return 0;
            }
            *(k[0] == 'e' ? &a->end_press : &a->closed_press) = via;
        } else if (strcmp(k, "upnp") == 0) {
            a->upnp = atoi(v);
        } else if (strcmp(k, "leave_hosting") == 0) {
            a->leave_hosting = atoi(v);
        } else if (strcmp(k, "shots") == 0) {
            snprintf(a->shots, sizeof(a->shots), "%s", v);
        } else if (strcmp(k, "turbo") == 0) {
            a->turbo = atoi(v);
        } else if (strcmp(k, "timeout") == 0) {
            a->timeout_ms = atoi(v);
        } else if (strcmp(k, "expect_closed") == 0) {
            a->expect_closed = atoi(v);
        } else if (strcmp(k, "save_replay") == 0) {
            a->save_replay = atoi(v) != 0;
        } else if (strcmp(k, "seeds") == 0) {
            char* p = v;

            for (a->seed_count = 0; a->seed_count < 8 && *p != '\0'; a->seed_count++) {
                a->seeds[a->seed_count] = (uint32_t)strtoul(p, &p, 16);
                p += strspn(p, ", ");
            }
        } else {
            say(err, errlen, "--vs-auto %s line %d: unknown key '%s'", path, n, k);
            fclose(f);
            return 0;
        }
    }
    fclose(f);
    if (a->role == 0) {
        say(err, errlen, "--vs-auto %s: role = host or join is needed", path);
        return 0;
    }
    if (a->code[0] == '\0') {
        snprintf(a->code, sizeof(a->code), "TESTCODE");
    }
    if (a->role == 2 && a->address[0] == '\0') {
        snprintf(a->address, sizeof(a->address), "127.0.0.1:%d", a->port);
    }
    if (a->nr_via[0] == '\0') {
        snprintf(a->nr_via, sizeof(a->nr_via), "direct");
    }
    port_settings_set_int("versus.upnp", a->upnp != 0); /* the Host panel's box, as the button reads it (a scratch settings file) */
    printf("[vso] test hooks: %s, port %d, code %s\n", a->role == 1 ? "host" : "join", a->port, a->code);
    return 1;
}

static void auto_shot(const char* tag)
{
    char path[600];

    if (g.au.shots[0] == '\0') {
        return;
    }
    snprintf(path, sizeof(path), "%s/%s_%02d_%s.png", g.au.shots, g.au.role == 1 ? "host" : "guest", ++g.au.shot_n, tag);
    if (port_screenshot_png(path)) {
        printf("[vso] screenshot %s\n", path);
    } else {
        printf("[vso] the screenshot %s could not be taken\n", path);
    }
}

static int phase_age_ms(void)
{
    return (int)((port_clock_ns() - g.au.phase_since_ns) / 1000000ull);
}

/* OVFOCUS: 1 once this end or closed screen is really up for a test press: OV6's win screen has gone (a press while it shows only
 * skips it) and the screen has been drawn twice since, so the tab's focus request has been served. */
static int auto_screen_ready(Auto* a)
{
    if (port_vs_view_win_up()) {
        a->screen_seen_ns = 0;
        return 0;
    }
    if (a->screen_seen_ns != g.au.phase_since_ns) {
        a->screen_seen_ns = g.au.phase_since_ns;
        a->screen_draws = port_menu_versus_screen_draws();
        return 0;
    }
    return port_menu_versus_screen_draws() - a->screen_draws >= 2;
}

static void auto_frame(void)
{
    Auto* a = &g.au;
    char err[200];
    PortVsoView v;
    PortVsStatus st;

    port_vso_view(&v);
    port_vs_status(&st);
    if (a->shot_at_ns != 0 && port_clock_ns() >= a->shot_at_ns) {
        a->shot_at_ns = 0;
        if (a->shot_phase == g.phase) {
            auto_shot(a->shot_tag);
        }
    }
    if (a->shots[0] != '\0') {
        if (v.waiting[0] != '\0' && !a->wait_shot_done && port_net_lockstep_active()) {
            PortNetStatus ns;

            port_net_get_status(&ns);
            if (ns.stall_ms > 1500) {
                a->wait_shot_done = 1;
                auto_shot("waiting"); /* drawn by the stall path's frames (port_loop.c) */
            }
        }
        if (v.choosing[0] != '\0' && !a->choosing_shot_done) {
            a->choosing_shot_done = 1;
            auto_shot("choosing");
        }
        if (v.banner && !a->banner_shot_done && port_clock_ns() - g.battle_since_ns > 2500000000ull) {
            a->banner_shot_done = 1;
            auto_shot("top_side_banner");
        }
    }
    if (g.phase == PORT_VSO_BATTLE && g_sys.cur_scene == SCENE_BATTLE && port_net_lockstep_active()) {
        /* a line every 600 lockstep ticks of a battle: where a long one is (the test logs) */
        PortNetStatus ns;
        static uint32_t last_line;

        port_net_get_status(&ns);
        if (ns.tick / 600u != last_line) {
            last_line = ns.tick / 600u;
            printf("[vso] battle at tick %u: phase %02X, acting %X, menu actor %X, queue rounds %d, timer %d\n", (unsigned)ns.tick,
                   (unsigned)g_battle.phase, (unsigned)g_battle.acting, (unsigned)g_battle.menu_actor, (int)g_battle.order_head,
                   (int)g_battle.timer);
        }
    }
    if (v.can_claim && a->nr_action != 0 && !a->nr_pending && a->nr_seen_ns == 0) {
        a->nr_seen_ns = port_clock_ns();
    }
    if (v.can_claim && a->nr_action != 0 && !a->nr_pending && port_clock_ns() - a->nr_seen_ns > 500000000ull) {
        /* the stall buttons: pressed through the real input path (keyboard, gamepad, mouse in turn from press_via) or called directly */
        char via[16] = "direct";
        const char* list = a->nr_via;
        int i;

        if (a->shots[0] != '\0' && !a->nr_shot_done) {
            a->nr_shot_done = 1;
            auto_shot("not_responding");
        }
        for (i = 0; i < a->nr_presses && list != NULL; i++) {
            list = strchr(list, ',');
            list = list != NULL ? list + 1 : NULL;
        }
        if (list == NULL) {
            list = strrchr(a->nr_via, ',') != NULL ? strrchr(a->nr_via, ',') + 1 : a->nr_via; /* the last one again */
        }
        snprintf(via, sizeof(via), "%.*s", (int)strcspn(list, ","), list);
        a->nr_presses++;
        a->nr_seen_ns = 0;
        printf("[vso] test hooks: %s is not responding (%d s): pressing %s (%s, press %d)\n", g.peer_name, v.stall_s,
               a->nr_action == 1 ? "Keep waiting" : "Claim the win", via, a->nr_presses);
        if (strcmp(via, "key") == 0 || strcmp(via, "pad") == 0 || strcmp(via, "mouse") == 0) {
            a->nr_pending = 1;
            port_menu_versus_stall_test_press(a->nr_action == 1 ? 0 : 1, via[0] == 'k' ? 0 : via[0] == 'p' ? 1 : 2);
        } else if (a->nr_action == 1) {
            port_vso_keep_waiting();
        } else {
            port_vso_claim_win();
        }
    } else if (a->nr_pending && !v.can_claim) {
        a->nr_pending = 0; /* the press went through: the buttons are gone */
    }
    if (a->upnp && g.upnp_on && (v.upnp_state == PORT_UPNP_MAPPED || v.upnp_state == PORT_UPNP_FAILED) && a->upnp_shot != v.upnp_state &&
        g.phase == PORT_VSO_HOSTING) {
        if (a->shot_at_ns == 0) {
            a->upnp_shot = v.upnp_state; /* the hosting screen with the router's answer */
            a->shot_phase = g.phase;
            a->shot_at_ns = port_clock_ns() + 600000000ull;
            snprintf(a->shot_tag, sizeof(a->shot_tag), "upnp_%s", v.upnp_state == PORT_UPNP_MAPPED ? "mapped" : "failed");
            printf("[vso] test hooks: the hosting screen says: %s%s%s\n", v.upnp_address[0] != '\0' ? v.upnp_address : "",
                   v.upnp_address[0] != '\0' ? "; " : "", v.upnp_text);
        }
    }
    if (a->shot_at_ns != 0) {
        return; /* let the screenshot of the new screen be taken before acting on it */
    }
    switch (g.phase) {
    case PORT_VSO_START:
        if (a->shot_at_ns != 0) {
            break; /* the Host / Join panel's screenshot first */
        }
        if (a->closed_press_done) {
            /* back here from the closed screen's press: the panel is drawn (and takes the navigation) before this side hosts or
             * joins again, with or without the screenshots' delay (menu_focus checks the focus line) */
            if (a->start_seen_ns != g.au.phase_since_ns) {
                a->start_seen_ns = g.au.phase_since_ns;
                a->start_draws = port_menu_versus_start_draws();
                break;
            }
            if (port_menu_versus_start_draws() - a->start_draws < 2) {
                break;
            }
        }
        if (a->role == 1) {
            if (port_vso_host(a->port, "127.0.0.1", a->code, err, (int)sizeof(err)) != 0) {
                printf("[vso] test hooks: hosting failed: %s\n", err);
                g.quit = 1;
                g.exit_code = 5;
            }
        } else if (port_clock_ns() >= a->next_try_ns) {
            if (port_vso_join(a->address, a->code, err, (int)sizeof(err)) != 0) {
                printf("[vso] test hooks: joining failed: %s\n", err);
                g.quit = 1;
                g.exit_code = 5;
            }
        }
        break;
    case PORT_VSO_HOSTING:
        if (a->leave_hosting && (!a->upnp || a->upnp_shot != 0 || phase_age_ms() > 15000)) {
            printf("[vso] test hooks: no guest; hosting stops (Cancel), then Back to the game\n");
            a->expect_closed = 1;
            port_vso_cancel();
            port_vso_back_to_game();
        }
        break;
    case PORT_VSO_RULES:
        if (g.is_host && !g.rules_sent) {
            port_vso_set_rules(&a->sess.rules);
            if (port_vso_send_rules(err, (int)sizeof(err)) != 0) {
                printf("[vso] test hooks: the rules were refused: %s\n", err);
                g.quit = 1;
                g.exit_code = 3;
            }
        } else if (!g.is_host && g.rules_received && !g.accepted) {
            if (a->shots[0] != '\0' && !a->rules_shot_done) {
                a->rules_shot_done = 1; /* the host's rules as the guest reads them, before Accept or Leave */
                a->shot_phase = g.phase;
                a->shot_at_ns = port_clock_ns() + 900000000ull;
                snprintf(a->shot_tag, sizeof(a->shot_tag), "rules_review");
                break;
            }
            if (strcmp(a->leave, "rules") == 0) {
                port_vso_leave();
            } else {
                port_vso_accept();
            }
        }
        break;
    case PORT_VSO_PICK:
        if (g.may[g.my_side] && !g.my_commit_sent) {
            PortVsTeam t = a->sess.player[g.my_side].team;
            PortVsStatus s2;

            if (strcmp(a->leave, "pick") == 0) {
                port_vso_leave();
                break;
            }
            port_vs_status(&s2);
            if (!g.new_series && a->change_after > 0 && s2.series != NULL && s2.series->played == a->change_after) {
                t = a->change_team;
                printf("[vso] test hooks: changing the team after round %d\n", a->change_after);
            } else if (!g.new_series && s2.session != NULL) {
                t = s2.session->player[g.my_side].team; /* keep the team */
            }
            port_vso_set_team(&t, a->computer);
            if (port_vso_lock_in(err, (int)sizeof(err)) != 0) {
                printf("[vso] test hooks: lock in refused: %s\n", err);
                g.quit = 1;
                g.exit_code = 3;
            }
        }
        break;
    case PORT_VSO_BATTLE:
        if (strcmp(a->leave, "battle") == 0 && g_sys.cur_scene == SCENE_BATTLE && port_net_lockstep_active() && phase_age_ms() > 6000) {
            printf("[vso] test hooks: Leave during the battle\n"); /* the other side's forfeit says "left" / "gave up" (OV4X) */
            port_vso_leave();
        }
        break;
    case PORT_VSO_END:
        if (a->save_replay == 1 && phase_age_ms() > 1500) {
            char e[300];

            a->save_replay = port_vs_replay_save(e, (int)sizeof(e)) ? 2 : 3; /* OV5: [Save replay] */
        } else if (a->save_replay == 2 && phase_age_ms() > 2200) {
            auto_shot("replay_saved");
            a->save_replay = 3;
        }
        if (phase_age_ms() < 2500) {
            break;
        }
        if (a->end_press != 0 && !a->end_press_done) {
            if (!auto_screen_ready(a)) {
                break; /* the win screen first (OV6), then the opened tab's focus */
            }
            auto_shot("end_screen"); /* the end screen with its focus, before the press (--shots) */
            a->end_press_done = 1; /* the button the end screen's tab put the navigation on gets it (Rematch, or Leave) */
            a->end_press_ns = port_clock_ns();
            printf("[vso] test hooks: the end screen: pressing %s without moving the navigation\n", a->end_press == 1 ? "Enter" : "A");
            port_menu_versus_test_activate(a->end_press - 1);
            break;
        }
        if (a->end_press != 0 && port_clock_ns() - a->end_press_ns < 3500000000ull) {
            break; /* the press's own action first */
        }
        if (a->rematch > 0 && !g.connection_gone) {
            if (!g.rematch[g.my_side]) {
                a->rematch--;
                port_vso_rematch();
            }
        } else if (!g.rematch[g.my_side] || g.connection_gone) {
            printf("[vso] test hooks: the series is over; leaving\n");
            port_vso_leave();
        }
        break;
    case PORT_VSO_MISMATCH:
        if (phase_age_ms() > 2500) {
            printf("[vso] test hooks: the games differ; leaving\n");
            a->expect_closed = 1;
            port_vso_back_to_game();
        }
        break;
    case PORT_VSO_CLOSED:
        if (!g.is_host && !g.lockstep_started && a->retries > 0 && strstr(g.closed, "connect") != NULL && !a->expect_closed) {
            /* the host's program was not listening yet: try again */
            a->retries--;
            a->next_try_ns = port_clock_ns() + 1000000000ull;
            port_vso_cancel();
        } else if (a->closed_press != 0 && !a->closed_press_done) {
            if (phase_age_ms() <= 2000 || !auto_screen_ready(a)) {
                break; /* the win screen first (OV6), then the opened tab's focus */
            }
            a->closed_press_done = 1;
            a->closed_press_screen_ns = g.au.phase_since_ns; /* this closed screen (a later one is left by the call) */
            printf("[vso] test hooks: the closed screen: pressing %s without moving the navigation\n", a->closed_press == 1 ? "Enter" : "A");
            port_menu_versus_test_activate(a->closed_press - 1);
        } else if (phase_age_ms() > (a->closed_press_screen_ns == g.au.phase_since_ns ? 8000 : 2000)) {
            if (a->closed_press_screen_ns == g.au.phase_since_ns) {
                printf("[vso] test hooks: the closed screen's press did nothing\n");
            }
            port_vso_back_to_game();
        }
        break;
    default:
        break;
    }
}

int port_vso_test_stall(void)
{
    PortNetStatus ns;
    Auto* a = &g.au;

    if (a->stall_done == 1) {
        /* stall_live: the loop goes on (events, the connection, the lobby), no tick runs: the other side waits for this one */
        if (port_clock_ns() < a->stall_end_ns) {
            port_sleep_until_ns(port_clock_ns() + 2000000ull);
            return 1;
        }
        a->stall_done = 2;
        printf("[vso] test hooks: this side goes on\n");
        return 0;
    }
    if (!a->on || a->stall_ms <= 0 || a->stall_done == 2 || !port_net_lockstep_active()) {
        return 0;
    }
    port_net_get_status(&ns);
    if (a->when_side >= 0 ? a->when_ready : a->stall_pick ? (g.phase == PORT_VSO_PICK && g.stage >= 2) : ns.tick >= a->stall_tick) {
        printf("[vso] test hooks: this side stops for %d ms at tick %u%s\n", a->stall_ms, (unsigned)ns.tick,
               a->stall_live ? " (the program keeps running, no tick)" : "");
        if (a->stall_live) {
            a->stall_done = 1;
            a->stall_end_ns = port_clock_ns() + (uint64_t)a->stall_ms * 1000000ull;
            return 1;
        }
        a->stall_done = 2;
        port_sleep_until_ns(port_clock_ns() + (uint64_t)a->stall_ms * 1000000ull);
        printf("[vso] test hooks: this side goes on\n");
    }
    return 0;
}

/* ---- self test ---------------------------------------------------------------------------------------------------------------------- */

int port_selftest_vs_online(void)
{
    int failures = 0;
    PortVsSession s;
    PortVsRules r2;
    PortVsTeam t, t2;
    uint8_t rb[PORT_VSO_RULES_BYTES], tb[PORT_VSO_TEAM_BYTES], n1[32], n2[32], h1[32], h2[32];
    int cpu = 0;
    char err[200];

#define VCHECK(c, what)                                                                                                                \
    do {                                                                                                                               \
        int ok_ = (c);                                                                                                                 \
        printf("[selftest] %s %s\n", ok_ ? "PASS" : "FAIL", what);                                                                     \
        failures += !ok_;                                                                                                              \
    } while (0)

    port_vs_session_default(&s);
    s.rules.format = PORT_VS_BEST_OF;
    s.rules.count = 5;
    s.rules.levels = PORT_VS_LEVELS_CAP;
    s.rules.level = 40;
    s.rules.gods = 1;
    s.rules.cards = 2;
    s.rules.changes = PORT_VS_CHANGE_LOSER;
    s.rules.arena_count = 3;
    s.rules.arena[0] = 1;
    s.rules.arena[1] = 5;
    s.rules.arena[2] = 7;
    s.rules.time = 2;
    s.rules.stalemate_cap = 200;
    s.rules.turn_time = 45;
    port_vso_rules_pack(&s.rules, rb);
    VCHECK(port_vso_rules_unpack(rb, &r2) && memcmp(&r2, &s.rules, sizeof(r2)) == 0, "vs online: the rules survive the wire format");
    rb[0] = 9;
    VCHECK(!port_vso_rules_unpack(rb, &r2), "vs online: rules out of range are refused");
    VCHECK(port_vs_team_parse("3@40; 1@40+5+7, 8@35, 161@40", &t, err, (int)sizeof(err)), "vs online: a test team parses");
    port_vso_team_pack(&t, 1, tb);
    VCHECK(port_vso_team_unpack(tb, &t2, &cpu) && cpu == 1 && memcmp(&t, &t2, sizeof(t)) == 0, "vs online: a team survives the wire format");
    memset(n1, 0x11, sizeof(n1));
    memset(n2, 0x22, sizeof(n2));
    port_vso_commit(tb, sizeof(tb), n1, h1);
    port_vso_commit(tb, sizeof(tb), n2, h2);
    VCHECK(memcmp(h1, h2, 32) != 0, "vs online: the nonce changes the commitment");
    tb[3] ^= 1;
    port_vso_commit(tb, sizeof(tb), n1, h2);
    VCHECK(memcmp(h1, h2, 32) != 0, "vs online: a changed team does not match its commitment");
    {
        /* SHA-256 of the record and the nonce, as the plan says: the commitment is the hash of the bytes in order */
        uint8_t both[PORT_VSO_TEAM_BYTES + 32];

        tb[3] ^= 1;
        memcpy(both, tb, sizeof(tb));
        memcpy(both + sizeof(tb), n1, 32);
        port_sha256(both, sizeof(both), h2);
        VCHECK(memcmp(h1, h2, 32) == 0, "vs online: the commitment is SHA-256(team record || nonce)");
    }
    VCHECK(port_vso_seed(n1, n2) != port_vso_seed(n2, n1) && port_vso_seed(n1, n2) == port_vso_seed(n1, n2),
           "vs online: the seed depends on both nonces in order (host first)");
    {
        PortVsoChoice* c = (PortVsoChoice*)malloc(sizeof(PortVsoChoice) * 600);
        int nm, ng, nk, nc;
        int i, has_god = 0;
        PortVsRules r = s.rules;

        if (c != NULL) {
            r.gods = 0;
            r.fusions = 0;
            nm = port_vso_monster_choices(&r, c, 600);
            for (i = 0; i < nm; i++) {
                has_god |= port_vs_is_god(c[i].id) || port_vs_is_fusion(c[i].id);
            }
            r.gods = 1;
            r.fusions = 1;
            ng = port_vso_monster_choices(&r, c, 600);
            nk = port_vso_marshal_choices(c, 600);
            nc = port_vso_card_choices(c, 600);
            printf("[selftest] vs online: %d monsters (%d with the Gods and fusions), %d marshals, %d cards to pick from\n", nm, ng, nk, nc);
            VCHECK(nm > 100 && ng == nm + 15 && !has_god, "vs online: the monster list follows the Gods and fusion toggles (3 + 12)");
            VCHECK(nk >= 0x30 && nc > 30, "vs online: marshals and cards to pick from");
            free(c);
        }
    }
#undef VCHECK
    return failures;
}
