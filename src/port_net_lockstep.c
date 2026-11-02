/*
 * The input lockstep of online versus (docs/netcore.md, docs/multiplayer-plan.md section 2). Both PCs run tick N with the host's and
 * the guest's pad of tick N. Each PC sends its own pad for tick N + D while it runs tick N; the first D ticks run with neutral pads on
 * both. A tick runs only when the other player's pad for it is here (port_net_lockstep_ready); otherwise the loop waits.
 * Every PORT_NET_HASH_INTERVAL ticks both send the state hash of the tick's end and compare: a difference ends the session
 * ("The games went out of step at tick N"). The last PORT_NET_HISTORY_TICKS ticks of both pads and the hashes are kept for a report.
 *
 * Messages (sealed, port_net.c):  INPUT  tick (4), pad (12)      HASH  tick (4), hash (8)
 * INPUT ticks arrive in order (ENet's reliable channel), from D on; anything else ends the session as a protocol error.
 */
#include "port_net_internal.h"

#include <stdio.h>
#include <string.h>

#define NO_TICK 0xFFFFFFFFu
#define HIST_HASHES (PORT_NET_HISTORY_TICKS / PORT_NET_HASH_INTERVAL + 2)

void net_pad_pack(uint8_t* p, const PortNetPad* pad)
{
    p[0] = (uint8_t)pad->button;
    p[1] = (uint8_t)(pad->button >> 8);
    p[2] = (uint8_t)pad->stick_x;
    p[3] = (uint8_t)pad->stick_y;
    p[4] = (uint8_t)pad->sub_x;
    p[5] = (uint8_t)pad->sub_y;
    p[6] = pad->trig_l;
    p[7] = pad->trig_r;
    p[8] = pad->analog_a;
    p[9] = pad->analog_b;
    p[10] = (uint8_t)pad->err;
    p[11] = pad->clamp;
}

void net_pad_unpack(PortNetPad* pad, const uint8_t* p)
{
    pad->button = (uint16_t)(p[0] | (p[1] << 8));
    pad->stick_x = (int8_t)p[2];
    pad->stick_y = (int8_t)p[3];
    pad->sub_x = (int8_t)p[4];
    pad->sub_y = (int8_t)p[5];
    pad->trig_l = p[6];
    pad->trig_r = p[7];
    pad->analog_a = p[8];
    pad->analog_b = p[9];
    pad->err = (int8_t)p[10];
    pad->clamp = p[11];
}

void net_ls_begin(NetSession* s)
{
    int side;
    int i;
    uint32_t t;

    if (s->delay < 1 || s->delay > PORT_NET_MAX_DELAY) {
        s->delay = PORT_NET_DEFAULT_DELAY;
    }
    for (side = 0; side < 2; side++) {
        for (i = 0; i < NET_RING; i++) {
            s->ring_tick[side][i] = NO_TICK;
        }
        /* the first D ticks: neutral pads on both PCs (nobody could have sent anything for them) */
        for (t = 0; t < (uint32_t)s->delay; t++) {
            memset(&s->ring[side][t], 0, sizeof(PortNetPad));
            s->ring_tick[side][t] = t;
        }
    }
    for (i = 0; i < NET_HASH_RING; i++) {
        s->my_hash[i].tick = NO_TICK;
        s->peer_hash[i].tick = NO_TICK;
    }
    for (i = 0; i < PORT_NET_HISTORY_TICKS; i++) {
        s->hist[i].tick = NO_TICK;
    }
    for (i = 0; i < HIST_HASHES; i++) {
        s->hist_hash[i][0].tick = NO_TICK;
        s->hist_hash[i][1].tick = NO_TICK;
    }
    s->tick = 0;
    s->exchanged = 0;
    s->remote_next = (uint32_t)s->delay;
    s->peer_leaving = 0;
    s->peer_final_tick = 0;
    s->hash_checks = 0;
    s->desync_tick = 0;
    s->wait_start_ns = 0;
    s->wait_noticed = 0;
    s->wait_timed_out = 0;
    s->stalls = 0;
    s->stalled_ns_total = 0;
    s->ls_active = 1;
    printf("[net] lockstep started: %s, input delay %d ticks, hash check every %d ticks\n", s->is_host ? "host (port 0)" : "guest (port 1)",
           s->delay, PORT_NET_HASH_INTERVAL);
}

int net_ls_ready(NetSession* s)
{
    if (!s->ls_active) {
        return 1;
    }
    if (s->peer_leaving && s->tick >= s->peer_final_tick) {
        char text[120];

        snprintf(text, sizeof(text), "%s left the game at tick %u", s->peer_name[0] != '\0' ? s->peer_name : "the other player",
                 (unsigned)s->peer_final_tick);
        net_end(s, PORT_NET_END_PEER_LEFT, text);
        return 1;
    }
    if (s->hold_on && s->tick >= s->hold_tick) {
        return 0; /* a proposed round start waits for the other side's answer (port_net_lockstep_hold) */
    }
    return s->ring_tick[1 - s->side][s->tick % NET_RING] == s->tick;
}

