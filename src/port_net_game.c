/*
 * The game side of the network layer (port_net_game.h, docs/netcore.md).
 *
 * Test hooks (developer options; the real hosting and joining come with the Versus tab, lane OV4):
 *   --net-host <port>        host on 127.0.0.1:<port> (--net-bind <address> for another interface), wait for the guest
 *   --net-join <addr:port>   join a host
 *   --net-code <code>        the join code (the host makes a new one without it and prints it)
 *   --net-name <name>        this player's name (default Host / Guest)
 *   --net-delay <n>          the input delay in ticks (1-8; default: from the measured round-trip time)
 *   --net-timeout <ms>       no answer for this long = disconnected (default 10000)
 *   --net-stall-timeout <ms> a lockstep wait this long is reported as "not responding" (default 30000)
 *   --net-sim lat=<ms>,jitter=<ms>,loss=<percent>   test only: latency, jitter and loss on what this side receives (PORT_NET_SIM)
 *   --net-log <file>         one line per tick: tick, frame, scene, HSD_Rand's state, the default hash, both pads
 *   --net-report <file>      where the desync report goes (default net_desync_report.txt in the working folder)
 *   --net-test-desync <t>    test only: one extra HSD_Rand draw before lockstep tick t on this side (the check must catch it)
 * With --net-host or --net-join the run connects before its first tick and runs in lockstep from tick 0 (both processes then share
 * their whole history, docs/multiplayer-plan.md "Round start"); a desync or a lost connection ends the run (status 4 or 5).
 */
#include "port_net_game.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL_video.h>
#include <aurora/aurora.h>
#include <dolphin/pad.h>
#include <game/battle_types.h>
#include <game/game.h>

#include "port_loop.h"
#include "port_net.h"
#include "port_time.h"
#include "port_vi.h"
#include "port_vs_replay.h"
#include "port_vs_view.h"

extern u32* HSD_RandSeedPtr;   /* sysdolphin/baselib/random.c */
extern BattleState g_battle;   /* battle.c */

static struct {
    int host;          /* --net-host given */
    int join;          /* --net-join given */
    unsigned short port;
    const char* join_to;
    const char* code;
    const char* name;
    const char* bind;
    const char* build;
    const char* log_path;
    const char* report_path;
    int delay;
    int timeout_ms;
    int stall_timeout_ms;
    int sim_lat, sim_jit, sim_loss, sim_set;
    long desync_tick; /* -1 = none */

    FILE* log;
    int quit;
    int exit_code;
    int title_set;
    char title[256];
    int was_waiting;
} g_ng = { 0, 0, 0, NULL, NULL, NULL, "127.0.0.1", "unknown", NULL, NULL, 0, 0, 0, 0, 0, 0, 0, -1 };

void port_net_game_set_build(const char* build_id)
{
    g_ng.build = build_id;
}

static int parse_int(const char* opt, const char* v, int lo, int hi, int* out)
{
    char* end;
    long n = strtol(v, &end, 10);

    if (*v == '\0' || *end != '\0' || n < lo || n > hi) {
        fprintf(stderr, "%s: expected a number from %d to %d, got '%s'\n", opt, lo, hi, v);
        return -1;
    }
    *out = (int)n;
    return 1;
}

static int parse_sim(const char* v)
{
    const char* p;

    g_ng.sim_set = 1;
    p = strstr(v, "lat=");
    g_ng.sim_lat = p != NULL ? atoi(p + 4) : 0;
    p = strstr(v, "jitter=");
    g_ng.sim_jit = p != NULL ? atoi(p + 7) : 0;
    p = strstr(v, "loss=");
    g_ng.sim_loss = p != NULL ? atoi(p + 5) : 0;
    if (g_ng.sim_lat < 0 || g_ng.sim_jit < 0 || g_ng.sim_loss < 0 || g_ng.sim_loss > 90) {
        fprintf(stderr, "--net-sim: expected lat=<ms>,jitter=<ms>,loss=<0-90>, got '%s'\n", v);
        return -1;
    }
    return 1;
}

