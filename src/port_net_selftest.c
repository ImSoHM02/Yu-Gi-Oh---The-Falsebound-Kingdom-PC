/*
 * Self test of the network layer (--selftest, called from port_selftest.c): two sessions in one process, both on 127.0.0.1 with a
 * port the system picks (no firewall prompt, nothing reachable from outside). The handshake, a wrong join code, a build mismatch, a
 * replayed and an edited message, the lockstep exchange (with and without simulated latency and loss), the hash check and a desync.
 * The two-program test of the game itself is tools/checks/net_loopback_test.py (docs/netcore.md).
 */
#include "port_net_internal.h"

#include <stdio.h>
#include <string.h>

#include "port_time.h"

static int failures;

static void check(int ok, const char* what)
{
    printf("[selftest] %s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) {
        failures++;
    }
}

static NetSession g_a; /* host */
static NetSession g_b; /* guest */

static void poll_both(void)
{
    net_session_poll(&g_a);
    net_session_poll(&g_b);
}

/* Polls both until `cond` holds or `ms` passed. */
static int run_until(int (*cond)(void), int ms)
{
    uint64_t until = port_clock_ns() + (uint64_t)ms * 1000000ull;

    while (port_clock_ns() < until) {
        poll_both();
        if (cond()) {
            return 1;
        }
        port_sleep_until_ns(port_clock_ns() + 500000ull);
    }
    return cond();
}

static int both_ready(void)
{
    return g_a.state == PORT_NET_READY && g_b.state == PORT_NET_READY;
}

static int guest_ended(void)
{
    return g_b.state == PORT_NET_ENDED;
}

static int guest_ended_host_listening(void)
{
    return g_b.state == PORT_NET_ENDED && g_a.state == PORT_NET_LISTENING;
}

static int guest_in_lockstep(void)
{
    return g_b.state == PORT_NET_LOCKSTEP;
}

static int ten_checks(void)
{
    return g_a.hash_checks >= 10 && g_b.hash_checks >= 10;
}

static void close_both(void)
{
    net_session_cancel(&g_a);
    net_session_cancel(&g_b);
    net_session_free(&g_a);
    net_session_free(&g_b);
}

/* Host and guest on 127.0.0.1; returns 1 when both started (the handshake goes on in the polls). */
static int pair(const char* host_code, const char* guest_code, const char* host_build, const char* guest_build, int lat, int loss)
{
    PortNetConfig ca, cb;
    char err[200];
    char addr[64];
    ENetAddress bound;

    port_net_config_defaults(&ca);
    ca.name = "Alice";
    ca.code = host_code;
    ca.build_id = host_build;
    ca.bind_address = "127.0.0.1";
    ca.timeout_ms = 10000;
    ca.sim_latency_ms = lat;
    ca.sim_jitter_ms = lat / 2;
    ca.sim_loss_pct = loss;
    cb = ca;
    cb.name = "Bob";
    cb.code = guest_code;
    cb.build_id = guest_build;
    cb.bind_address = NULL;
    net_session_init(&g_a);
    net_session_init(&g_b);
    if (net_session_host(&g_a, 0, &ca, err, (int)sizeof(err)) != 0) {
        printf("[selftest] net: host: %s\n", err);
        return 0;
    }
    if (enet_socket_get_address(g_a.host->socket, &bound) != 0) {
        return 0;
    }
    snprintf(addr, sizeof(addr), "127.0.0.1:%u", (unsigned)bound.port);
    if (net_session_join(&g_b, addr, &cb, err, (int)sizeof(err)) != 0) {
        printf("[selftest] net: join: %s\n", err);
        return 0;
    }
    return 1;
}

static uint64_t g_hash_a, g_hash_b;
static uint64_t hash_a(void) { return g_hash_a; }
static uint64_t hash_b(void) { return g_hash_b; }

static PortNetPad pad_for(int side, uint32_t t)
{
    PortNetPad p;

    memset(&p, 0, sizeof(p));
    p.button = (uint16_t)((t * 7u + (uint32_t)side * 0x100u) & 0x1F7Fu);
    p.stick_x = (int8_t)((int)(t % 200u) - 100);
    p.stick_y = (int8_t)(side ? -50 : 50);
    p.trig_r = (uint8_t)t;
    p.clamp = (uint8_t)(side ? 0 : 1);
    return p;
}

/* Runs `ticks` lockstep ticks on both sessions, interleaved the way two programs would (each runs a tick as soon as it may). The
 * desync test makes the guest's hash differ from tick `bad` on. Returns the number of ticks both ran with the same pads. */
