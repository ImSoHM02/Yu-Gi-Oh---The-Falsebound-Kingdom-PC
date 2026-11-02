/*
 * The transport of online versus (docs/netcore.md): ENet over UDP, the handshake with the join code, the sealed messages, the
 * round-trip time and the delay choice, the disconnect timer and the test-only latency, jitter and loss. The lockstep itself is
 * port_net_lockstep.c.
 *
 * Handshake (every frame on ENet channel 0, reliable and ordered):
 *   host -> guest  HOST_HELLO  "FBKN", protocol version, build id, salt (16), host X25519 public key
 *   guest -> host  GUEST_HELLO "FBKN", protocol version, build id, guest public key, proof_g
 *   host -> guest  HOST_OK     proof_h                        (or REJECT with a reason, for either side)
 * with K = Argon2i(join code, salt) (16 MB, 3 passes), T = BLAKE2b(HOST_HELLO || GUEST_HELLO without its proof),
 * proof_g = BLAKE2b-keyed(K, "FBKN guest" || T), proof_h = BLAKE2b-keyed(K, "FBKN host" || T). Both public keys are in T, so a
 * third party without the code cannot sit in the middle; guessing the code from a recorded handshake costs one Argon2i run per guess.
 * The keys: BLAKE2b-keyed(K, "FBKN keys" || X25519(own secret, peer public) || T), 64 bytes: host->guest, then guest->host.
 * After HOST_OK every frame is SEALED: kind, counter (8, little-endian), Poly1305 MAC (16), XChaCha20 cipher text; the nonce is the
 * counter, the kind and counter are authenticated. Each direction counts from 0 and a frame must carry exactly the next counter, so a
 * replayed, reordered or edited frame ends the session.
 */
#include "port_net_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "monocypher.h"
#include "port_time.h"

#ifdef _WIN32
#include <bcrypt.h>
#include <iphlpapi.h> /* GetAdaptersAddresses: the Host panel's addresses */
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <netinet/in.h>
#include <sys/random.h>
#endif