int port_net_game_parse_arg(int argc, char** argv, int* i)
{
    const char* a = argv[*i];
    const char* v = *i + 1 < argc ? argv[*i + 1] : NULL;
    int n;

    if (strncmp(a, "--net-", 6) != 0) {
        return 0;
    }
    if (v == NULL) {
        fprintf(stderr, "%s needs a value\n", a);
        return -1;
    }
    (*i)++;
    if (strcmp(a, "--net-host") == 0) {
        if (parse_int(a, v, 1, 65535, &n) < 0) return -1;
        g_ng.host = 1;
        g_ng.port = (unsigned short)n;
    } else if (strcmp(a, "--net-join") == 0) {
        g_ng.join = 1;
        g_ng.join_to = v;
    } else if (strcmp(a, "--net-code") == 0) {
        g_ng.code = v;
    } else if (strcmp(a, "--net-name") == 0) {
        g_ng.name = v;
    } else if (strcmp(a, "--net-bind") == 0) {
        g_ng.bind = v;
    } else if (strcmp(a, "--net-delay") == 0) {
        if (parse_int(a, v, 1, PORT_NET_MAX_DELAY, &g_ng.delay) < 0) return -1;
    } else if (strcmp(a, "--net-timeout") == 0) {
        if (parse_int(a, v, 100, 600000, &g_ng.timeout_ms) < 0) return -1;
    } else if (strcmp(a, "--net-stall-timeout") == 0) {
        if (parse_int(a, v, 100, 3600000, &g_ng.stall_timeout_ms) < 0) return -1;
    } else if (strcmp(a, "--net-sim") == 0) {
        if (parse_sim(v) < 0) return -1;
    } else if (strcmp(a, "--net-log") == 0) {
        g_ng.log_path = v;
    } else if (strcmp(a, "--net-report") == 0) {
        g_ng.report_path = v;
    } else if (strcmp(a, "--net-test-desync") == 0) {
        if (parse_int(a, v, 0, 100000000, &n) < 0) return -1;
        g_ng.desync_tick = n;
    } else {
        fprintf(stderr, "unknown option %s\n", a);
        return -1;
    }
    return 1;
}

int port_net_game_cli_active(void)
{
    return g_ng.host || g_ng.join;
}

/* ---- the default state hash -------------------------------------------------------------------------------------------------- */

static uint64_t fnv(uint64_t h, const void* p, size_t n)
{
    const uint8_t* b = (const uint8_t*)p;
    size_t i;

    for (i = 0; i < n; i++) {
        h ^= b[i];
        h *= 0x100000001B3ull;
    }
    return h;
}

/* Until OV1's port_state_hash.c plugs in: HSD_Rand's state, the scene and the plain fields of the battle's turn state (the turn
 * queue, the acting and target masks, the phase and its timers, the winner, the intro frame). Pointer-free, the same on both PCs
 * whenever the games are in step. */
static uint64_t default_hash(void)
{
    uint64_t h = 0xCBF29CE484222325ull;
    u32 rnd = *HSD_RandSeedPtr;
    s8 scene = g_sys.cur_scene;

    h = fnv(h, &rnd, sizeof(rnd));
    h = fnv(h, &scene, sizeof(scene));
    h = fnv(h, g_battle.order, sizeof(g_battle.order));
    h = fnv(h, &g_battle.acting, (size_t)((const u8*)&g_battle.phase_mode - (const u8*)&g_battle.acting));
    h = fnv(h, &g_battle.order_head, (size_t)((const u8*)&g_battle.hud_hold - (const u8*)&g_battle.order_head));
    h = fnv(h, &g_battle.winner, 1);
    h = fnv(h, &g_battle.intro_frame, 1);
    return h;
}

/* ---- the session's default rules for the test hooks -------------------------------------------------------------------------- */