static int run_lockstep(uint32_t ticks, uint32_t bad, int* pads_ok, uint64_t* waited_ms)
{
    uint64_t t0 = port_clock_ns();
    uint64_t limit = t0 + 20000000000ull;
    uint64_t last_run = t0;
    int same = 0;
    PortNetPad got_a[2], got_b[2];

    *pads_ok = 1;
    while ((g_a.ls_active || g_b.ls_active) && (g_a.tick < ticks || g_b.tick < ticks) && port_clock_ns() < limit) {
        int ran = 0;

        poll_both();
        if (g_a.ls_active && g_a.tick < ticks && net_ls_ready(&g_a)) {
            PortNetPad mine = pad_for(0, g_a.tick + (uint32_t)g_a.delay);
            uint32_t t = g_a.tick;

            net_ls_exchange(&g_a, &mine, got_a);
            if (t >= (uint32_t)g_a.delay) {
                PortNetPad e0 = pad_for(0, t), e1 = pad_for(1, t);

                if (memcmp(&got_a[0], &e0, sizeof(e0)) != 0 || memcmp(&got_a[1], &e1, sizeof(e1)) != 0) {
                    *pads_ok = 0;
                }
            }
            g_hash_a = 0x1234ull * (t + 1);
            net_ls_tick_end(&g_a);
            ran = 1;
        }
        if (g_b.ls_active && g_b.tick < ticks && net_ls_ready(&g_b)) {
            PortNetPad mine = pad_for(1, g_b.tick + (uint32_t)g_b.delay);
            uint32_t t = g_b.tick;

            net_ls_exchange(&g_b, &mine, got_b);
            if (t >= (uint32_t)g_b.delay) {
                PortNetPad e0 = pad_for(0, t), e1 = pad_for(1, t);

                if (memcmp(&got_b[0], &e0, sizeof(e0)) != 0 || memcmp(&got_b[1], &e1, sizeof(e1)) != 0) {
                    *pads_ok = 0;
                } else {
                    same++;
                }
            }
            g_hash_b = 0x1234ull * (t + 1) + (t >= bad ? 1u : 0u);
            net_ls_tick_end(&g_b);
            ran = 1;
        }
        if (ran) {
            last_run = port_clock_ns();
        } else if (g_a.hold_on && port_clock_ns() - last_run > 500000000ull) {
            break; /* the hold test: the host stays at its held tick, the guest cannot pass it by more than the delay */
        } else {
            port_sleep_until_ns(port_clock_ns() + 300000ull);
        }
    }
    *waited_ms = (port_clock_ns() - t0) / 1000000ull;
    return same;
}

/* session messages (lane OV4): what each side's on_session got */
static uint8_t* g_sess_got[2];
static size_t g_sess_len[2];
static int g_sess_count[2];

static void on_sess(const uint8_t* data, size_t len, void* user)
{
    int side = user == (void*)&g_a ? 0 : 1;

    free(g_sess_got[side]);
    g_sess_got[side] = (uint8_t*)malloc(len);
    if (g_sess_got[side] != NULL) {
        memcpy(g_sess_got[side], data, len);
    }
    g_sess_len[side] = len;
    g_sess_count[side]++;
}

static int both_got_session(void)
{
    return g_sess_count[0] >= 1 && g_sess_count[1] >= 2;
}

static int guest_got_session(void)
{
    return g_sess_count[1] >= 1;
}

/* Session messages: pieces put together, order kept, both directions. */
static void test_session_messages(void)
{
    static uint8_t big[5000];
    uint8_t tiny[3] = { 1, 2, 3 };
    uint8_t one[1] = { 0x42 };
    size_t i;
    int got_big;

    for (i = 0; i < sizeof(big); i++) {
        big[i] = (uint8_t)(i * 31u + 7u);
    }
    g_a.cb.on_session = on_sess;
    g_a.cb.user = &g_a;
    g_b.cb.on_session = on_sess;
    g_b.cb.user = &g_b;
    g_sess_count[0] = g_sess_count[1] = 0;
    check(net_session_send(&g_a, big, sizeof(big)) == 0, "net: a 5000-byte session message is sent in pieces");
    run_until(guest_got_session, 3000);
    got_big = g_sess_count[1] == 1 && g_sess_len[1] == sizeof(big) && g_sess_got[1] != NULL && memcmp(g_sess_got[1], big, sizeof(big)) == 0;
    check(got_big, "net: the 5000-byte session message arrives whole and unchanged");
    g_sess_count[1] = 0;
    check(net_session_send(&g_a, big, 10) == 0 && net_session_send(&g_a, one, sizeof(one)) == 0 &&
              net_session_send(&g_b, tiny, sizeof(tiny)) == 0,
          "net: more session messages are sent both ways");
    run_until(both_got_session, 3000);
    check(g_sess_count[1] == 2 && g_sess_len[1] == 1 && g_sess_got[1] != NULL && g_sess_got[1][0] == 0x42,
          "net: the guest gets both, in order");
    check(g_sess_count[0] == 1 && g_sess_len[0] == 3 && g_sess_got[0] != NULL && memcmp(g_sess_got[0], tiny, 3) == 0,
          "net: the host gets the guest's session message");
    free(g_sess_got[0]);
    free(g_sess_got[1]);
    g_sess_got[0] = g_sess_got[1] = NULL;
    g_a.cb.on_session = NULL;
    g_b.cb.on_session = NULL;
}

