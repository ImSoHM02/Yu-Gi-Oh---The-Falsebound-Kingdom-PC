/*
 * The network layer of online versus (docs/netcore.md): one host and one guest over ENet (UDP), a join code that
 * authenticates an X25519 key exchange, every message after it sealed with XChaCha20-Poly1305 (Monocypher), and the per-tick
 * input lockstep (docs/multiplayer-plan.md section 2).
 *
 * Plain C with plain types: no game header, no decomp prelude. The game side (the pad hook under port_PADRead, the stall path of
 * port_loop.c, the default state hash, the --net-* test hooks) is port_net_game.c. Everything runs on the main thread; nothing
 * here blocks except port_net_wait_for (the test hooks' connect).
 *
 * Flow for a caller (an ImGui tab, or the test hooks):
 *   port_net_host(&cfg, err) or port_net_join("1.2.3.4:7777", &cfg, err)
 *   every frame: port_net_poll(); port_net_get_status(&st)       (st.state goes LISTENING/CONNECTING -> HANDSHAKE -> MEASURING -> READY)
 *   host, when READY: port_net_lockstep_start()                   (the guest follows when the START message arrives)
 *   every game tick while port_net_lockstep_active(): the game side calls port_net_lockstep_ready / _exchange / _tick_end
 *   port_net_cancel() at any time (says goodbye to the peer, closes the socket).
 */
#ifndef PORT_NET_H
#define PORT_NET_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PORT_NET_PROTOCOL_VERSION 2 /* 2: the session messages (NET_M_SESSION) */
#define PORT_NET_SESSION_MAX (4u << 20) /* the longest session message (a detailed versus manifest at most) */
#define PORT_NET_DEFAULT_PORT 7777
#define PORT_NET_MAX_DELAY 8     /* ticks */
#define PORT_NET_DEFAULT_DELAY 3 /* ticks, when no round-trip time could be measured */
#define PORT_NET_HASH_INTERVAL 30 /* ticks between two state hash checks (one second) */
#define PORT_NET_HISTORY_TICKS 300 /* the inputs and hashes kept for a report: the last 10 seconds */
#define PORT_NET_CODE_LEN 8

typedef enum PortNetState {
    PORT_NET_IDLE = 0,   /* nothing running */
    PORT_NET_LISTENING,  /* host: waiting for the guest */
    PORT_NET_CONNECTING, /* guest: the UDP connection is being set up */
    PORT_NET_HANDSHAKE,  /* versions, the join code, the key exchange */
    PORT_NET_MEASURING,  /* secure; the round-trip time is measured and the input delay chosen */
    PORT_NET_READY,      /* both sides ready: the host may start the lockstep */
    PORT_NET_LOCKSTEP,   /* the game runs in lockstep */
    PORT_NET_ENDED,      /* the session ended (see status.end and status.error) */
} PortNetState;

typedef enum PortNetEnd {
    PORT_NET_END_NONE = 0,
    PORT_NET_END_CANCELLED,  /* this side called port_net_cancel */
    PORT_NET_END_PEER_LEFT,  /* the other side said goodbye */
    PORT_NET_END_DISCONNECT, /* the connection timed out or broke */
    PORT_NET_END_REFUSED,    /* the handshake failed: version, build, join code, a second guest */
    PORT_NET_END_DESYNC,     /* the state hashes differed */
    PORT_NET_END_PROTOCOL,   /* a message the protocol does not allow (or one that failed to open) */
    PORT_NET_END_ERROR,      /* a local error (socket, address) */
} PortNetEnd;

/* One player's pad for one tick: the fields of PADStatus that the game reads (the network carries exactly these). */
typedef struct PortNetPad {
    uint16_t button;
    int8_t stick_x, stick_y, sub_x, sub_y;
    uint8_t trig_l, trig_r, analog_a, analog_b;
    int8_t err;    /* PAD_ERR_NONE (0) or PAD_ERR_NO_CONTROLLER (-1) */
    uint8_t clamp; /* port_input.h PORT_SDK_CLAMP_* bits of the sender's read (which stick clamp the sticks take) */
} PortNetPad;