static void on_ended(PortNetEnd end, const char* text, void* user)
{
    (void)user;
    if (end == PORT_NET_END_DESYNC) {
        const char* path = g_ng.report_path != NULL ? g_ng.report_path : "net_desync_report.txt";

        printf("[net] %s\n", text);
        if (port_net_write_report(path) == 0) {
            printf("[net] the last %d ticks of input and the hashes are in %s\n", PORT_NET_HISTORY_TICKS, path);
        }
        g_ng.exit_code = 4;
    } else if (end == PORT_NET_END_CANCELLED) {
        return;
    } else if (end == PORT_NET_END_PEER_LEFT) {
        printf("[net] %s\n", text); /* the other program ended normally (its frame limit, its window closed): so does this one */
    } else {
        printf("[net] %s\n", text);
        g_ng.exit_code = 5;
    }
    g_ng.quit = 1;
}

static int pump(void)
{
    return port_loop_pump_events();
}

int port_net_game_cli_connect(void)
{
    PortNetConfig cfg;
    PortNetCallbacks cb;
    char err[200];
    int r;

    if (!port_net_game_cli_active()) {
        return 0;
    }
    if (g_ng.host && g_ng.join) {
        fprintf(stderr, "--net-host and --net-join cannot both be given\n");
        return 2;
    }
    port_net_config_defaults(&cfg);
    cfg.name = g_ng.name;
    cfg.code = g_ng.code;
    cfg.build_id = g_ng.build;
    cfg.bind_address = g_ng.bind;
    cfg.delay = g_ng.delay;
    if (g_ng.timeout_ms > 0) cfg.timeout_ms = g_ng.timeout_ms;
    if (g_ng.stall_timeout_ms > 0) cfg.stall_timeout_ms = g_ng.stall_timeout_ms;
    if (g_ng.sim_set) {
        cfg.sim_latency_ms = g_ng.sim_lat;
        cfg.sim_jitter_ms = g_ng.sim_jit;
        cfg.sim_loss_pct = g_ng.sim_loss;
    }
    if (cfg.sim_latency_ms != 0 || cfg.sim_jitter_ms != 0 || cfg.sim_loss_pct != 0) {
        printf("[net] simulated on what this side receives: latency %d ms, jitter 0-%d ms, loss %d%%\n", cfg.sim_latency_ms,
               cfg.sim_jitter_ms, cfg.sim_loss_pct);
    }
    memset(&cb, 0, sizeof(cb));
    cb.on_ended = on_ended;
    port_net_set_callbacks(&cb);
    port_net_set_hash_fn(default_hash);
    r = g_ng.host ? port_net_host(g_ng.port, &cfg, err, (int)sizeof(err)) : port_net_join(g_ng.join_to, &cfg, err, (int)sizeof(err));
    if (r != 0) {
        fprintf(stderr, "[net] %s\n", err);
        return 5;
    }
    if (g_ng.log_path != NULL) {
        g_ng.log = fopen(g_ng.log_path, "w");
        if (g_ng.log == NULL) {
            fprintf(stderr, "[net] cannot write %s\n", g_ng.log_path);
        }
    }
    {
        uint64_t t0 = port_clock_ns();

        /* the host waits for its guest as long as it takes (the window stays responsive; closing it gives up) */
        if (!port_net_wait_for(PORT_NET_READY, 0, pump)) {
            PortNetStatus st;

            port_net_get_status(&st);
            fprintf(stderr, "[net] no session: %s\n", st.error[0] != '\0' ? st.error : "given up");
            port_net_cancel();
            return 5;
        }
        if (g_ng.host) {
            if (port_net_lockstep_start() != 0) {
                fprintf(stderr, "[net] the lockstep could not be started\n");
                return 5;
            }
        } else if (!port_net_wait_for(PORT_NET_LOCKSTEP, 30000, pump)) {
            fprintf(stderr, "[net] the host did not start the game\n");
            port_net_cancel();
            return 5;
        }
        printf("[net] connected and in lockstep after %.0f ms\n", (double)(port_clock_ns() - t0) * 1e-6);
    }
    g_ng.quit = 0;
    return 0;
}