static void test_basics(void)
{
    char c1[PORT_NET_CODE_LEN + 1], c2[PORT_NET_CODE_LEN + 1];
    const char* alphabet = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    int ok = 1;
    int i;
    PortNetPad p, q;
    uint8_t buf[NET_PAD_BYTES];

    check(port_net_delay_for(0.0, 0.0) == 1, "net: delay 1 tick for no latency");
    check(port_net_delay_for(0.2, 0.05) == 2, "net: delay 2 ticks on loopback (0.2 ms)");
    check(port_net_delay_for(100.0, 10.0) == 3, "net: delay 3 ticks for 100 ms round trip, 10 ms jitter");
    check(port_net_delay_for(500.0, 100.0) == PORT_NET_MAX_DELAY, "net: the delay is capped at 8 ticks");
    port_net_new_code(c1);
    port_net_new_code(c2);
    for (i = 0; i < PORT_NET_CODE_LEN; i++) {
        ok &= strchr(alphabet, c1[i]) != NULL;
    }
    check(ok && strlen(c1) == PORT_NET_CODE_LEN && strcmp(c1, c2) != 0, "net: join codes are 8 letters of the alphabet and differ");
    p = pad_for(1, 77);
    p.err = -1;
    p.sub_y = -128;
    p.analog_b = 200;
    net_pad_pack(buf, &p);
    net_pad_unpack(&q, buf);
    check(memcmp(&p, &q, sizeof(p)) == 0, "net: a pad survives packing");
}

