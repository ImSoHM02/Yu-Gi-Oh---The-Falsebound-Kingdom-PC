/*
 * Automatic port mapping on the host's router for online versus (lane OV4U, docs/upnp.md): asks a UPnP Internet Gateway Device
 * (miniupnpc) to forward one UDP port to this PC, keeps the mapping alive and removes it again.
 *
 * Plain C with plain types, like port_net.h: no game header, no decomp prelude. Every call below is made on the main thread and
 * returns at once; the router is talked to on a background thread (discovery alone takes about two seconds, and a router can be slow
 * to answer). Only port_upnp_shutdown waits, for at most the time it is given.
 *
 * Flow for a caller (the Versus tab's Host panel):
 *   port_upnp_start(port, "Falsebound Kingdom versus")   when hosting starts with "Try UPnP" ticked (the same port as port_net_host)
 *   every frame: port_upnp_poll(&st)                      (st.state goes SEARCHING -> MAPPED or FAILED; st.reason says why it failed)
 *   port_upnp_stop()                                      when hosting ends (the mapping is removed in the background)
 * At program exit the mapping is removed (atexit, at most PORT_UPNP_EXIT_WAIT_MS). After a crash it stays until its lease ends
 * (PORT_UPNP_LEASE_S), or until the next port_upnp_start on the same port takes it back.
 *
 * Test hooks: PORT_UPNP_IGD_URL (env) or port_upnp_set_test_igd_url: the router's device-description URL, used instead of discovery.
 * port_upnp_forbid_discovery(1): never send an SSDP search (the self test sets it, so it can never reach a real router).
 */
#ifndef PORT_UPNP_H
#define PORT_UPNP_H

#ifdef __cplusplus
extern "C" {
#endif

#define PORT_UPNP_LEASE_S 7200      /* the lease asked for: two hours, renewed every hour while mapped */
#define PORT_UPNP_DISCOVER_MS 2000  /* how long the SSDP search waits for routers to answer */
#define PORT_UPNP_EXIT_WAIT_MS 3000 /* how long program exit waits for the mapping to be removed */

typedef enum PortUpnpState {
    PORT_UPNP_IDLE = 0,  /* nothing mapped, nothing running */
    PORT_UPNP_SEARCHING, /* looking for the router, reading its addresses, adding the mapping */
    PORT_UPNP_MAPPED,    /* the router forwards the port to this PC */
    PORT_UPNP_FAILED,    /* no mapping: see fail and reason */
    PORT_UPNP_REMOVING,  /* port_upnp_stop was called: the mapping is being removed (then IDLE) */
} PortUpnpState;

typedef enum PortUpnpFail {
    PORT_UPNP_FAIL_NONE = 0,
    PORT_UPNP_FAIL_NO_ROUTER,     /* no UPnP router answered (none on the network, or UPnP is off in its settings) */
    PORT_UPNP_FAIL_PORT_TAKEN,    /* the port is already forwarded to another device (taken_by) or the router said 718 */
    PORT_UPNP_FAIL_REFUSED,       /* the router refused the mapping (code: the UPnP error) */
    PORT_UPNP_FAIL_DOUBLE_NAT,    /* the router's own internet address is private (RFC 1918) or shared (100.64.0.0/10) */
    PORT_UPNP_FAIL_NOT_CONNECTED, /* the router has no internet address (it is not connected) */
    PORT_UPNP_FAIL_DISABLED,      /* discovery is forbidden (port_upnp_forbid_discovery) and no test URL is set */
} PortUpnpFail;

typedef struct PortUpnpStatus {
    PortUpnpState state;
    PortUpnpFail fail;
    int code;               /* the router's UPnP error code of a failure (718, 606 ...), 0 when there is none */
    unsigned short port;    /* the UDP port asked for (external and internal are the same) */
    int lease_s;            /* the lease in force while MAPPED: PORT_UPNP_LEASE_S, or 0 = permanent (the router refused leases) */
    char external_ip[64];   /* the router's internet address (what the guest types), once read */
    char lan_ip[64];        /* this PC's address on the router's network, once read */
    char taken_by[64];      /* PORT_TAKEN: the device the port is forwarded to, when the router said */
    char reason[240];       /* FAILED: one sentence for the player; "" otherwise */
} PortUpnpStatus;

/* Starts mapping UDP `port` on the router to this PC (the same port), with `description` as the mapping's name in the router's list
 * (NULL = "Falsebound Kingdom versus"). Stops a previous mapping first when it is for another port. Returns 0 when the work was
 * started (follow it with port_upnp_poll), -1 for a bad port. */
int port_upnp_start(unsigned short port, const char* description);
/* The state of the moment (cheap, no network). */
void port_upnp_poll(PortUpnpStatus* out);
/* Removes the mapping (in the background; the state is REMOVING, then IDLE). A mapping still being added when this is called is
 * removed as soon as the router has added it. Safe to call at any time. */
void port_upnp_stop(void);
/* port_upnp_stop, then waits up to `wait_ms` for the removal and ends the background thread. Registered with atexit on the first
 * start (PORT_UPNP_EXIT_WAIT_MS). Also usable before exit by a caller that wants the removal done. Returns 1 when everything finished. */
int port_upnp_shutdown(int wait_ms);

const char* port_upnp_state_name(PortUpnpState s);

/* ---- test hooks ------------------------------------------------------------------------------------------------------------------ */

/* The device-description URL used instead of discovery (NULL = PORT_UPNP_IGD_URL, then discovery). Takes effect at the next start. */
void port_upnp_set_test_igd_url(const char* url);
/* 1 = never run SSDP discovery: a start without a test URL fails with PORT_UPNP_FAIL_DISABLED. The self test sets it first. */
void port_upnp_forbid_discovery(int on);
/* How an internet address is classified: 0 public, 1 private (10/8, 172.16/12, 192.168/16), 2 shared (100.64/10, carrier-grade NAT),
 * 3 other non-routable (0/8, 127/8, 169.254/16, ...), -1 not an IPv4 address. */
int port_upnp_classify_ip(const char* ip);
/* Lease renewal period override (seconds; 0 = PORT_UPNP_LEASE_S / 2). For tests. */
void port_upnp_set_renew_s(int seconds);

/* The self test of the module against a mock router on 127.0.0.1 (port_upnp_selftest.c). Returns the number of failures. */
int port_upnp_selftest(void);

#ifdef __cplusplus
}
#endif

#endif