static PADStatus g_last[2]; /* the pads of the last lockstep read (the per-tick log) */

/* ---- the pad ----------------------------------------------------------------------------------------------------------------- */

static void to_net(const PADStatus* st, int clamp, PortNetPad* p)
{
    memset(p, 0, sizeof(*p));
    if (st->err != PAD_ERR_NONE) {
        p->err = PAD_ERR_NO_CONTROLLER;
        return;
    }
    p->button = st->button;
    p->stick_x = st->stickX;
    p->stick_y = st->stickY;
    p->sub_x = st->substickX;
    p->sub_y = st->substickY;
    p->trig_l = st->triggerLeft;
    p->trig_r = st->triggerRight;
    p->analog_a = st->analogA;
    p->analog_b = st->analogB;
    p->clamp = (uint8_t)clamp;
}

static void from_net(const PortNetPad* p, PADStatus* st)
{
    memset(st, 0, sizeof(*st));
    st->err = p->err;
    if (p->err != PAD_ERR_NONE) {
        return;
    }
    st->button = p->button;
    st->stickX = p->stick_x;
    st->stickY = p->stick_y;
    st->substickX = p->sub_x;
    st->substickY = p->sub_y;
    st->triggerLeft = p->trig_l;
    st->triggerRight = p->trig_r;
    st->analogA = p->analog_a;
    st->analogB = p->analog_b;
}

unsigned port_net_game_pad_read(struct PADStatus* status, unsigned ret, int* clamp_bits)
{
    PortNetPad local;
    PortNetPad both[2];
    int i;

    port_vs_view_pad_local(&status[0]); /* OV6: the guest's left and right while it sees the arena turned (before it is sent) */
    if (!port_net_lockstep_active()) {
        /* OV5: a replay's playback puts the logged pads in here, as the lockstep does; a recording after the lockstep notes the
         * local ones (port_vs_replay.h) */
        to_net(&status[0], *clamp_bits, &both[0]);
        to_net(&status[1], 0, &both[1]);
        if (!port_vs_replay_pads(both)) {
            return ret;
        }
    } else {
        to_net(&status[0], *clamp_bits, &local);
        port_net_lockstep_exchange(&local, both);
        port_vs_replay_note_lockstep_pads(both);
    }
    ret = 0;
    for (i = 0; i < 2; i++) {
        from_net(&both[i], &status[i]);
        if (both[i].err == PAD_ERR_NONE) {
            ret |= PAD_CHAN0_BIT >> i;
        }
    }
    g_last[0] = status[0];
    g_last[1] = status[1];
    for (i = 2; i < 4; i++) {
        memset(&status[i], 0, sizeof(status[i]));
        status[i].err = PAD_ERR_NO_CONTROLLER;
    }
    /* the stick clamp of port 0 follows the host's read; port 1 takes the device clamp on both PCs */
    *clamp_bits = both[0].err == PAD_ERR_NONE ? both[0].clamp : 0;
    return ret;
}

/* ---- the loop ---------------------------------------------------------------------------------------------------------------- */

static void set_title(const char* text)
{
    SDL_Window* w = aurora_get_window();

    if (w == NULL) {
        return;
    }
    if (text != NULL) {
        if (!g_ng.title_set) {
            const char* t = SDL_GetWindowTitle(w);

            snprintf(g_ng.title, sizeof(g_ng.title), "%s", t != NULL ? t : "");
            g_ng.title_set = 1;
        }
        {
            char buf[320];

            snprintf(buf, sizeof(buf), "%s - %s", g_ng.title, text);
            SDL_SetWindowTitle(w, buf);
        }
    } else if (g_ng.title_set) {
        SDL_SetWindowTitle(w, g_ng.title);
        g_ng.title_set = 0;
    }
}