static void get_pad(const NetSession* s, int side, uint32_t tick, PortNetPad* out)
{
    if (s->ring_tick[side][tick % NET_RING] == tick) {
        *out = s->ring[side][tick % NET_RING];
    } else {
        memset(out, 0, sizeof(*out)); /* not reached: the loop waits until the pad is here */
    }
}

void net_ls_exchange(NetSession* s, const PortNetPad* local, PortNetPad out[2])
{
    if (!s->ls_active) {
        out[0] = *local;
        memset(&out[1], 0, sizeof(out[1]));
        out[1].err = -1;
        return;
    }
    if (!s->exchanged) {
        uint32_t t = s->tick + (uint32_t)s->delay;
        uint8_t m[1 + 4 + NET_PAD_BYTES];
        NetHist* h;

        s->ring[s->side][t % NET_RING] = *local;
        s->ring_tick[s->side][t % NET_RING] = t;
        m[0] = NET_M_INPUT;
        net_put32(m + 1, t);
        net_pad_pack(m + 5, local);
        s->hold_flush = 1; /* the reliable INPUT and the fast copy leave in one datagram (the fast send flushes) */
        net_send_msg(s, m, sizeof(m));
        s->hold_flush = 0;
        {
            /* The fast copy: this pad and the ones before it (up to NET_FAST_INPUTS ticks), unreliable. A lost datagram on the reliable
             * channel holds back everything after it until ENet sends it again (100 ms or more); the next tick's fast copy carries
             * the same pads 33 ms later. */
            uint8_t f[1 + 4 + 1 + NET_FAST_INPUTS * NET_PAD_BYTES];
            unsigned k = 0;
            uint32_t first = t;

            while (k + 1 < NET_FAST_INPUTS && first > (uint32_t)s->delay &&
                   s->ring_tick[s->side][(first - 1) % NET_RING] == first - 1) {
                first--;
                k++;
            }
            k++;
            f[0] = NET_M_INPUTS;
            net_put32(f + 1, first);
            f[5] = (uint8_t)k;
            for (uint32_t i = 0; i < k; i++) {
                net_pad_pack(f + 6 + i * NET_PAD_BYTES, &s->ring[s->side][(first + i) % NET_RING]);
            }
            net_send_fast(s, f, 6 + (size_t)k * NET_PAD_BYTES);
        }
        get_pad(s, 0, s->tick, &s->cur[0]);
        get_pad(s, 1, s->tick, &s->cur[1]);
        h = &s->hist[s->tick % PORT_NET_HISTORY_TICKS];
        h->tick = s->tick;
        h->pad[0] = s->cur[0];
        h->pad[1] = s->cur[1];
        s->exchanged = 1;
    }
    out[0] = s->cur[0];
    out[1] = s->cur[1];
}

static void desync(NetSession* s, uint32_t tick, uint64_t mine, uint64_t theirs)
{
    char text[120];

    s->desync_tick = tick;
    printf("[net] state hashes differ at tick %u: this side %016llX, the other %016llX\n", (unsigned)tick, (unsigned long long)mine,
           (unsigned long long)theirs);
    if (s->cb.on_desync != NULL) {
        s->cb.on_desync(tick, mine, theirs, s->cb.user);
    }
    {
        /* tell the other side why (it may not have compared yet) */
        uint8_t bye[1 + 1 + 4];

        bye[0] = NET_M_BYE;
        bye[1] = 1;
        net_put32(bye + 2, tick);
        net_send_msg(s, bye, sizeof(bye));
    }
    snprintf(text, sizeof(text), "The games went out of step at tick %u", (unsigned)tick);
    net_end(s, PORT_NET_END_DESYNC, text);
}

void net_ls_on_desync_bye(NetSession* s, uint32_t tick)
{
    char text[120];

    s->desync_tick = tick;
    if (s->cb.on_desync != NULL) {
        s->cb.on_desync(tick, 0, 0, s->cb.user);
    }
    snprintf(text, sizeof(text), "The games went out of step at tick %u", (unsigned)tick);
    net_end(s, PORT_NET_END_DESYNC, text);
}

/* Both hashes of `tick` here: compare them. */
static void compare(NetSession* s, uint32_t tick)
{
    NetHash* a = &s->my_hash[(tick / PORT_NET_HASH_INTERVAL) % NET_HASH_RING];
    NetHash* b = &s->peer_hash[(tick / PORT_NET_HASH_INTERVAL) % NET_HASH_RING];

    if (a->tick != tick || b->tick != tick) {
        return;
    }
    if (a->hash != b->hash) {
        desync(s, tick, a->hash, b->hash);
        return;
    }
    s->hash_checks++;
    a->tick = NO_TICK;
    b->tick = NO_TICK;
}

