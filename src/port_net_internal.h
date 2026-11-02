/*
 * Internals of the network layer (port_net.c, port_net_lockstep.c, port_net_selftest.c). Not for other callers: use port_net.h.
 * A NetSession is one end of a connection; the public API drives the one global session, the self test drives two in one process.
 */
#ifndef PORT_NET_INTERNAL_H
#define PORT_NET_INTERNAL_H

#include "port_net.h"

#include <enet/enet.h>

#define NET_KEY 32
#define NET_SALT 16
#define NET_MAC 16
#define NET_PROOF 32
#define NET_RING 64        /* lockstep input ring per side (more than 2 * PORT_NET_MAX_DELAY) */
#define NET_HASH_RING 16   /* hashes kept per side for the comparison */
#define NET_RX_QUEUE 512   /* simulated-latency queue */
#define NET_MSG_MAX 256    /* largest plain message */
#define NET_PINGS 32       /* round-trip samples kept (the median of these is the round-trip time) */

/* Frame kinds (byte 0 of every ENet packet). */
enum {
    NET_F_HOST_HELLO = 0x01, /* clear: magic, version, build, salt, host public key */
    NET_F_GUEST_HELLO = 0x02, /* clear: magic, version, build, guest public key, the guest's proof */
    NET_F_HOST_OK = 0x03,    /* clear: the host's proof */
    NET_F_REJECT = 0x04,     /* clear: why the handshake was refused */
    NET_F_SEALED = 0x10,     /* counter (8, little-endian), MAC (16), cipher text */
    NET_F_FAST = 0x11,       /* the same, on the unreliable channel 1 with its own counter: the fast copy of the inputs */
};

/* Message types (byte 0 of a sealed frame's plain text). */
enum {
    NET_M_NAME = 0x20,
    NET_M_PING = 0x21,
    NET_M_PONG = 0x22,
    NET_M_READY = 0x23, /* host -> guest: the chosen delay; the guest answers READY too */
    NET_M_START = 0x24, /* host -> guest: the lockstep starts at the next tick */
    NET_M_INPUT = 0x25,
    NET_M_HASH = 0x26,
    NET_M_BYE = 0x27,
    NET_M_INPUTS = 0x28, /* fast: first tick (4), count (1), count pads: the sender's last inputs, again in every tick */
    NET_M_SESSION = 0x29, /* a piece of a session message: more (1: another piece follows), the bytes (protocol 2, lane OV4) */
};

typedef struct NetRx {
    uint64_t release_ns;
    uint16_t len;
    uint8_t data[NET_MSG_MAX];
} NetRx;

typedef struct NetHist {
    uint32_t tick;
    PortNetPad pad[2];
} NetHist;

typedef struct NetHash {
    uint32_t tick; /* UINT32_MAX = empty */
    uint64_t hash;
} NetHash;