int port_net_game_stall(void)
{
    port_net_poll();
    if (!port_net_lockstep_active()) {
        if (g_ng.was_waiting) {
            g_ng.was_waiting = 0;
            set_title(NULL);
        }
        return 0;
    }
    if (port_net_lockstep_ready()) {
        if (g_ng.was_waiting) {
            g_ng.was_waiting = 0;
            port_net_lockstep_note_resume();
            set_title(NULL);
            /* The pace restarts from here. Without this the virtual retrace clock would catch up on the time lost (it delivers missed
             * retraces back to back for up to 4 periods), so the PC that is ahead stays ahead and waits again on every tick (measured
             * on a 230 ms line: the host waited 105 times, 3.4 s in 40 s). With it the leading PC falls back to the other's pace once.
             * Host time only: the game still sees two retraces per tick. */
            port_vi_resync();
        }
        return 0;
    }
    port_net_lockstep_note_wait();
    g_ng.was_waiting = 1;
    {
        PortNetStatus st;

        port_net_get_status(&st);
        if (st.waiting[0] != '\0' && !g_ng.title_set) {
            set_title(st.waiting); /* the picture stays as it is; the title says why (the Versus tab will draw it over the game) */
        }
    }
    port_sleep_until_ns(port_clock_ns() + 1000000ull);
    return 1;
}

void port_net_game_tick_begin(int game_frame)
{
    PortNetStatus st;

    (void)game_frame;
    if (g_ng.desync_tick < 0 || !port_net_lockstep_active()) {
        return;
    }
    port_net_get_status(&st);
    if ((long)st.tick == g_ng.desync_tick) {
        /* test only: one random draw the other PC does not make */
        *HSD_RandSeedPtr = *HSD_RandSeedPtr * 214013u + 2531011u;
        printf("[net] test: one extra HSD_Rand draw before tick %ld on this side\n", g_ng.desync_tick);
        g_ng.desync_tick = -1;
    }
}

static void log_pad(FILE* f, const PADStatus* st)
{
    fprintf(f, " %04X %d %d %d %d %u %u %d", (unsigned)st->button, st->stickX, st->stickY, st->substickX, st->substickY,
            (unsigned)st->triggerLeft, (unsigned)st->triggerRight, st->err);
}

void port_net_game_tick_end(int game_frame)
{
    if (!port_net_lockstep_active()) {
        return;
    }
    if (g_ng.log != NULL) {
        PortNetStatus st;

        port_net_get_status(&st);
        fprintf(g_ng.log, "%u %d %d %08X %016llX", (unsigned)st.tick, game_frame, g_sys.cur_scene, (unsigned)*HSD_RandSeedPtr,
                (unsigned long long)default_hash());
        log_pad(g_ng.log, &g_last[0]); /* the pads the tick ran with */
        log_pad(g_ng.log, &g_last[1]);
        fputc('\n', g_ng.log);
    }
    port_net_lockstep_tick_end();
}

int port_net_game_quit_requested(void)
{
    return g_ng.quit;
}

int port_net_game_exit_code(void)
{
    return g_ng.exit_code;
}

void port_net_game_shutdown(void)
{
    PortNetStatus st;

    if (port_net_state() == PORT_NET_IDLE) {
        return;
    }
    port_net_get_status(&st);
    printf("[net] lockstep: %u ticks, %u hash checks equal, %u waits (%llu ms in all), delay %d, round-trip %.2f ms (jitter %.2f)\n",
           (unsigned)st.tick, (unsigned)st.hash_checks, (unsigned)st.stalls, (unsigned long long)st.stalled_ms_total, st.delay, st.rtt_ms,
           st.jitter_ms);
    port_net_cancel();
    port_net_get_status(&st);
    printf("[net] traffic: sent %llu bytes in %u datagrams, received %llu bytes in %u datagrams\n", (unsigned long long)st.bytes_sent,
           (unsigned)st.packets_sent, (unsigned long long)st.bytes_received, (unsigned)st.packets_received);
    set_title(NULL);
    if (g_ng.log != NULL) {
        fclose(g_ng.log);
        g_ng.log = NULL;
    }
}