typedef struct PortNetConfig {
    const char* name;         /* this player's name, shown to the other side (default "Host" / "Guest") */
    const char* code;         /* the join code (host: NULL = a new random one, see port_net_get_status) */
    const char* build_id;     /* must be equal on both sides (the program's version string) */
    const char* bind_address; /* host: the interface to listen on; NULL = all interfaces. Tests: "127.0.0.1" */
    int delay;                /* input delay in ticks, 1..8; 0 = chosen from the measured round-trip time */
    int timeout_ms;           /* no packet acknowledged for this long = disconnected (default 10000) */
    int stall_notice_ms;      /* a lockstep wait this long shows "Waiting for <name>..." (default 500) */
    int stall_timeout_ms;     /* a lockstep wait this long calls on_stall_timeout (default 30000) */
    /* test only: added to every message this side receives (sim_latency_ms + 0..sim_jitter_ms, order kept), and the share of incoming
     * UDP datagrams dropped below ENet (ENet sends them again). Also from PORT_NET_SIM="lat=80,jitter=20,loss=5". */
    int sim_latency_ms;
    int sim_jitter_ms;
    int sim_loss_pct;
} PortNetConfig;

typedef struct PortNetStatus {
    PortNetState state;
    PortNetEnd end;
    int is_host;
    char code[33];       /* the join code in force (host: show it to the guest) */
    char peer_name[33];  /* the other player's name, once known */
    char error[160];     /* why the session ended, in words ("" while it runs) */
    char waiting[80];    /* "Waiting for <name>..." while a lockstep wait is longer than the notice time, else "" */
    double rtt_ms;       /* round-trip time (mean of the recent pings) */
    double jitter_ms;    /* its mean deviation */
    int delay;           /* the input delay in force (ticks) */
    uint32_t tick;       /* the next lockstep tick to run */
    uint32_t stall_ms;   /* how long the current lockstep wait has lasted (0 = not waiting) */
    uint32_t stalls;     /* lockstep waits so far */
    uint64_t stalled_ms_total;
    uint32_t hash_checks; /* state hashes compared and equal */
    uint64_t bytes_sent, bytes_received;     /* UDP payload bytes (ENet's counters) */
    uint32_t packets_sent, packets_received; /* UDP datagrams */
    uint32_t desync_tick; /* the tick whose hashes differed (end == PORT_NET_END_DESYNC) */
} PortNetStatus;

/* Calls from the network layer to whoever runs the session. Any of them may be NULL. They run inside port_net_poll or the lockstep
 * calls, on the main thread. The rules (forfeit the round or the series) are the session's. */
typedef struct PortNetCallbacks {
    void (*on_state)(PortNetState state, void* user);
    void (*on_ended)(PortNetEnd end, const char* text, void* user); /* the session ended (lockstep is off from here on) */
    void (*on_desync)(uint32_t tick, uint64_t mine, uint64_t theirs, void* user); /* before on_ended(PORT_NET_END_DESYNC) */
    void (*on_stall_notice)(uint32_t tick, void* user);  /* a wait passed stall_notice_ms */
    void (*on_stall_timeout)(uint32_t tick, uint32_t waited_ms, void* user); /* a wait passed stall_timeout_ms (it keeps waiting) */
    void* user;
    /* a whole session message of the other side (port_net_session_send; the lobby's rules, picks, round starts...). `data` is valid only
     * during the call. Added with the session messages (keep it last: callers memset the struct). */
    void (*on_session)(const uint8_t* data, size_t len, void* user);
} PortNetCallbacks;

/* Fills `cfg` with the defaults (names, timeouts, delay 0 = from the round-trip time) and PORT_NET_SIM. */
void port_net_config_defaults(PortNetConfig* cfg);

/* A new join code: PORT_NET_CODE_LEN letters from a 32-letter alphabet (no I, O, 0 or 1), from the system's random source. */
void port_net_new_code(char out[PORT_NET_CODE_LEN + 1]);

/* Starts hosting on `port` (bind_address of cfg). 0 on success, -1 with a message in err. */
int port_net_host(unsigned short port, const PortNetConfig* cfg, char* err, int errlen);
/* Connects to "address:port" (an IPv4 address or a host name). 0 on success (the connection goes on in port_net_poll). */
int port_net_join(const char* address_port, const PortNetConfig* cfg, char* err, int errlen);
/* Ends the session: a goodbye to the peer when connected, then the socket is closed. The state becomes ENDED (CANCELLED). */
void port_net_cancel(void);
/* Back to IDLE after an ended session (the status is cleared). */
void port_net_reset(void);