static void test_session(void)
{
    int pads_ok;
    uint64_t ms;
    int same;

    /* handshake and lockstep */
    if (!pair("ABCD-EFGH", "abcdefgh", "build-1", "build-1", 0, 0)) {
        check(0, "net: two sessions on 127.0.0.1 start");
        close_both();
        return;
    }
    check(run_until(both_ready, 8000), "net: handshake with the join code (typed differently), both ready");
    check(strcmp(g_a.peer_name, "Bob") == 0 && strcmp(g_b.peer_name, "Alice") == 0, "net: the names are exchanged");
    check(g_a.delay == g_b.delay && g_a.delay >= 1 && g_a.delay <= 2, "net: both use the same input delay (1-2 ticks on loopback)");
    test_session_messages();
    g_a.hash_fn = hash_a;
    g_b.hash_fn = hash_b;
    check(net_session_start(&g_a) == 0 && run_until(guest_in_lockstep, 3000), "net: the host starts the lockstep, the guest follows");
    same = run_lockstep(300, 0xFFFFFFFFu, &pads_ok, &ms);
    check(pads_ok && same == 300 - g_b.delay, "net: 300 ticks, both run every tick with both players' pads of that tick");
    run_until(ten_checks, 2000);
    check(g_a.hash_checks == 10 && g_b.hash_checks == 10 && g_a.state == PORT_NET_LOCKSTEP, "net: 10 hash checks equal on both sides");
    printf("[selftest] net: 300 lockstep ticks in %llu ms on loopback\n", (unsigned long long)ms);
    {
        /* the round-start hold: the host stops before tick 320 while the guest runs on as far as the host's pads let it */
        uint32_t guest_at;
        int held_ok;

        g_a.hold_on = 1;
        g_a.hold_tick = 320;
        run_lockstep(340, 0xFFFFFFFFu, &pads_ok, &ms);
        guest_at = g_b.tick;
        held_ok = g_a.tick == 320 && g_b.tick <= 320u + (uint32_t)g_a.delay && !net_ls_ready(&g_a);
        g_a.hold_on = 0;
        run_lockstep(340, 0xFFFFFFFFu, &pads_ok, &ms);
        check(held_ok && pads_ok && g_a.tick == 340 && g_b.tick == 340,
              "net: a held tick stops the host there (the guest at most the delay further); the release lets both go on");
        printf("[selftest] net: held at tick 320: the guest stopped at %u\n", (unsigned)guest_at);
    }
    {
        /* a replayed sealed message: the first copy is taken, the second ends the session */
        uint8_t m[13] = { NET_M_PING };
        uint8_t frame[NET_FRAME_MAX];
        size_t n;
        int first_ok;

        g_b.ctr_rx = g_a.ctr_tx; /* as if every frame in flight had arrived */
        n = net_seal(&g_a, m, sizeof(m), frame);
        net_on_frame(&g_b, frame, n);
        first_ok = g_b.state == PORT_NET_LOCKSTEP;
        net_on_frame(&g_b, frame, n);
        check(first_ok && g_b.state == PORT_NET_ENDED && g_b.end == PORT_NET_END_PROTOCOL && strstr(g_b.error, "replayed") != NULL,
              "net: a replayed message ends the session");
    }
    close_both();

    /* a message changed on the way */
    if (pair("QWERTYUP", "QWERTYUP", "b", "b", 0, 0) && run_until(both_ready, 8000)) {
        uint8_t m[13] = { NET_M_PING };
        uint8_t frame[NET_FRAME_MAX];
        size_t n;

        g_b.ctr_rx = g_a.ctr_tx;
        n = net_seal(&g_a, m, sizeof(m), frame);
        frame[n - 1] ^= 1;
        net_on_frame(&g_b, frame, n);
        check(g_b.state == PORT_NET_ENDED && g_b.end == PORT_NET_END_PROTOCOL && strstr(g_b.error, "authentication") != NULL,
              "net: a message changed on the way fails its authentication");
    } else {
        check(0, "net: second pair ready");
    }
    close_both();

    /* a wrong join code: the guest is refused, the host waits for the next one */
    if (pair("ABCDEFGH", "ABCDEFGJ", "b", "b", 0, 0)) {
        check(run_until(guest_ended_host_listening, 8000) && g_b.end == PORT_NET_END_REFUSED && strstr(g_b.error, "wrong join code") != NULL,
              "net: a wrong join code is refused and the host goes on listening");
    } else {
        check(0, "net: third pair starts");
    }
    close_both();

    /* a different build */
    if (pair("ABCDEFGH", "ABCDEFGH", "v1.0", "v1.1", 0, 0)) {
        check(run_until(guest_ended, 8000) && g_b.end == PORT_NET_END_REFUSED && strstr(g_b.error, "different builds") != NULL,
              "net: a different build is refused in the handshake");
    } else {
        check(0, "net: fourth pair starts");
    }
    close_both();

    /* latency, jitter and loss on both sides; then a desync */
    if (pair("ABCDEFGH", "ABCDEFGH", "b", "b", 40, 10) && run_until(both_ready, 15000)) {
        g_a.hash_fn = hash_a;
        g_b.hash_fn = hash_b;
        check(g_a.delay >= 2 && g_a.delay == g_b.delay, "net: with 40-60 ms latency per direction the delay grows (>= 2 ticks)");
        printf("[selftest] net: simulated 40 ms + 0-20 ms jitter + 10%% loss per direction: input delay %d ticks\n", g_a.delay);
        if (net_session_start(&g_a) == 0 && run_until(guest_in_lockstep, 5000)) {
            same = run_lockstep(150, 119, &pads_ok, &ms);
            check(pads_ok && same >= 119 - g_b.delay, "net: under latency and loss both still run every tick with the same pads");
            check(g_a.end == PORT_NET_END_DESYNC && g_b.end == PORT_NET_END_DESYNC && g_a.desync_tick == 119 && g_b.desync_tick == 119,
                  "net: a different hash at tick 119 ends both sides with a desync at that tick");
            printf("[selftest] net: %d ticks under latency and loss in %llu ms (hash checks %u)\n", same, (unsigned long long)ms,
                   (unsigned)g_a.hash_checks);
        } else {
            check(0, "net: lockstep starts under latency");
        }
    } else {
        check(0, "net: pair under latency and loss ready");
    }
    close_both();
}

int port_net_selftest(void)
{
    failures = 0;
    test_basics();
    test_session();
    return failures;
}