static void keep_hash(NetSession* s, int theirs, uint32_t tick, uint64_t hash)
{
    NetHash* e = &s->hist_hash[(tick / PORT_NET_HASH_INTERVAL) % HIST_HASHES][theirs];

    e->tick = tick;
    e->hash = hash;
}

void net_ls_tick_end(NetSession* s)
{
    if (!s->ls_active) {
        return;
    }
    if (!s->exchanged) {
        /* a tick that did not read the pads: the stream must go on all the same */
        PortNetPad neutral;
        PortNetPad out[2];

        memset(&neutral, 0, sizeof(neutral));
        net_ls_exchange(s, &neutral, out);
    }
    if (s->hash_fn != NULL && (s->tick + 1) % PORT_NET_HASH_INTERVAL == 0) {
        uint64_t h = s->hash_fn();
        NetHash* e = &s->my_hash[(s->tick / PORT_NET_HASH_INTERVAL) % NET_HASH_RING];
        uint8_t m[1 + 4 + 8];

        e->tick = s->tick;
        e->hash = h;
        keep_hash(s, 0, s->tick, h);
        m[0] = NET_M_HASH;
        net_put32(m + 1, s->tick);
        net_put64(m + 5, h);
        net_send_msg(s, m, sizeof(m));
        compare(s, s->tick);
        if (!s->ls_active) {
            return;
        }
    }
    s->tick++;
    s->exchanged = 0;
}

/* The other player's pad of tick t, from either copy (the reliable INPUT or the fast INPUTS): the first one is taken, a second one
 * must be the same. A tick already run is not looked at again. */
static void store_remote(NetSession* s, uint32_t t, const uint8_t* packed)
{
    int other = 1 - s->side;
    PortNetPad pad;

    if (t < s->tick || t >= s->tick + NET_RING - 1) {
        return;
    }
    net_pad_unpack(&pad, packed);
    if (s->ring_tick[other][t % NET_RING] == t) {
        if (memcmp(&s->ring[other][t % NET_RING], &pad, sizeof(pad)) != 0) {
            net_end(s, PORT_NET_END_PROTOCOL, "two different inputs for one tick");
        }
        return;
    }
    s->ring[other][t % NET_RING] = pad;
    s->ring_tick[other][t % NET_RING] = t;
}

void net_ls_on_fast(NetSession* s, const uint8_t* m, size_t len)
{
    uint32_t first;
    unsigned count;
    unsigned i;

    if (!s->ls_active || len < 1 + 4 + 1) {
        return;
    }
    first = net_get32(m + 1);
    count = m[5];
    if (len != 1 + 4 + 1 + (size_t)count * NET_PAD_BYTES || count > NET_FAST_INPUTS) {
        net_end(s, PORT_NET_END_PROTOCOL, "a malformed INPUTS message");
        return;
    }
    for (i = 0; i < count && s->ls_active; i++) {
        uint32_t t = first + i;

        if (t >= (uint32_t)s->delay) { /* the neutral ticks are nobody's input */
            store_remote(s, t, m + 6 + i * NET_PAD_BYTES);
        }
    }
}

void net_ls_on_msg(NetSession* s, const uint8_t* m, size_t len)
{
    if (!s->ls_active) {
        return; /* the lockstep ended on this side; late messages are dropped */
    }
    if (m[0] == NET_M_INPUT) {
        uint32_t t;
        int other = 1 - s->side;

        if (len != 1 + 4 + NET_PAD_BYTES) {
            net_end(s, PORT_NET_END_PROTOCOL, "a malformed INPUT message");
            return;
        }
        t = net_get32(m + 1);
        if (t != s->remote_next || t >= s->tick + NET_RING - 1) {
            net_end(s, PORT_NET_END_PROTOCOL, "an INPUT message for an unexpected tick");
            return;
        }
        (void)other;
        store_remote(s, t, m + 5);
        s->remote_next++;
        return;
    }
    if (m[0] == NET_M_HASH) {
        uint32_t t;
        NetHash* e;

        if (len != 1 + 4 + 8) {
            net_end(s, PORT_NET_END_PROTOCOL, "a malformed HASH message");
            return;
        }
        t = net_get32(m + 1);
        if ((t + 1) % PORT_NET_HASH_INTERVAL != 0) {
            net_end(s, PORT_NET_END_PROTOCOL, "a HASH message for an unexpected tick");
            return;
        }
        e = &s->peer_hash[(t / PORT_NET_HASH_INTERVAL) % NET_HASH_RING];
        e->tick = t;
        e->hash = net_get64(m + 5);
        keep_hash(s, 1, t, e->hash);
        compare(s, t);
    }
}