static const char k_magic[4] = { 'F', 'B', 'K', 'N' };
static const char k_alphabet[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789"; /* 32 letters: no I, O, 0 or 1 */

#define ARGON_BLOCKS 16384 /* KiB: 16 MB */
#define ARGON_PASSES 3
#define HANDSHAKE_LIMIT_NS (20ull * 1000000000ull) /* from the UDP connection to READY */
#define MEASURE_PING_NS (40ull * 1000000ull)
#define MEASURE_PONGS 16                      /* answers outside a burst (clean_samples) before the delay is chosen */
#define MEASURE_MIN_NS (1200ull * 1000000ull) /* ... and at least this long */
#define MEASURE_MAX_NS (5000ull * 1000000ull) /* ... or this long, whatever the samples */
#define IDLE_PING_NS (1000ull * 1000000ull)

/* ---- small helpers -------------------------------------------------------------------------------------------------------- */

uint64_t net_now_ns(void)
{
    return port_clock_ns();
}

void net_put32(uint8_t* p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

uint32_t net_get32(const uint8_t* p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

void net_put64(uint8_t* p, uint64_t v)
{
    net_put32(p, (uint32_t)v);
    net_put32(p + 4, (uint32_t)(v >> 32));
}

uint64_t net_get64(const uint8_t* p)
{
    return (uint64_t)net_get32(p) | ((uint64_t)net_get32(p + 4) << 32);
}

int net_system_random(void* out, size_t n)
{
#ifdef _WIN32
    return BCryptGenRandom(NULL, (PUCHAR)out, (ULONG)n, BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0 ? 0 : -1;
#else
    uint8_t* p = (uint8_t*)out;

    while (n > 0) {
        ssize_t got = getrandom(p, n, 0);

        if (got <= 0) {
            return -1;
        }
        p += got;
        n -= (size_t)got;
    }
    return 0;
#endif
}

static void copy_text(char* dst, size_t size, const char* src)
{
    size_t n = src != NULL ? strlen(src) : 0;

    if (n >= size) {
        n = size - 1;
    }
    if (n > 0) {
        memcpy(dst, src, n);
    }
    dst[n] = '\0';
}

/* Upper case, without spaces and dashes (a code may be typed as "ABCD-EFGH"). */
static void normalise_code(char* dst, size_t size, const char* src)
{
    size_t n = 0;

    for (; src != NULL && *src != '\0' && n + 1 < size; src++) {
        char c = *src;

        if (c == '-' || c == ' ') {
            continue;
        }
        if (c >= 'a' && c <= 'z') {
            c = (char)(c - 'a' + 'A');
        }
        dst[n++] = c;
    }
    dst[n] = '\0';
}

void port_net_new_code(char out[PORT_NET_CODE_LEN + 1])
{
    uint8_t r[PORT_NET_CODE_LEN];
    int i;

    if (net_system_random(r, sizeof(r)) != 0) {
        uint64_t t = net_now_ns();

        for (i = 0; i < PORT_NET_CODE_LEN; i++) {
            r[i] = (uint8_t)(t >> (i * 7));
        }
    }
    for (i = 0; i < PORT_NET_CODE_LEN; i++) {
        out[i] = k_alphabet[r[i] & 31];
    }
    out[PORT_NET_CODE_LEN] = '\0';
    crypto_wipe(r, sizeof(r));
}

int port_net_delay_for(double rtt_ms, double jitter_ms)
{
    double tick_ms = 1000.0 / 30.0;
    double v = (rtt_ms * 0.5 + jitter_ms) / tick_ms;
    int d;

    if (!(v >= 0.0)) {
        v = 0.0;
    }
    d = (int)ceil(v) + 1;
    if (d < 1) {
        d = 1;
    }
    if (d > PORT_NET_MAX_DELAY) {
        d = PORT_NET_MAX_DELAY;
    }
    return d;
}

static int env_int(const char* text, const char* key, int def)
{
    const char* p = text != NULL ? strstr(text, key) : NULL;

    if (p == NULL) {
        return def;
    }
    p += strlen(key);
    if (*p != '=') {
        return def;
    }
    return atoi(p + 1);
}

void port_net_config_defaults(PortNetConfig* cfg)
{
    const char* sim = getenv("PORT_NET_SIM");

    memset(cfg, 0, sizeof(*cfg));
    cfg->timeout_ms = 10000;
    cfg->stall_notice_ms = 500;
    cfg->stall_timeout_ms = 30000;
    cfg->sim_latency_ms = env_int(sim, "lat", 0);
    cfg->sim_jitter_ms = env_int(sim, "jitter", 0);
    cfg->sim_loss_pct = env_int(sim, "loss", 0);
}

/* ---- state ---------------------------------------------------------------------------------------------------------------- */

static int g_enet_refs;

static int enet_up(void)
{
    if (g_enet_refs == 0 && enet_initialize() != 0) {
        return -1;
    }
    g_enet_refs++;
    return 0;
}

static void enet_down(void)
{
    if (g_enet_refs > 0 && --g_enet_refs == 0) {
        enet_deinitialize();
    }
}

const char* port_net_state_name(PortNetState s)
{
    switch (s) {
    case PORT_NET_IDLE: return "idle";
    case PORT_NET_LISTENING: return "waiting for a guest";
    case PORT_NET_CONNECTING: return "connecting";
    case PORT_NET_HANDSHAKE: return "checking the join code";
    case PORT_NET_MEASURING: return "measuring the connection";
    case PORT_NET_READY: return "ready";
    case PORT_NET_LOCKSTEP: return "playing";
    case PORT_NET_ENDED: return "ended";
    }
    return "?";
}

void net_set_state(NetSession* s, PortNetState st)
{
    if (s->state == st) {
        return;
    }
    s->state = st;
    s->state_since_ns = net_now_ns();
    if (s->cb.on_state != NULL) {
        s->cb.on_state(st, s->cb.user);
    }
}

void net_session_init(NetSession* s)
{
    NetRx* q0 = s->rxq[0];
    NetRx* q1 = s->rxq[1];

    free(s->sess_buf); /* a session message left half-received by the last session */
    memset(s, 0, sizeof(*s));
    s->rxq[0] = q0;
    s->rxq[1] = q1;
    port_net_config_defaults(&s->cfg);
}

static void wipe_secrets(NetSession* s)
{
    crypto_wipe(s->code_key, sizeof(s->code_key));
    crypto_wipe(s->my_sk, sizeof(s->my_sk));
    crypto_wipe(s->key_tx, sizeof(s->key_tx));
    crypto_wipe(s->key_rx, sizeof(s->key_rx));
    s->code_key_ready = 0;
    s->secure = 0;
}

/* The ENet host closed and the totals kept. */
static void close_host(NetSession* s)
{
    if (s->host != NULL) {
        enet_host_flush(s->host);
        s->tot_sent += s->host->totalSentData;
        s->tot_received += s->host->totalReceivedData;
        s->tot_psent += s->host->totalSentPackets;
        s->tot_preceived += s->host->totalReceivedPackets;
        enet_host_destroy(s->host);
        s->host = NULL;
        s->peer = NULL;
        enet_down();
    }
}

void net_end(NetSession* s, PortNetEnd end, const char* text)
{
    if (s->state == PORT_NET_ENDED || s->state == PORT_NET_IDLE) {
        return;
    }
    s->end = end;
    copy_text(s->error, sizeof(s->error), text);
    s->ls_active = 0;
    if (s->peer != NULL) {
        enet_peer_disconnect_later(s->peer, 0);
    }
    printf("[net] session ended: %s\n", text);
    net_set_state(s, PORT_NET_ENDED);
    if (s->cb.on_ended != NULL) {
        s->cb.on_ended(end, s->error, s->cb.user);
    }
}

/* ---- sending ---------------------------------------------------------------------------------------------------------------- */

static int send_frame(NetSession* s, const uint8_t* frame, size_t len)
{
    ENetPacket* p;

    if (s->peer == NULL) {
        return -1;
    }
    p = enet_packet_create(frame, len, ENET_PACKET_FLAG_RELIABLE);
    if (p == NULL || enet_peer_send(s->peer, 0, p) != 0) {
        if (p != NULL) {
            enet_packet_destroy(p);
        }
        return -1;
    }
    if (!s->hold_flush) {
        enet_host_flush(s->host); /* at once: the input of a tick should not wait for the next service */
    }
    return 0;
}

/* The nonce: the counter, then the stream (0 the reliable channel, 1 the fast inputs: each has its own counter under the same key). */
static void make_nonce(uint8_t nonce[24], uint64_t ctr, int stream)
{
    memset(nonce, 0, 24);
    net_put64(nonce, ctr);
    nonce[8] = (uint8_t)stream;
}

size_t net_seal(NetSession* s, const uint8_t* msg, size_t len, uint8_t* frame)
{
    uint8_t nonce[24];

    if (!s->secure || len == 0 || len > NET_MSG_MAX) {
        return 0;
    }
    frame[0] = NET_F_SEALED;
    net_put64(frame + 1, s->ctr_tx);
    make_nonce(nonce, s->ctr_tx, 0);
    crypto_aead_lock(frame + 1 + 8 + NET_MAC, frame + 1 + 8, s->key_tx, nonce, frame, 1 + 8, msg, len);
    s->ctr_tx++;
    return 1 + 8 + NET_MAC + len;
}

int net_send_msg(NetSession* s, const uint8_t* msg, size_t len)
{
    uint8_t frame[NET_FRAME_MAX];
    size_t n = net_seal(s, msg, len, frame);

    return n != 0 ? send_frame(s, frame, n) : -1;
}

int net_send_fast(NetSession* s, const uint8_t* msg, size_t len)
{
    uint8_t frame[NET_FRAME_MAX];
    uint8_t nonce[24];
    ENetPacket* p;

    if (!s->secure || s->peer == NULL || len == 0 || len > NET_MSG_MAX) {
        return -1;
    }
    frame[0] = NET_F_FAST;
    net_put64(frame + 1, s->ctr_fast_tx);
    make_nonce(nonce, s->ctr_fast_tx, 1);
    crypto_aead_lock(frame + 1 + 8 + NET_MAC, frame + 1 + 8, s->key_tx, nonce, frame, 1 + 8, msg, len);
    s->ctr_fast_tx++;
    p = enet_packet_create(frame, 1 + 8 + NET_MAC + len, ENET_PACKET_FLAG_UNSEQUENCED);
    if (p == NULL || enet_peer_send(s->peer, 1, p) != 0) {
        if (p != NULL) {
            enet_packet_destroy(p);
        }
        return -1;
    }
    enet_host_flush(s->host);
    return 0;
}

static void send_reject(NetSession* s, const char* why)
{
    uint8_t frame[1 + 120];
    size_t n = strlen(why);

    if (n > 119) {
        n = 119;
    }
    frame[0] = NET_F_REJECT;
    memcpy(frame + 1, why, n);
    send_frame(s, frame, 1 + n);
}

static void send_name(NetSession* s)
{
    uint8_t m[1 + 32];
    size_t n = strlen(s->name);

    m[0] = NET_M_NAME;
    memcpy(m + 1, s->name, n);
    net_send_msg(s, m, 1 + n);
}

static void send_ping(NetSession* s, int type, uint32_t seq, uint64_t t)
{
    uint8_t m[1 + 4 + 8];

    m[0] = (uint8_t)type;
    net_put32(m + 1, seq);
    net_put64(m + 5, t);
    net_send_msg(s, m, sizeof(m));
}

/* ---- the handshake ---------------------------------------------------------------------------------------------------------- */

static int derive_code_key(NetSession* s)
{
    crypto_argon2_config config = { CRYPTO_ARGON2_I, ARGON_BLOCKS, ARGON_PASSES, 1 };
    crypto_argon2_inputs inputs;
    void* work = malloc((size_t)ARGON_BLOCKS * 1024u);
    uint64_t t0 = net_now_ns();

    if (work == NULL) {
        return -1;
    }
    inputs.pass = (const uint8_t*)s->code;
    inputs.pass_size = (uint32_t)strlen(s->code);
    inputs.salt = s->salt;
    inputs.salt_size = NET_SALT;
    crypto_argon2(s->code_key, NET_KEY, work, config, inputs, crypto_argon2_no_extras);
    crypto_wipe(work, (size_t)ARGON_BLOCKS * 1024u);
    free(work);
    s->code_key_ready = 1;
    printf("[net] join code stretched (Argon2i, %d MB, %d passes) in %.0f ms\n", ARGON_BLOCKS / 1024, ARGON_PASSES,
           (double)(net_now_ns() - t0) * 1e-6);
    return 0;
}

static int new_keypair(NetSession* s)
{
    if (net_system_random(s->my_sk, sizeof(s->my_sk)) != 0) {
        return -1;
    }
    crypto_x25519_public_key(s->my_pk, s->my_sk);
    return 0;
}

static void proof(const NetSession* s, const char* label, uint8_t out[NET_PROOF])
{
    crypto_blake2b_ctx ctx;

    crypto_blake2b_keyed_init(&ctx, NET_PROOF, s->code_key, NET_KEY);
    crypto_blake2b_update(&ctx, (const uint8_t*)label, strlen(label));
    crypto_blake2b_update(&ctx, s->transcript, sizeof(s->transcript));
    crypto_blake2b_final(&ctx, out);
}

static void derive_keys(NetSession* s, const uint8_t peer_pk[32])
{
    uint8_t shared[32];
    uint8_t okm[64];
    crypto_blake2b_ctx ctx;

    crypto_x25519(shared, s->my_sk, peer_pk);
    crypto_blake2b_keyed_init(&ctx, sizeof(okm), s->code_key, NET_KEY);
    crypto_blake2b_update(&ctx, (const uint8_t*)"FBKN keys", 9);
    crypto_blake2b_update(&ctx, shared, sizeof(shared));
    crypto_blake2b_update(&ctx, s->transcript, sizeof(s->transcript));
    crypto_blake2b_final(&ctx, okm);
    memcpy(s->is_host ? s->key_tx : s->key_rx, okm, 32);
    memcpy(s->is_host ? s->key_rx : s->key_tx, okm + 32, 32);
    crypto_wipe(shared, sizeof(shared));
    crypto_wipe(okm, sizeof(okm));
    s->ctr_tx = 0;
    s->ctr_rx = 0;
}

/* magic, version (2), build length (1), build: the common head of both hellos. Returns its length. */
static size_t put_hello_head(const NetSession* s, uint8_t* p, int kind)
{
    size_t n = strlen(s->build);

    p[0] = (uint8_t)kind;
    memcpy(p + 1, k_magic, 4);
    p[5] = (uint8_t)PORT_NET_PROTOCOL_VERSION;
    p[6] = (uint8_t)(PORT_NET_PROTOCOL_VERSION >> 8);
    p[7] = (uint8_t)n;
    memcpy(p + 8, s->build, n);
    return 8 + n;
}

/* Checks the head of a hello; on a mismatch writes the reason for both sides. Returns the head length or 0. */
static size_t check_hello_head(const NetSession* s, const uint8_t* p, size_t len, char* why, size_t whylen)
{
    unsigned ver;
    size_t n;
    char build[65];

    if (len < 8 || memcmp(p + 1, k_magic, 4) != 0) {
        snprintf(why, whylen, "not a Falsebound Kingdom game");
        return 0;
    }
    ver = (unsigned)p[5] | ((unsigned)p[6] << 8);
    if (ver != PORT_NET_PROTOCOL_VERSION) {
        snprintf(why, whylen, "different network versions (this side %d, the other %u): both need the same program",
                 PORT_NET_PROTOCOL_VERSION, ver);
        return 0;
    }
    n = p[7];
    if (8 + n > len || n > 64) {
        snprintf(why, whylen, "a malformed greeting");
        return 0;
    }
    memcpy(build, p + 8, n);
    build[n] = '\0';
    if (strcmp(build, s->build) != 0) {
        snprintf(why, whylen, "different builds of the program (this side %s, the other %s)", s->build, build);
        return 0;
    }
    return 8 + n;
}

static void host_send_hello(NetSession* s)
{
    size_t n = put_hello_head(s, s->host_hello, NET_F_HOST_HELLO);

    memcpy(s->host_hello + n, s->salt, NET_SALT);
    memcpy(s->host_hello + n + NET_SALT, s->my_pk, 32);
    s->host_hello_len = n + NET_SALT + 32;
    send_frame(s, s->host_hello, s->host_hello_len);
}

static void become_secure(NetSession* s)
{
    s->secure = 1;
    send_name(s);
    s->rtt_n = 0;
    s->rtt_at = 0;
    s->pings_answered = 0;
    s->next_ping_ns = net_now_ns();
    net_set_state(s, PORT_NET_MEASURING);
    printf("[net] secure channel up (%s)\n", s->is_host ? "host" : "guest");
}

/* host: a guest's first frame */
static void host_on_guest_hello(NetSession* s, const uint8_t* f, size_t len)
{
    char why[160];
    size_t head = check_hello_head(s, f, len, why, sizeof(why));
    uint8_t expect[NET_PROOF];
    crypto_blake2b_ctx ctx;
    const uint8_t* pk;
    const uint8_t* pr;

    if (head == 0 || len != head + 32 + NET_PROOF) {
        if (head != 0) {
            snprintf(why, sizeof(why), "a malformed greeting");
        }
        send_reject(s, why);
        printf("[net] guest refused: %s\n", why);
        copy_text(s->error, sizeof(s->error), why);
        enet_peer_disconnect_later(s->peer, 0);
        return;
    }
    pk = f + head;
    pr = f + head + 32;
    crypto_blake2b_init(&ctx, sizeof(s->transcript));
    crypto_blake2b_update(&ctx, s->host_hello, s->host_hello_len);
    crypto_blake2b_update(&ctx, f, head + 32);
    crypto_blake2b_final(&ctx, s->transcript);
    proof(s, "FBKN guest", expect);
    if (crypto_verify32(expect, pr) != 0) {
        send_reject(s, "wrong join code");
        printf("[net] guest refused: wrong join code\n");
        copy_text(s->error, sizeof(s->error), "a guest tried a wrong join code");
        enet_peer_disconnect_later(s->peer, 0);
        return;
    }
    derive_keys(s, pk);
    {
        uint8_t ok[1 + NET_PROOF];

        ok[0] = NET_F_HOST_OK;
        proof(s, "FBKN host", ok + 1);
        send_frame(s, ok, sizeof(ok));
    }
    s->error[0] = '\0';
    become_secure(s);
}

/* guest: the host's greeting */
static void guest_on_host_hello(NetSession* s, const uint8_t* f, size_t len)
{
    char why[160];
    size_t head = check_hello_head(s, f, len, why, sizeof(why));
    uint8_t g[160];
    size_t gn;
    crypto_blake2b_ctx ctx;

    if (head == 0 || len != head + NET_SALT + 32) {
        if (head != 0) {
            snprintf(why, sizeof(why), "a malformed greeting");
        }
        send_reject(s, why);
        net_end(s, PORT_NET_END_REFUSED, why);
        return;
    }
    memcpy(s->salt, f + head, NET_SALT);
    memcpy(s->host_hello, f, len);
    s->host_hello_len = len;
    if (derive_code_key(s) != 0 || new_keypair(s) != 0) {
        net_end(s, PORT_NET_END_ERROR, "out of memory or no random source for the key exchange");
        return;
    }
    gn = put_hello_head(s, g, NET_F_GUEST_HELLO);
    memcpy(g + gn, s->my_pk, 32);
    gn += 32;
    crypto_blake2b_init(&ctx, sizeof(s->transcript));
    crypto_blake2b_update(&ctx, f, len);
    crypto_blake2b_update(&ctx, g, gn);
    crypto_blake2b_final(&ctx, s->transcript);
    proof(s, "FBKN guest", g + gn);
    gn += NET_PROOF;
    derive_keys(s, f + head + NET_SALT);
    send_frame(s, g, gn);
}

static void guest_on_host_ok(NetSession* s, const uint8_t* f, size_t len)
{
    uint8_t expect[NET_PROOF];

    proof(s, "FBKN host", expect);
    if (len != 1 + NET_PROOF || crypto_verify32(expect, f + 1) != 0) {
        net_end(s, PORT_NET_END_REFUSED, "the host could not prove the join code");
        return;
    }
    become_secure(s);
}

/* ---- receiving -------------------------------------------------------------------------------------------------------------- */

static void note_rtt(NetSession* s, uint64_t sent, uint64_t recv)
{
    s->rtt[s->rtt_at] = (double)(recv - sent) * 1e-6;
    s->rtt_sent[s->rtt_at] = sent;
    s->rtt_recv[s->rtt_at] = recv;
    s->rtt_at = (s->rtt_at + 1) % NET_PINGS;
    if (s->rtt_n < NET_PINGS) {
        s->rtt_n++;
    }
}

/*
 * The samples that are not part of a burst, oldest first; returns how many. A burst: answers that came back within 5 ms of each other
 * for pings sent 30 ms or more apart. Right after the connection one of the programs stalls for a few hundred milliseconds (probably
 * its window coming up; not pinned down; seen 0.3 to 1.5 s after the connection) and a lost datagram holds every later message on
 * the reliable channel: the answers held back then arrive together, and their samples fall by the ping interval one after another
 * (583 543 503 ... 222 on a 230 ms line). They measure the stall, not the line.
 */
static int clean_samples(const NetSession* s, double* out)
{
    int start = s->rtt_n < NET_PINGS ? 0 : s->rtt_at;
    int n = 0, i;

    for (i = 0; i < s->rtt_n; i++) {
        int c = (start + i) % NET_PINGS;
        int burst = 0;

        if (i > 0) {
            int p = (start + i - 1) % NET_PINGS;

            burst |= s->rtt_recv[c] - s->rtt_recv[p] < 5000000ull && s->rtt_sent[c] - s->rtt_sent[p] >= 30000000ull;
        }
        if (i + 1 < s->rtt_n) {
            int q = (start + i + 1) % NET_PINGS;

            burst |= s->rtt_recv[q] - s->rtt_recv[c] < 5000000ull && s->rtt_sent[q] - s->rtt_sent[c] >= 30000000ull;
        }
        if (!burst) {
            out[n++] = s->rtt[c];
        }
    }
    return n;
}

static int clean_count(const NetSession* s)
{
    double v[NET_PINGS];

    return clean_samples(s, v);
}

/* The round-trip time is the median of the clean samples (all of them when fewer than 8 are clean) and the jitter their 90th
 * percentile minus the median: the tail is what makes an input late, a mean deviation hides it. */
static void rtt_stats(const NetSession* s, double* median, double* jitter)
{
    double v[NET_PINGS];
    double m = 0.0, j = 0.0;
    int i, k, n = clean_samples(s, v);

    if (n < 8) {
        int start = s->rtt_n < NET_PINGS ? 0 : s->rtt_at;

        for (n = 0; n < s->rtt_n; n++) {
            v[n] = s->rtt[(start + n) % NET_PINGS];
        }
    }
    for (i = 1; i < n; i++) {
        double x = v[i];

        for (k = i; k > 0 && v[k - 1] > x; k--) {
            v[k] = v[k - 1];
        }
        v[k] = x;
    }
    if (n > 0) {
        m = n % 2 != 0 ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
        j = v[(n * 9) / 10 < n ? (n * 9) / 10 : n - 1] - m;
        if (j < 0.0) {
            j = 0.0;
        }
    }
    *median = m;
    *jitter = j;
}

/* ---- this PC's addresses (the Host panel, lane OV4) ------------------------------------------------------------------------------------- */

void port_net_local_addresses(char* out, size_t size, int port)
{
    size_t n = 0;

    out[0] = '\0';
#ifdef _WIN32
    {
        ULONG len = 15000;
        IP_ADAPTER_ADDRESSES* a = (IP_ADAPTER_ADDRESSES*)malloc(len);
        IP_ADAPTER_ADDRESSES* it;

        if (a != NULL && GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, NULL, a,
                                              &len) == NO_ERROR) {
            for (it = a; it != NULL; it = it->Next) {
                IP_ADAPTER_UNICAST_ADDRESS* u;

                if (it->OperStatus != IfOperStatusUp || it->IfType == IF_TYPE_SOFTWARE_LOOPBACK) {
                    continue;
                }
                for (u = it->FirstUnicastAddress; u != NULL; u = u->Next) {
                    char ip[64];
                    struct sockaddr_in* sin = (struct sockaddr_in*)u->Address.lpSockaddr;

                    if (sin->sin_family != AF_INET || inet_ntop(AF_INET, &sin->sin_addr, ip, sizeof(ip)) == NULL) {
                        continue;
                    }
                    n += (size_t)snprintf(out + n, n < size ? size - n : 0, "%s%s:%d", n != 0 ? ", " : "", ip, port);
                    if (n >= size) {
                        break;
                    }
                }
            }
        }
        free(a);
    }
#else
    {
        struct ifaddrs* ifa = NULL;
        struct ifaddrs* it;

        if (getifaddrs(&ifa) == 0) {
            for (it = ifa; it != NULL; it = it->ifa_next) {
                char ip[64];

                if (it->ifa_addr == NULL || it->ifa_addr->sa_family != AF_INET) {
                    continue;
                }
                if (inet_ntop(AF_INET, &((struct sockaddr_in*)it->ifa_addr)->sin_addr, ip, sizeof(ip)) == NULL ||
                    strncmp(ip, "127.", 4) == 0) {
                    continue;
                }
                n += (size_t)snprintf(out + n, n < size ? size - n : 0, "%s%s:%d", n != 0 ? ", " : "", ip, port);
                if (n >= size) {
                    break;
                }
            }
            freeifaddrs(ifa);
        }
    }
#endif
    if (out[0] == '\0') {
        snprintf(out, size, "this PC's address, port %d", port);
    }
}

/* ---- session messages (lane OV4) ------------------------------------------------------------------------------------------------ */

/* A piece of a session message: [NET_M_SESSION][more][bytes]. The pieces of one message come in order on the reliable channel; the last
 * (more 0) hands the whole message to on_session. */
static void on_session_piece(NetSession* s, const uint8_t* m, size_t len)
{
    size_t n;

    if (len < 2 || m[1] > 1) {
        net_end(s, PORT_NET_END_PROTOCOL, "a malformed session message");
        return;
    }
    n = len - 2;
    if (s->sess_len + n > PORT_NET_SESSION_MAX) {
        net_end(s, PORT_NET_END_PROTOCOL, "a session message that is too long");
        return;
    }
    if (s->sess_len + n > s->sess_cap) {
        size_t cap = s->sess_cap != 0 ? s->sess_cap : 1024;
        uint8_t* b;

        while (cap < s->sess_len + n) {
            cap *= 2;
        }
        b = (uint8_t*)realloc(s->sess_buf, cap);
        if (b == NULL) {
            net_end(s, PORT_NET_END_ERROR, "out of memory for a session message");
            return;
        }
        s->sess_buf = b;
        s->sess_cap = cap;
    }
    if (n != 0) {
        memcpy(s->sess_buf + s->sess_len, m + 2, n);
        s->sess_len += n;
    }
    if (m[1] == 0) {
        size_t total = s->sess_len;

        s->sess_len = 0;
        if (total == 0) {
            net_end(s, PORT_NET_END_PROTOCOL, "an empty session message");
            return;
        }
        if (s->cb.on_session != NULL) {
            s->cb.on_session(s->sess_buf, total, s->cb.user);
        }
    }
}

int net_session_send(NetSession* s, const void* data, size_t len)
{
    const uint8_t* p = (const uint8_t*)data;
    uint8_t m[NET_MSG_MAX];
    const size_t piece = NET_MSG_MAX - 2;

    if (!s->secure || s->peer == NULL || len == 0 || len > PORT_NET_SESSION_MAX ||
        (s->state != PORT_NET_MEASURING && s->state != PORT_NET_READY && s->state != PORT_NET_LOCKSTEP)) {
        return -1;
    }
    while (len > 0) {
        size_t n = len < piece ? len : piece;

        m[0] = NET_M_SESSION;
        m[1] = (uint8_t)(len > n);
        memcpy(m + 2, p, n);
        if (net_send_msg(s, m, n + 2) != 0) {
            return -1;
        }
        p += n;
        len -= n;
    }
    return 0;
}

static void on_message(NetSession* s, const uint8_t* m, size_t len)
{
    switch (m[0]) {
    case NET_M_NAME: {
        size_t n = len - 1 < 32 ? len - 1 : 32;
        size_t i;

        memcpy(s->peer_name, m + 1, n);
        s->peer_name[n] = '\0';
        for (i = 0; i < n; i++) {
            if ((unsigned char)s->peer_name[i] < 0x20) {
                s->peer_name[i] = '?';
            }
        }
        printf("[net] the other player is \"%s\"\n", s->peer_name);
        break;
    }
    case NET_M_PING:
        if (len == 13) {
            send_ping(s, NET_M_PONG, net_get32(m + 1), net_get64(m + 5));
        }
        break;
    case NET_M_PONG:
        if (len == 13) {
            note_rtt(s, net_get64(m + 5), net_now_ns());
            s->pings_answered++;
        }
        break;
    case NET_M_READY:
        if (len == 2 && m[1] >= 1 && m[1] <= PORT_NET_MAX_DELAY) {
            s->peer_ready = 1;
            if (!s->is_host) {
                uint8_t r[2] = { NET_M_READY, m[1] };

                s->delay = m[1];
                net_send_msg(s, r, sizeof(r));
                s->sent_ready = 1;
            } else if (m[1] != s->delay) {
                net_end(s, PORT_NET_END_PROTOCOL, "the two sides disagree on the input delay");
                break;
            }
            if (s->state == PORT_NET_MEASURING) {
                printf("[net] ready: input delay %d ticks\n", s->delay);
                net_set_state(s, PORT_NET_READY);
            }
        } else {
            net_end(s, PORT_NET_END_PROTOCOL, "a malformed READY message");
        }
        break;
    case NET_M_START:
        if (s->is_host || s->state != PORT_NET_READY || len != 1) {
            net_end(s, PORT_NET_END_PROTOCOL, "an unexpected START message");
            break;
        }
        net_ls_begin(s);
        net_set_state(s, PORT_NET_LOCKSTEP);
        break;
    case NET_M_INPUT:
    case NET_M_HASH:
        net_ls_on_msg(s, m, len);
        break;
    case NET_M_SESSION:
        on_session_piece(s, m, len);
        break;
    case NET_M_BYE: {
        char text[120];

        if (len == 6 && m[1] == 1) {
            net_ls_on_desync_bye(s, net_get32(m + 2)); /* the other side found the hashes different first */
            break;
        }
        if (len == 6 && s->ls_active && net_get32(m + 2) > s->tick) {
            /* The other side stopped after running ticks up to this one (its frame limit, its window closed): its inputs for them
             * are all here (they came before the goodbye), so this side runs them too and ends there (net_ls_ready). */
            s->peer_leaving = 1;
            s->peer_final_tick = net_get32(m + 2);
            break;
        }
        snprintf(text, sizeof(text), "%s left the game", s->peer_name[0] != '\0' ? s->peer_name : "the other player");
        net_end(s, PORT_NET_END_PEER_LEFT, text);
        break;
    }
    default:
        net_end(s, PORT_NET_END_PROTOCOL, "an unknown message");
        break;
    }
}

void net_on_frame(NetSession* s, const uint8_t* f, size_t len)
{
    if (len == 0 || s->state == PORT_NET_ENDED) {
        return;
    }
    if (f[0] == NET_F_SEALED) {
        uint8_t plain[NET_MSG_MAX];
        uint8_t nonce[24];
        size_t n;

        if (!s->secure || len < 1 + 8 + NET_MAC + 1 || len > 1 + 8 + NET_MAC + NET_MSG_MAX) {
            net_end(s, PORT_NET_END_PROTOCOL, "a sealed message out of place");
            return;
        }
        if (net_get64(f + 1) != s->ctr_rx) {
            net_end(s, PORT_NET_END_PROTOCOL, "a message was replayed or reordered");
            return;
        }
        n = len - (1 + 8 + NET_MAC);
        make_nonce(nonce, s->ctr_rx, 0);
        if (crypto_aead_unlock(plain, f + 1 + 8, s->key_rx, nonce, f, 1 + 8, f + 1 + 8 + NET_MAC, n) != 0) {
            net_end(s, PORT_NET_END_PROTOCOL, "a message failed its authentication (changed on the way)");
            return;
        }
        s->ctr_rx++;
        on_message(s, plain, n);
        return;
    }
    if (f[0] == NET_F_FAST) {
        /* the fast inputs: unreliable, so frames may be lost or come out of order; one older than the newest taken is dropped (no
         * replays), a changed one ends the session like any other */
        uint8_t plain[NET_MSG_MAX];
        uint8_t nonce[24];
        uint64_t ctr;
        size_t n;

        if (!s->secure || len < 1 + 8 + NET_MAC + 1 || len > 1 + 8 + NET_MAC + NET_MSG_MAX) {
            return; /* (one before this side finished the handshake: harmless, the reliable copy follows) */
        }
        ctr = net_get64(f + 1);
        if (s->fast_rx_any && ctr <= s->ctr_fast_rx) {
            return;
        }
        n = len - (1 + 8 + NET_MAC);
        make_nonce(nonce, ctr, 1);
        if (crypto_aead_unlock(plain, f + 1 + 8, s->key_rx, nonce, f, 1 + 8, f + 1 + 8 + NET_MAC, n) != 0) {
            net_end(s, PORT_NET_END_PROTOCOL, "a message failed its authentication (changed on the way)");
            return;
        }
        s->ctr_fast_rx = ctr;
        s->fast_rx_any = 1;
        if (plain[0] == NET_M_INPUTS) {
            net_ls_on_fast(s, plain, n);
        }
        return;
    }
    if (s->secure) {
        net_end(s, PORT_NET_END_PROTOCOL, "an unsealed message after the handshake");
        return;
    }
    switch (f[0]) {
    case NET_F_HOST_HELLO:
        if (!s->is_host && s->state == PORT_NET_HANDSHAKE) {
            guest_on_host_hello(s, f, len);
        }
        break;
    case NET_F_GUEST_HELLO:
        if (s->is_host && s->state == PORT_NET_HANDSHAKE) {
            host_on_guest_hello(s, f, len);
        }
        break;
    case NET_F_HOST_OK:
        if (!s->is_host && s->state == PORT_NET_HANDSHAKE) {
            guest_on_host_ok(s, f, len);
        }
        break;
    case NET_F_REJECT:
        if (!s->is_host) {
            char text[160];
            char why[121];
            size_t n = len - 1 < 120 ? len - 1 : 120;

            memcpy(why, f + 1, n);
            why[n] = '\0';
            snprintf(text, sizeof(text), "the host refused the connection: %s", why);
            net_end(s, PORT_NET_END_REFUSED, text);
        }
        break;
    default:
        break;
    }
}

/* Test only: latency and jitter in front of on_frame (the order is kept, as on ENet's reliable channel). */
static uint32_t sim_rand(NetSession* s)
{
    uint32_t x = s->sim_rng != 0 ? s->sim_rng : 0x9E3779B9u;

    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    s->sim_rng = x;
    return x;
}

static void receive_frame(NetSession* s, const uint8_t* f, size_t len)
{
    if (s->cfg.sim_latency_ms > 0 || s->cfg.sim_jitter_ms > 0) {
        /* one queue per stream: the order is kept on the reliable channel (as ENet keeps it), the fast inputs do not wait behind it */
        int q = len > 0 && f[0] == NET_F_FAST ? 1 : 0;
        uint64_t now = net_now_ns();
        uint64_t rel = now + (uint64_t)s->cfg.sim_latency_ms * 1000000ull;
        NetRx* e;

        if (s->rxq[q] == NULL) {
            s->rxq[q] = (NetRx*)calloc(NET_RX_QUEUE, sizeof(NetRx));
        }
        if (s->rxq[q] == NULL || s->rxq_count[q] == NET_RX_QUEUE || len > NET_FRAME_MAX) {
            net_end(s, PORT_NET_END_ERROR, "the simulated-latency queue overflowed");
            return;
        }
        if (s->cfg.sim_jitter_ms > 0) {
            rel += (uint64_t)(sim_rand(s) % (uint32_t)(s->cfg.sim_jitter_ms * 1000 + 1)) * 1000ull;
        }
        if (rel < s->rxq_last_release[q]) {
            rel = s->rxq_last_release[q];
        }
        s->rxq_last_release[q] = rel;
        e = &s->rxq[q][(s->rxq_head[q] + s->rxq_count[q]) % NET_RX_QUEUE];
        e->release_ns = rel;
        e->len = (uint16_t)len;
        memcpy(e->data, f, len);
        s->rxq_count[q]++;
        return;
    }
    net_on_frame(s, f, len);
}

/* `all`: every queued frame now (the connection ended: what arrived before the disconnect is handled before it). */
static void drain_rx_queue(NetSession* s, int all)
{
    uint64_t now = all ? UINT64_MAX : net_now_ns();
    int q;

    for (q = 0; q < 2; q++) {
        while (s->rxq_count[q] > 0 && s->rxq[q][s->rxq_head[q]].release_ns <= now && s->state != PORT_NET_ENDED) {
            NetRx* e = &s->rxq[q][s->rxq_head[q]];

            s->rxq_head[q] = (s->rxq_head[q] + 1) % NET_RX_QUEUE;
            s->rxq_count[q]--;
            net_on_frame(s, e->data, e->len);
        }
    }
}

/* ENet's hook for every received datagram: the test-only loss. */
static NetSession* g_intercept_session[4];

static int ENET_CALLBACK intercept_loss(ENetHost* host, ENetEvent* event)
{
    int i;

    (void)event;
    for (i = 0; i < 4; i++) {
        NetSession* s = g_intercept_session[i];

        if (s != NULL && s->host == host) {
            return (int)(sim_rand(s) % 100u) < s->cfg.sim_loss_pct ? 1 : 0;
        }
    }
    return 0;
}

static void install_intercept(NetSession* s)
{
    int i;

    if (s->cfg.sim_loss_pct <= 0) {
        return;
    }
    for (i = 0; i < 4; i++) {
        if (g_intercept_session[i] == NULL || g_intercept_session[i] == s) {
            g_intercept_session[i] = s;
            s->host->intercept = intercept_loss;
            return;
        }
    }
}

static void remove_intercept(NetSession* s)
{
    int i;

    for (i = 0; i < 4; i++) {
        if (g_intercept_session[i] == s) {
            g_intercept_session[i] = NULL;
        }
    }
}

/* ---- set-up ----------------------------------------------------------------------------------------------------------------- */

static void take_config(NetSession* s, const PortNetConfig* cfg, int is_host)
{
    if (cfg != NULL) {
        s->cfg = *cfg;
    }
    if (s->cfg.timeout_ms <= 0) s->cfg.timeout_ms = 10000;
    if (s->cfg.stall_notice_ms <= 0) s->cfg.stall_notice_ms = 500;
    if (s->cfg.stall_timeout_ms <= 0) s->cfg.stall_timeout_ms = 30000;
    if (s->cfg.sim_loss_pct > 90) s->cfg.sim_loss_pct = 90;
    copy_text(s->name, sizeof(s->name), cfg != NULL && cfg->name != NULL && cfg->name[0] != '\0' ? cfg->name : (is_host ? "Host" : "Guest"));
    copy_text(s->build, sizeof(s->build), cfg != NULL && cfg->build_id != NULL ? cfg->build_id : "unknown");
    s->cfg.name = NULL;
    s->cfg.code = NULL;
    s->cfg.build_id = NULL;
    s->cfg.bind_address = NULL;
    s->is_host = is_host;
    s->side = is_host ? 0 : 1;
    s->sim_rng = (uint32_t)net_now_ns() | 1u;
    s->end = PORT_NET_END_NONE;
    s->error[0] = '\0';
    s->peer_name[0] = '\0';
}

static void peer_timeouts(NetSession* s, ENetPeer* p)
{
    enet_peer_timeout(p, 0, (enet_uint32)s->cfg.timeout_ms, (enet_uint32)s->cfg.timeout_ms);
}

int net_session_host(NetSession* s, unsigned short port, const PortNetConfig* cfg, char* err, int errlen)
{
    ENetAddress a;

    if (s->state != PORT_NET_IDLE && s->state != PORT_NET_ENDED) {
        snprintf(err, (size_t)errlen, "a session is already running");
        return -1;
    }
    net_session_init(s);
    take_config(s, cfg, 1);
    if (cfg != NULL && cfg->code != NULL && cfg->code[0] != '\0') {
        normalise_code(s->code, sizeof(s->code), cfg->code);
    } else {
        port_net_new_code(s->code);
    }
    if (s->code[0] == '\0') {
        snprintf(err, (size_t)errlen, "the join code is empty");
        return -1;
    }
    if (enet_up() != 0) {
        snprintf(err, (size_t)errlen, "the network could not be started");
        return -1;
    }
    a.host = ENET_HOST_ANY;
    a.port = port;
    if (cfg != NULL && cfg->bind_address != NULL && cfg->bind_address[0] != '\0' && enet_address_set_host_ip(&a, cfg->bind_address) != 0) {
        snprintf(err, (size_t)errlen, "not an address to listen on: %s", cfg->bind_address);
        enet_down();
        return -1;
    }
    s->host = enet_host_create(&a, 2, 2, 0, 0); /* two peer slots: the second one is there to say "busy" */
    if (s->host == NULL) {
        snprintf(err, (size_t)errlen, "port %u could not be opened (in use?)", (unsigned)port);
        enet_down();
        return -1;
    }
    install_intercept(s);
    if (net_system_random(s->salt, sizeof(s->salt)) != 0 || new_keypair(s) != 0 || derive_code_key(s) != 0) {
        close_host(s);
        snprintf(err, (size_t)errlen, "no random source or memory for the key exchange");
        return -1;
    }
    net_set_state(s, PORT_NET_LISTENING);
    printf("[net] hosting on %s:%u, join code %s\n", cfg != NULL && cfg->bind_address != NULL ? cfg->bind_address : "*", (unsigned)port, s->code);
    return 0;
}

int net_session_join(NetSession* s, const char* address_port, const PortNetConfig* cfg, char* err, int errlen)
{
    ENetAddress a;
    char host[128];
    const char* colon;
    size_t n;
    long port = PORT_NET_DEFAULT_PORT;

    if (s->state != PORT_NET_IDLE && s->state != PORT_NET_ENDED) {
        snprintf(err, (size_t)errlen, "a session is already running");
        return -1;
    }
    net_session_init(s);
    take_config(s, cfg, 0);
    if (cfg == NULL || cfg->code == NULL || cfg->code[0] == '\0') {
        snprintf(err, (size_t)errlen, "a join code is needed");
        return -1;
    }
    normalise_code(s->code, sizeof(s->code), cfg->code);
    colon = strrchr(address_port, ':');
    n = colon != NULL ? (size_t)(colon - address_port) : strlen(address_port);
    if (n == 0 || n >= sizeof(host)) {
        snprintf(err, (size_t)errlen, "not an address: %s", address_port);
        return -1;
    }
    memcpy(host, address_port, n);
    host[n] = '\0';
    if (colon != NULL) {
        port = strtol(colon + 1, NULL, 10);
        if (port <= 0 || port > 65535) {
            snprintf(err, (size_t)errlen, "not a port: %s", colon + 1);
            return -1;
        }
    }
    if (enet_up() != 0) {
        snprintf(err, (size_t)errlen, "the network could not be started");
        return -1;
    }
    if (enet_address_set_host(&a, host) != 0) {
        snprintf(err, (size_t)errlen, "the address %s could not be found", host);
        enet_down();
        return -1;
    }
    a.port = (enet_uint16)port;
    s->host = enet_host_create(NULL, 1, 2, 0, 0);
    if (s->host == NULL) {
        snprintf(err, (size_t)errlen, "no network socket could be opened");
        enet_down();
        return -1;
    }
    install_intercept(s);
    s->peer = enet_host_connect(s->host, &a, 2, 0); /* channel 0 reliable and ordered, channel 1 the fast inputs */
    if (s->peer == NULL) {
        close_host(s);
        snprintf(err, (size_t)errlen, "the connection could not be started");
        return -1;
    }
    peer_timeouts(s, s->peer);
    s->connect_deadline_ns = net_now_ns() + (uint64_t)s->cfg.timeout_ms * 1000000ull;
    net_set_state(s, PORT_NET_CONNECTING);
    printf("[net] connecting to %s:%ld\n", host, port);
    return 0;
}

/* ---- the service loop ------------------------------------------------------------------------------------------------------- */

static void on_connect(NetSession* s, ENetPeer* p)
{
    if (s->is_host) {
        if (s->peer != NULL && s->peer != p) {
            ENetPeer* keep = s->peer;

            s->peer = p; /* send_frame sends to s->peer */
            send_reject(s, "another guest is already connected");
            enet_peer_disconnect_later(p, 0);
            s->peer = keep;
            return;
        }
        s->peer = p;
        peer_timeouts(s, p);
        net_set_state(s, PORT_NET_HANDSHAKE);
        host_send_hello(s);
        return;
    }
    net_set_state(s, PORT_NET_HANDSHAKE);
}

static void on_disconnect(NetSession* s, ENetPeer* p)
{
    char text[160];

    if (p != s->peer) {
        return; /* a refused second guest */
    }
    drain_rx_queue(s, 1); /* the simulated latency must not reorder the last messages after the disconnect */
    s->peer = NULL;
    if (s->state == PORT_NET_ENDED || s->peer_leaving) {
        return; /* (leaving: the lockstep runs the ticks the other side still sent, then ends, net_ls_ready) */
    }
    if (s->is_host && !s->secure) {
        /* a guest that did not get through the handshake: wait for the next one */
        s->ctr_rx = s->ctr_tx = 0;
        net_set_state(s, PORT_NET_LISTENING);
        return;
    }
    if (s->state == PORT_NET_CONNECTING) {
        snprintf(text, sizeof(text), "no answer from the host (wrong address or port, or the port is not open)");
    } else {
        snprintf(text, sizeof(text), "the connection to %s was lost", s->peer_name[0] != '\0' ? s->peer_name : "the other player");
    }
    net_end(s, PORT_NET_END_DISCONNECT, text);
}

static void run_timers(NetSession* s)
{
    uint64_t now = net_now_ns();

    if ((s->state == PORT_NET_HANDSHAKE || s->state == PORT_NET_MEASURING) && now - s->state_since_ns > HANDSHAKE_LIMIT_NS) {
        if (s->is_host && s->state == PORT_NET_HANDSHAKE && s->peer != NULL) {
            enet_peer_disconnect_later(s->peer, 0); /* a guest that never answered: back to listening when it is gone */
        } else {
            net_end(s, PORT_NET_END_DISCONNECT, "the connection was set up but the other side stopped answering");
        }
        return;
    }
    if (!s->secure || s->state == PORT_NET_ENDED) {
        return;
    }
    if (now >= s->next_ping_ns) {
        send_ping(s, NET_M_PING, ++s->ping_seq, now);
        s->next_ping_ns = now + (s->state == PORT_NET_MEASURING ? MEASURE_PING_NS : IDLE_PING_NS);
    }
    if (s->is_host && s->state == PORT_NET_MEASURING && !s->sent_ready && now - s->state_since_ns >= MEASURE_MIN_NS &&
        (clean_count(s) >= MEASURE_PONGS || now - s->state_since_ns >= MEASURE_MAX_NS)) {
        double rtt, jit;
        uint8_t r[2];
        int i;

        rtt_stats(s, &rtt, &jit);
        s->delay = s->cfg.delay >= 1 && s->cfg.delay <= PORT_NET_MAX_DELAY ? s->cfg.delay : port_net_delay_for(rtt, jit);
        printf("[net] round-trip %.2f ms, jitter %.2f ms: input delay %d ticks%s (samples", rtt, jit, s->delay, s->cfg.delay > 0 ? ", set" : "");
        for (i = 0; i < s->rtt_n; i++) {
            printf(" %.0f", s->rtt[((s->rtt_n < NET_PINGS ? 0 : s->rtt_at) + i) % NET_PINGS]);
        }
        printf(")\n");
        r[0] = NET_M_READY;
        r[1] = (uint8_t)s->delay;
        net_send_msg(s, r, sizeof(r));
        s->sent_ready = 1;
    }
}

void net_session_poll(NetSession* s)
{
    ENetEvent ev;
    int guard = 0;

    if (s->host == NULL) {
        return;
    }
    while (guard++ < 256 && s->host != NULL && enet_host_service(s->host, &ev, 0) > 0) {
        switch (ev.type) {
        case ENET_EVENT_TYPE_CONNECT:
            on_connect(s, ev.peer);
            break;
        case ENET_EVENT_TYPE_DISCONNECT:
            on_disconnect(s, ev.peer);
            break;
        case ENET_EVENT_TYPE_RECEIVE:
            if (ev.peer == s->peer) {
                receive_frame(s, ev.packet->data, ev.packet->dataLength);
            }
            enet_packet_destroy(ev.packet);
            break;
        default:
            break;
        }
    }
    if (s->host == NULL) {
        return;
    }
    drain_rx_queue(s, 0);
    run_timers(s);
    if (s->state == PORT_NET_CONNECTING && net_now_ns() > s->connect_deadline_ns + 2000000000ull) {
        net_end(s, PORT_NET_END_DISCONNECT, "no answer from the host (wrong address or port, or the port is not open)");
    }
}

void net_session_cancel(NetSession* s)
{
    if (s->host == NULL) {
        if (s->state != PORT_NET_IDLE && s->state != PORT_NET_ENDED) {
            net_end(s, PORT_NET_END_CANCELLED, "cancelled");
        }
        return;
    }
    if (s->state != PORT_NET_ENDED && s->secure && s->peer != NULL) {
        uint8_t bye[6] = { NET_M_BYE, 0 }; /* reason 0: left; then the ticks this side ran (the other side may run up to there) */

        net_put32(bye + 2, s->ls_active ? s->tick : 0);
        net_send_msg(s, bye, sizeof(bye));
    }
    net_end(s, PORT_NET_END_CANCELLED, "cancelled");
    /* give the goodbye and the disconnect a moment to leave */
    {
        uint64_t until = net_now_ns() + 100000000ull;
        ENetEvent ev;

        while (s->host != NULL && s->peer != NULL && net_now_ns() < until) {
            if (enet_host_service(s->host, &ev, 5) > 0) {
                if (ev.type == ENET_EVENT_TYPE_DISCONNECT && ev.peer == s->peer) {
                    s->peer = NULL;
                } else if (ev.type == ENET_EVENT_TYPE_RECEIVE) {
                    enet_packet_destroy(ev.packet);
                }
            }
        }
    }
    net_session_free(s);
}

void net_session_free(NetSession* s)
{
    remove_intercept(s);
    close_host(s);
    wipe_secrets(s);
    free(s->rxq[0]);
    free(s->rxq[1]);
    s->rxq[0] = s->rxq[1] = NULL;
    s->rxq_count[0] = s->rxq_count[1] = 0;
    free(s->sess_buf);
    s->sess_buf = NULL;
    s->sess_len = s->sess_cap = 0;
}

void net_session_status(const NetSession* s, PortNetStatus* out)
{
    memset(out, 0, sizeof(*out));
    out->state = s->state;
    out->end = s->end;
    out->is_host = s->is_host;
    copy_text(out->code, sizeof(out->code), s->code);
    copy_text(out->peer_name, sizeof(out->peer_name), s->peer_name);
    copy_text(out->error, sizeof(out->error), s->error);
    rtt_stats(s, &out->rtt_ms, &out->jitter_ms);
    out->delay = s->delay;
    out->tick = s->tick;
    out->stalls = s->stalls;
    out->stalled_ms_total = s->stalled_ns_total / 1000000ull;
    out->hash_checks = s->hash_checks;
    out->desync_tick = s->desync_tick;
    if (s->wait_start_ns != 0) {
        uint64_t w = (net_now_ns() - s->wait_start_ns) / 1000000ull;

        out->stall_ms = (uint32_t)w;
        if (w >= (uint64_t)s->cfg.stall_notice_ms) {
            snprintf(out->waiting, sizeof(out->waiting), "Waiting for %s\xE2\x80\xA6", s->peer_name[0] != '\0' ? s->peer_name : "the other player");
        }
    }
    out->bytes_sent = s->tot_sent;
    out->bytes_received = s->tot_received;
    out->packets_sent = s->tot_psent;
    out->packets_received = s->tot_preceived;
    if (s->host != NULL) {
        out->bytes_sent += s->host->totalSentData;
        out->bytes_received += s->host->totalReceivedData;
        out->packets_sent += s->host->totalSentPackets;
        out->packets_received += s->host->totalReceivedPackets;
    }
}

/* ---- the public API on the one global session -------------------------------------------------------------------------------- */

static NetSession g_net;

NetSession* net_global(void)
{
    return &g_net;
}

int port_net_host(unsigned short port, const PortNetConfig* cfg, char* err, int errlen)
{
    PortNetCallbacks cb = g_net.cb;
    uint64_t (*hash_fn)(void) = g_net.hash_fn;
    int r;

    r = net_session_host(&g_net, port, cfg, err, errlen);
    g_net.cb = cb;
    g_net.hash_fn = hash_fn;
    return r;
}

int port_net_join(const char* address_port, const PortNetConfig* cfg, char* err, int errlen)
{
    PortNetCallbacks cb = g_net.cb;
    uint64_t (*hash_fn)(void) = g_net.hash_fn;
    int r;

    r = net_session_join(&g_net, address_port, cfg, err, errlen);
    g_net.cb = cb;
    g_net.hash_fn = hash_fn;
    return r;
}

void port_net_cancel(void)
{
    net_session_cancel(&g_net);
}

void port_net_reset(void)
{
    PortNetCallbacks cb = g_net.cb;
    uint64_t (*hash_fn)(void) = g_net.hash_fn;

    net_session_cancel(&g_net);
    net_session_free(&g_net);
    net_session_init(&g_net);
    g_net.cb = cb;
    g_net.hash_fn = hash_fn;
}

void port_net_poll(void)
{
    net_session_poll(&g_net);
}

int port_net_wait_for(PortNetState target, int timeout_ms, int (*pump)(void))
{
    uint64_t until = net_now_ns() + (uint64_t)timeout_ms * 1000000ull;
    uint64_t next_pump = 0;

    while (g_net.state != target && g_net.state != PORT_NET_ENDED && g_net.state != PORT_NET_IDLE) {
        uint64_t now = net_now_ns();

        if (timeout_ms > 0 && now >= until) {
            return 0;
        }
        net_session_poll(&g_net);
        if (pump != NULL && now >= next_pump) {
            if (!pump()) {
                return 0;
            }
            next_pump = now + 16000000ull;
        }
        port_sleep_until_ns(net_now_ns() + 1000000ull);
    }
    return g_net.state == target;
}

PortNetState port_net_state(void)
{
    return g_net.state;
}

void port_net_get_status(PortNetStatus* out)
{
    net_session_status(&g_net, out);
}

void port_net_set_callbacks(const PortNetCallbacks* cb)
{
    if (cb != NULL) {
        g_net.cb = *cb;
    } else {
        memset(&g_net.cb, 0, sizeof(g_net.cb));
    }
}

void port_net_set_hash_fn(uint64_t (*fn)(void))
{
    g_net.hash_fn = fn;
}

int net_session_start(NetSession* s)
{
    uint8_t m[1] = { NET_M_START };

    if (!s->is_host || s->state != PORT_NET_READY) {
        return -1;
    }
    if (net_send_msg(s, m, sizeof(m)) != 0) {
        return -1;
    }
    net_ls_begin(s);
    net_set_state(s, PORT_NET_LOCKSTEP);
    return 0;
}

int port_net_lockstep_start(void)
{
    return net_session_start(&g_net);
}

int port_net_lockstep_active(void)
{
    return g_net.ls_active;
}

int port_net_lockstep_ready(void)
{
    return net_ls_ready(&g_net);
}

int port_net_session_send(const void* data, size_t len)
{
    return net_session_send(&g_net, data, len);
}

void port_net_lockstep_hold(uint32_t tick)
{
    g_net.hold_on = 1;
    g_net.hold_tick = tick;
}

void port_net_lockstep_release(void)
{
    g_net.hold_on = 0;
}

void port_net_lockstep_exchange(const PortNetPad* local, PortNetPad out[2])
{
    net_ls_exchange(&g_net, local, out);
}

void port_net_lockstep_tick_end(void)
{
    net_ls_tick_end(&g_net);
}

void port_net_lockstep_note_wait(void)
{
    net_ls_note_wait(&g_net);
}

void port_net_lockstep_note_resume(void)
{
    net_ls_note_resume(&g_net);
}

int port_net_write_report(const char* path)
{
    return net_ls_write_report(&g_net, path);
}