typedef struct NetSession {
    PortNetConfig cfg;
    char name[33];
    char build[65];
    PortNetCallbacks cb;
    uint64_t (*hash_fn)(void);

    PortNetState state;
    PortNetEnd end;
    char error[160];
    int is_host;
    char code[33];
    char peer_name[33];

    ENetHost* host;
    uint64_t tot_sent, tot_received; /* traffic of hosts already closed */
    uint32_t tot_psent, tot_preceived;
    ENetPeer* peer;
    uint64_t state_since_ns;
    uint64_t connect_deadline_ns;

    /* handshake */
    uint8_t salt[NET_SALT];
    uint8_t code_key[NET_KEY]; /* Argon2i(code, salt) */
    int code_key_ready;
    uint8_t my_sk[32], my_pk[32];
    uint8_t transcript[NET_KEY]; /* BLAKE2b of the two hello frames */
    uint8_t host_hello[160];
    size_t host_hello_len;

    /* the sealed channel */
    int secure;
    uint8_t key_tx[NET_KEY], key_rx[NET_KEY];
    uint64_t ctr_tx, ctr_rx;
    uint64_t ctr_fast_tx, ctr_fast_rx; /* the fast inputs' own counters (the newest taken) */
    int fast_rx_any;
    int hold_flush; /* the next reliable send is not flushed yet (the fast copy follows at once) */

    /* round-trip time */
    uint32_t ping_seq;
    uint64_t next_ping_ns;
    double rtt[NET_PINGS];
    uint64_t rtt_sent[NET_PINGS], rtt_recv[NET_PINGS]; /* when each sampled ping left and its answer came back */
    int rtt_n, rtt_at;
    int pings_answered;
    int peer_ready; /* the peer sent READY */
    int sent_ready;
    int delay;

    /* simulated latency, jitter and loss (test only) */
    NetRx* rxq[2]; /* [0] the reliable channel, [1] the fast inputs */
    int rxq_head[2], rxq_count[2];
    uint64_t rxq_last_release[2];
    uint32_t sim_rng;

    /* lockstep */
    int ls_active;
    int side;             /* 0 host, 1 guest */
    uint32_t tick;        /* the next tick to run */
    int exchanged;        /* port_net_lockstep_exchange ran for `tick` */
    PortNetPad cur[2];
    PortNetPad ring[2][NET_RING];
    uint32_t ring_tick[2][NET_RING];
    uint32_t remote_next;   /* the next input tick expected from the peer */
    int peer_leaving;        /* the peer said goodbye after running ticks up to peer_final_tick (exclusive) */
    uint32_t peer_final_tick;
    NetHash my_hash[NET_HASH_RING], peer_hash[NET_HASH_RING];
    uint32_t hash_checks;
    uint32_t desync_tick;
    NetHist hist[PORT_NET_HISTORY_TICKS];
    NetHash hist_hash[PORT_NET_HISTORY_TICKS / PORT_NET_HASH_INTERVAL + 2][2];
    uint64_t wait_start_ns; /* 0 = not waiting */
    int wait_noticed, wait_timed_out;
    uint32_t stalls;
    uint64_t stalled_ns_total;

    /* session messages (NET_M_SESSION): the one being put together */
    uint8_t* sess_buf;
    size_t sess_len, sess_cap;
    /* the round-start hold (port_net_lockstep_hold) */
    int hold_on;
    uint32_t hold_tick;
} NetSession;

/* port_net.c */
void net_session_init(NetSession* s);
int net_session_host(NetSession* s, unsigned short port, const PortNetConfig* cfg, char* err, int errlen);
int net_session_join(NetSession* s, const char* address_port, const PortNetConfig* cfg, char* err, int errlen);
void net_session_poll(NetSession* s);
void net_session_cancel(NetSession* s);
void net_session_free(NetSession* s);
void net_session_status(const NetSession* s, PortNetStatus* out);
int net_send_msg(NetSession* s, const uint8_t* msg, size_t len);
int net_send_fast(NetSession* s, const uint8_t* msg, size_t len); /* unreliable, channel 1 */
void net_end(NetSession* s, PortNetEnd end, const char* text);
void net_set_state(NetSession* s, PortNetState st);
uint64_t net_now_ns(void);
int net_system_random(void* out, size_t n);
void net_put32(uint8_t* p, uint32_t v);
uint32_t net_get32(const uint8_t* p);
void net_put64(uint8_t* p, uint64_t v);
uint64_t net_get64(const uint8_t* p);
int net_session_start(NetSession* s);
int net_session_send(NetSession* s, const void* data, size_t len); /* port_net_session_send on a given session (the self test) */
#define NET_FRAME_MAX (1 + 8 + NET_MAC + NET_MSG_MAX)
/* Seals `msg` into `frame` (NET_FRAME_MAX bytes) with the next send counter; returns the frame length (0 = not secure). */
size_t net_seal(NetSession* s, const uint8_t* msg, size_t len, uint8_t* frame);
/* One received frame, as if it came from ENet (the self test feeds replays and edits through it). */
void net_on_frame(NetSession* s, const uint8_t* f, size_t len);

/* port_net_lockstep.c */
void net_ls_begin(NetSession* s);
int net_ls_ready(NetSession* s);
void net_ls_exchange(NetSession* s, const PortNetPad* local, PortNetPad out[2]);
void net_ls_tick_end(NetSession* s);
void net_ls_on_msg(NetSession* s, const uint8_t* msg, size_t len);
void net_ls_on_fast(NetSession* s, const uint8_t* msg, size_t len);
void net_ls_note_wait(NetSession* s);
void net_ls_on_desync_bye(NetSession* s, uint32_t tick);
void net_ls_note_resume(NetSession* s);
int net_ls_write_report(const NetSession* s, const char* path);
#define NET_PAD_BYTES 12
#define NET_FAST_INPUTS 8 /* pads in each fast INPUTS message: this tick's and the 7 before */
void net_pad_pack(uint8_t* p, const PortNetPad* pad);
void net_pad_unpack(PortNetPad* pad, const uint8_t* p);

/* the global session (port_net.c), for the public API */
NetSession* net_global(void);

#endif