/* Services the connection: receives, answers pings, runs the timers. Cheap; call it every frame and while waiting. */
void port_net_poll(void);
/* Blocks (polling, `pump` called every 16 ms so a window stays responsive; it returns 0 to give up) until the state is `target`
 * (READY, or LOCKSTEP for a guest waiting for the host's start), the session ended or `timeout_ms` passed (0 = no limit).
 * Returns 1 when the state was reached. */
int port_net_wait_for(PortNetState target, int timeout_ms, int (*pump)(void));

PortNetState port_net_state(void);
void port_net_get_status(PortNetStatus* out);
const char* port_net_state_name(PortNetState s);
void port_net_set_callbacks(const PortNetCallbacks* cb);

/* ---- lockstep --------------------------------------------------------------------------------------------------------------- */

/* Host, in state READY: tells the guest to start and starts at this side's next tick. 0 on success. The guest starts at its next tick
 * after the START message (port_net_poll). Both number the ticks from 0 there: what the game state is at that point is the session's
 * business (both PCs must be at the same point of the same history, docs/multiplayer-plan.md "Round start"). */
int port_net_lockstep_start(void);
int port_net_lockstep_active(void);
/* 1 when both players' input for the next tick is here (the tick may run); 0 = wait (poll and ask again). */
int port_net_lockstep_ready(void);
/* Called once per tick from the pad read: `local` is this PC's own pad, which is sent for tick + delay; `out` receives the pads the
 * tick runs with, [0] the host's and [1] the guest's. A second call in the same tick returns the same pads and sends nothing. */
void port_net_lockstep_exchange(const PortNetPad* local, PortNetPad out[2]);
/* After the tick ran: the state hash every PORT_NET_HASH_INTERVAL ticks (taken through the hash callback), then the next tick. */
void port_net_lockstep_tick_end(void);
/* The state hash of the moment, for the desync check. The default (NULL) hashes nothing and the check is skipped. the versus session's
 * port_state_hash.c plugs in here. */
void port_net_set_hash_fn(uint64_t (*fn)(void));
/* Called by the stall path while it waits (port_net_lockstep_ready returned 0): runs the wait timer, the notice and the timeout. */
void port_net_lockstep_note_wait(void);
/* The wait ended (the tick runs). */
void port_net_lockstep_note_resume(void);
/* The last PORT_NET_HISTORY_TICKS ticks of both inputs and the hashes as text (a desync report). Returns 0 on success. */
int port_net_write_report(const char* path);

/* ---- session messages and the round-start hold (docs/versus-online.md) ----------------------------------------------- */

/* Sends one session message (any bytes, up to PORT_NET_SESSION_MAX) on the reliable channel, split into sealed NET_M_SESSION frames;
 * the other side's on_session callback gets it whole, in order with every other message. Allowed once the handshake is done (MEASURING,
 * READY, LOCKSTEP). 0 on success, -1 when not connected or too long. */
int port_net_session_send(const void* data, size_t len);

/* The lockstep does not run tick `tick` (or any later one) until port_net_lockstep_release: the host holds the tick it proposes for a
 * round start until the guest's answer is here, so it never runs that tick without knowing whether both start the round on it. A held
 * tick waits like a missing input (the stall path, its notice and timeout). */
void port_net_lockstep_hold(uint32_t tick);
void port_net_lockstep_release(void);

/* This PC's IPv4 addresses with `port` ("192.168.1.20:7777, 10.0.0.5:7777"), for the Host panel: from the network adapters (no traffic). */
void port_net_local_addresses(char* out, size_t size, int port);

/* Test hook: the delay formula, D = ceil((rtt / 2 + jitter) / 33.33 ms) + 1, at most PORT_NET_MAX_DELAY. */
int port_net_delay_for(double rtt_ms, double jitter_ms);

/* The self test of the layer (two sessions in one process on 127.0.0.1): handshake, a wrong code, a build mismatch, sealing and
 * replays, the lockstep exchange, a desync. Returns the number of failures; prints [selftest] lines. */
int port_net_selftest(void);

#ifdef __cplusplus
}
#endif

#endif