void net_ls_note_wait(NetSession* s)
{
    uint64_t now = net_now_ns();
    uint64_t ms;

    if (!s->ls_active) {
        return;
    }
    if (s->wait_start_ns == 0) {
        s->wait_start_ns = now;
        s->wait_noticed = 0;
        s->wait_timed_out = 0;
        s->stalls++;
        return;
    }
    ms = (now - s->wait_start_ns) / 1000000ull;
    if (!s->wait_noticed && ms >= (uint64_t)s->cfg.stall_notice_ms) {
        s->wait_noticed = 1;
        printf("[net] tick %u: Waiting for %s...\n", (unsigned)s->tick, s->peer_name[0] != '\0' ? s->peer_name : "the other player");
        if (s->cb.on_stall_notice != NULL) {
            s->cb.on_stall_notice(s->tick, s->cb.user);
        }
    }
    if (!s->wait_timed_out && ms >= (uint64_t)s->cfg.stall_timeout_ms) {
        s->wait_timed_out = 1;
        printf("[net] tick %u: %s is not responding (%llu ms)\n", (unsigned)s->tick,
               s->peer_name[0] != '\0' ? s->peer_name : "the other player", (unsigned long long)ms);
        if (s->cb.on_stall_timeout != NULL) {
            s->cb.on_stall_timeout(s->tick, (uint32_t)ms, s->cb.user);
        }
    }
}

void net_ls_note_resume(NetSession* s)
{
    if (s->wait_start_ns != 0) {
        uint64_t d = net_now_ns() - s->wait_start_ns;

        s->stalled_ns_total += d;
        if (s->wait_noticed) {
            printf("[net] tick %u: going on after a wait of %.0f ms\n", (unsigned)s->tick, (double)d * 1e-6);
        }
        s->wait_start_ns = 0;
        s->wait_noticed = 0;
        s->wait_timed_out = 0;
    }
}

static void put_pad(FILE* f, const PortNetPad* p)
{
    fprintf(f, "%04X %4d %4d %4d %4d %3u %3u %2d", (unsigned)p->button, p->stick_x, p->stick_y, p->sub_x, p->sub_y, (unsigned)p->trig_l,
            (unsigned)p->trig_r, p->err);
}

int net_ls_write_report(const NetSession* s, const char* path)
{
    FILE* f = fopen(path, "w");
    uint32_t first;
    uint32_t t;
    int i;

    if (f == NULL) {
        return -1;
    }
    fprintf(f, "Falsebound Kingdom online versus: lockstep report\n");
    fprintf(f, "this side: %s \"%s\", the other: \"%s\"; build %s; protocol %d\n", s->is_host ? "host" : "guest", s->name, s->peer_name,
            s->build, PORT_NET_PROTOCOL_VERSION);
    fprintf(f, "input delay %d ticks; next tick %u; hash checks passed %u; ended: %s\n", s->delay, (unsigned)s->tick,
            (unsigned)s->hash_checks, s->error[0] != '\0' ? s->error : "no");
    if (s->end == PORT_NET_END_DESYNC) {
        fprintf(f, "desync at tick %u\n", (unsigned)s->desync_tick);
    }
    fprintf(f, "\nstate hashes (tick: this side / the other)\n");
    for (i = 0; i < HIST_HASHES; i++) {
        const NetHash* a = &s->hist_hash[i][0];
        const NetHash* b = &s->hist_hash[i][1];
        uint32_t tk = a->tick != NO_TICK ? a->tick : b->tick;

        if (tk == NO_TICK) {
            continue;
        }
        fprintf(f, "%8u: ", (unsigned)tk);
        if (a->tick == tk) {
            fprintf(f, "%016llX", (unsigned long long)a->hash);
        } else {
            fprintf(f, "%16s", "-");
        }
        fprintf(f, " / ");
        if (b->tick == tk) {
            fprintf(f, "%016llX", (unsigned long long)b->hash);
        } else {
            fprintf(f, "%16s", "-");
        }
        fprintf(f, "%s\n", a->tick == tk && b->tick == tk && a->hash != b->hash ? "  DIFFERENT" : "");
    }
    fprintf(f, "\ninputs (tick: host button lx ly cx cy tl tr err | guest ...)\n");
    first = s->tick > PORT_NET_HISTORY_TICKS ? s->tick - PORT_NET_HISTORY_TICKS : 0;
    for (t = first; t <= s->tick; t++) {
        const NetHist* h = &s->hist[t % PORT_NET_HISTORY_TICKS];

        if (h->tick != t) {
            continue;
        }
        fprintf(f, "%8u: ", (unsigned)t);
        put_pad(f, &h->pad[0]);
        fprintf(f, " | ");
        put_pad(f, &h->pad[1]);
        fprintf(f, "\n");
    }
    fclose(f);
    return 0;
}
