/*
 * Automatic port mapping on the host's router (lane OV4U, port_upnp.h, docs/upnp.md): miniupnpc on one background thread.
 *
 * The main thread only records what it wants (a mapping of port P, or none) under the lock and wakes the worker; the worker talks to
 * the router and publishes the status. Every request bumps a generation number, so a stop that arrives while the worker is inside a
 * slow router call wins: the worker finishes the call, sees the newer request and removes whatever the call added.
 */
#ifdef _WIN32
#include <winsock2.h>
#include <windows.h>
#else
#include <pthread.h>
#include <time.h>
#include <errno.h>
#endif
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <miniupnpc.h>
#include <upnpcommands.h>
#include <upnperrors.h>

#include "port_upnp.h"

#define DEFAULT_DESCRIPTION "Falsebound Kingdom versus"

/* ---- lock, condition, thread ------------------------------------------------------------------------------------------------------ */

#ifdef _WIN32
static SRWLOCK g_lock = SRWLOCK_INIT;
static CONDITION_VARIABLE g_cv = CONDITION_VARIABLE_INIT;
static HANDLE g_thread;
static void lock(void) { AcquireSRWLockExclusive(&g_lock); }
static void unlock(void) { ReleaseSRWLockExclusive(&g_lock); }
static void wake(void) { WakeAllConditionVariable(&g_cv); }
static void wait_ms(unsigned ms) { SleepConditionVariableSRW(&g_cv, &g_lock, ms, 0); } /* with the lock held */
static unsigned long long now_ms(void) { return GetTickCount64(); }
#else
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cv = PTHREAD_COND_INITIALIZER;
static pthread_t g_thread;
static void lock(void) { pthread_mutex_lock(&g_lock); }
static void unlock(void) { pthread_mutex_unlock(&g_lock); }
static void wake(void) { pthread_cond_broadcast(&g_cv); }
static void wait_ms(unsigned ms)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += ms / 1000;
    ts.tv_nsec += (long)(ms % 1000) * 1000000L;
    if (ts.tv_nsec >= 1000000000L) {
        ts.tv_sec++;
        ts.tv_nsec -= 1000000000L;
    }
    pthread_cond_timedwait(&g_cv, &g_lock, &ts);
}
static unsigned long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (unsigned long long)ts.tv_sec * 1000ull + (unsigned long long)(ts.tv_nsec / 1000000L);
}
#endif

/* ---- shared state (under the lock) ------------------------------------------------------------------------------------------------ */

static struct {
    int thread_started; /* the worker exists */
    int thread_exited;  /* the worker has returned */
    int atexit_done;
    int quit;
    unsigned gen;          /* bumped by every start and stop */
    int want;              /* 1 = a mapping of want_port is wanted */
    unsigned short want_port;
    char want_desc[96];
    int busy;              /* the worker is acting on a request */
    int held;              /* a mapping exists on the router (added by the worker, not removed yet) */
    unsigned short held_port;
    PortUpnpStatus st;
    char test_url[512];
    int test_url_set;
    int forbid;
    int renew_s;
} g;

/* ---- addresses -------------------------------------------------------------------------------------------------------------------- */

int port_upnp_classify_ip(const char* ip)
{
    unsigned a, b, c, d;
    char tail;
    if (ip == NULL || sscanf(ip, "%u.%u.%u.%u%c", &a, &b, &c, &d, &tail) != 4 || a > 255 || b > 255 || c > 255 || d > 255)
        return -1;
    if (a == 10 || (a == 172 && (b & 0xF0) == 16) || (a == 192 && b == 168))
        return 1;
    if (a == 100 && (b & 0xC0) == 64)
        return 2;
    if (a == 0 || a == 127 || (a == 169 && b == 254) || (a == 192 && b == 0 && c == 0) || (a == 198 && (b & 0xFE) == 18) ||
        a >= 224)
        return 3;
    return 0;
}

/* ---- the worker ------------------------------------------------------------------------------------------------------------------- */

/* The router found by the last search (worker only). */
static struct UPNPUrls w_urls;
static struct IGDdatas w_data;
static int w_have_igd;
static char w_lan[64];
static int w_lease;                    /* the lease of the held mapping */
static unsigned long long w_renew_at;  /* when the held mapping is added again (0 = never) */
static char w_desc[96];
static PortUpnpStatus w_mapped; /* the status published when the held mapping was added */

static void copy_str(char* dst, size_t n, const char* src)
{
    if (n == 0) return;
    if (src == NULL) src = "";
    strncpy(dst, src, n - 1);
    dst[n - 1] = '\0';
}

static int still_current(unsigned gen)
{
    int r;
    lock();
    r = g.gen == gen && !g.quit;
    unlock();
    return r;
}

/* Publishes a result of request `gen` (only when no newer request came in meanwhile). */
static void publish(unsigned gen, const PortUpnpStatus* st)
{
    lock();
    if (g.gen == gen) g.st = *st;
    unlock();
}

static void set_held(int held, unsigned short port)
{
    lock();
    g.held = held;
    g.held_port = port;
    unlock();
}

static void forget_igd(void)
{
    if (w_have_igd) FreeUPNPUrls(&w_urls);
    memset(&w_urls, 0, sizeof w_urls);
    memset(&w_data, 0, sizeof w_data);
    w_have_igd = 0;
}

static void port_text(char* out, unsigned short port) { snprintf(out, 8, "%u", (unsigned)port); }

/* Removes the held mapping (best effort: when the router does not answer the lease ends it). */
static void remove_held(void)
{
    char ps[8];
    unsigned short port;
    int held;
    lock();
    held = g.held;
    port = g.held_port;
    unlock();
    if (!held) return;
    if (w_have_igd) {
        port_text(ps, port);
        UPNP_DeletePortMapping(w_urls.controlURL, w_data.first.servicetype, ps, "UDP", NULL);
    }
    set_held(0, 0);
    w_renew_at = 0;
}

static int lease_refused(int r) { return r == 725 || r == 402 || r == 501; }

/* AddPortMapping with the lease, and once more without one when the router refuses leases. Returns the UPnP result; *lease_out is
 * the lease that was accepted. */
static int add_mapping(unsigned short port, const char* lan, const char* desc, int* lease_out)
{
    char ps[8], ls[16];
    int r;
    port_text(ps, port);
    snprintf(ls, sizeof ls, "%d", PORT_UPNP_LEASE_S);
    r = UPNP_AddPortMapping(w_urls.controlURL, w_data.first.servicetype, ps, ps, lan, desc, "UDP", NULL, ls);
    *lease_out = PORT_UPNP_LEASE_S;
    if (lease_refused(r)) {
        r = UPNP_AddPortMapping(w_urls.controlURL, w_data.first.servicetype, ps, ps, lan, desc, "UDP", NULL, "0");
        *lease_out = 0;
    }
    return r;
}

static void fail(PortUpnpStatus* st, PortUpnpFail why, int code, const char* fmt, ...)
{
    va_list ap;
    st->state = PORT_UPNP_FAILED;
    st->fail = why;
    st->code = code;
    st->lease_s = 0;
    va_start(ap, fmt);
    vsnprintf(st->reason, sizeof st->reason, fmt, ap);
    va_end(ap);
}

static const char* upnp_error_text(int r)
{
    const char* s = strupnperror(r);
    if (s != NULL) return s;
    return r < 0 ? "no valid answer" : "unknown error";
}

/* Finds the router: the test URL, or an SSDP search. Fills w_urls/w_data/w_lan and st->lan_ip. Returns 1 when one was found. */
static int find_router(PortUpnpStatus* st, const char* test_url, int forbid)
{
    char wan[64];
    forget_igd();
    w_lan[0] = '\0';
    if (test_url[0] != '\0') {
        if (UPNP_GetIGDFromUrl(test_url, &w_urls, &w_data, w_lan, sizeof w_lan) != 1) {
            forget_igd();
            return 0;
        }
    } else if (forbid) {
        fail(st, PORT_UPNP_FAIL_DISABLED, 0, "UPnP discovery is turned off in this run.");
        return -1;
    } else {
        int err = 0, r;
        struct UPNPDev* devs = upnpDiscover(PORT_UPNP_DISCOVER_MS, NULL, NULL, UPNP_LOCAL_PORT_ANY, 0, 2, &err);
        if (devs == NULL) return 0;
        wan[0] = '\0';
        r = UPNP_GetValidIGD(devs, &w_urls, &w_data, w_lan, sizeof w_lan, wan, sizeof wan);
        freeUPNPDevlist(devs);
        if (r == UPNP_NO_IGD) return 0;
        if (r == UPNP_UNKNOWN_DEVICE) {
            FreeUPNPUrls(&w_urls);
            return 0;
        }
        /* CONNECTED, PRIVATEIP and DISCONNECTED all go on: the external address read below decides (some routers misreport). */
    }
    w_have_igd = 1;
    copy_str(st->lan_ip, sizeof st->lan_ip, w_lan);
    return 1;
}

/* One start request: the router, its addresses, the mapping. */
static void do_map(unsigned gen, unsigned short port, const char* desc, const char* test_url, int forbid)
{
    PortUpnpStatus st;
    char ps[8], ext[64], client[64], iport[8], edesc[96], enabled[8], elease[16];
    int r, lease = 0, ours_before = 0, found;

    memset(&st, 0, sizeof st);
    st.state = PORT_UPNP_SEARCHING;
    st.port = port;
    port_text(ps, port);

    found = find_router(&st, test_url, forbid);
    if (found < 0) {
        publish(gen, &st);
        return;
    }
    if (found == 0) {
        fail(&st, PORT_UPNP_FAIL_NO_ROUTER, 0,
             "No UPnP router answered (UPnP may be off in the router's settings): forward UDP port %u by hand or use a VPN.",
             (unsigned)port);
        publish(gen, &st);
        return;
    }
    publish(gen, &st); /* the LAN address is known */
    if (!still_current(gen)) return;

    ext[0] = '\0';
    r = UPNP_GetExternalIPAddress(w_urls.controlURL, w_data.first.servicetype, ext);
    if (r == UPNPCOMMAND_SUCCESS) {
        int cls = port_upnp_classify_ip(ext);
        copy_str(st.external_ip, sizeof st.external_ip, ext);
        if (ext[0] == '\0' || strcmp(ext, "0.0.0.0") == 0) {
            fail(&st, PORT_UPNP_FAIL_NOT_CONNECTED, 0,
                 "The router has no internet address (it does not seem to be connected), so it cannot forward the port.");
            publish(gen, &st);
            return;
        }
        if (cls == 2) {
            fail(&st, PORT_UPNP_FAIL_DOUBLE_NAT, 0,
                 "Your router's internet address (%s) is shared by your provider (carrier-grade NAT), so no port forwarding can "
                 "reach this PC: use a VPN.",
                 ext);
            publish(gen, &st);
            return;
        }
        if (cls == 1 || cls == 3) {
            fail(&st, PORT_UPNP_FAIL_DOUBLE_NAT, 0,
                 "Your router's internet address (%s) is a private one, so another router sits in front of it (double NAT): "
                 "forward UDP port %u on that outer router too, or use a VPN.",
                 ext, (unsigned)port);
            publish(gen, &st);
            return;
        }
    }
    /* a router that does not tell its address can still map the port: the address stays "" */
    if (!still_current(gen)) return;

    /* Is the port forwarded already? To this PC (left by a crash or an earlier run): take it back. To another device: refuse. */
    client[0] = iport[0] = edesc[0] = enabled[0] = elease[0] = '\0';
    r = UPNP_GetSpecificPortMappingEntryExt(w_urls.controlURL, w_data.first.servicetype, ps, "UDP", NULL, client, iport, edesc,
                                            sizeof edesc, enabled, elease);
    if (r == UPNPCOMMAND_SUCCESS && client[0] != '\0') {
        if (strcmp(client, w_lan) == 0 && atoi(iport) == (int)port) {
            ours_before = 1;
        } else {
            copy_str(st.taken_by, sizeof st.taken_by, client);
            fail(&st, PORT_UPNP_FAIL_PORT_TAKEN, 718,
                 "UDP port %u on the router is already forwarded to another device (%s): pick another port, or free it in the "
                 "router's settings.",
                 (unsigned)port, client);
            publish(gen, &st);
            return;
        }
    }
    if (!still_current(gen)) return;

    r = add_mapping(port, w_lan, desc, &lease);
    if (r == 718 && ours_before) {
        /* some routers refuse to overwrite even the same device's mapping: remove it and add it again */
        UPNP_DeletePortMapping(w_urls.controlURL, w_data.first.servicetype, ps, "UDP", NULL);
        r = add_mapping(port, w_lan, desc, &lease);
    }
    if (r == UPNPCOMMAND_SUCCESS) {
        set_held(1, port);
        w_lease = lease;
        copy_str(w_desc, sizeof w_desc, desc);
        lock();
        w_renew_at = lease > 0 ? now_ms() + (unsigned long long)(g.renew_s > 0 ? g.renew_s : PORT_UPNP_LEASE_S / 2) * 1000ull : 0;
        unlock();
        st.state = PORT_UPNP_MAPPED;
        st.lease_s = lease;
        w_mapped = st;
        publish(gen, &st);
        return;
    }
    if (r == 718) {
        fail(&st, PORT_UPNP_FAIL_PORT_TAKEN, r,
             "UDP port %u on the router is already used by another forwarding: pick another port, or free it in the router's "
             "settings.",
             (unsigned)port);
    } else if (r < 0) {
        fail(&st, PORT_UPNP_FAIL_REFUSED, r,
             "The router did not answer the request to forward UDP port %u: forward it by hand in the router's settings, or use "
             "a VPN.",
             (unsigned)port);
    } else {
        fail(&st, PORT_UPNP_FAIL_REFUSED, r,
             "The router refused to forward UDP port %u (UPnP error %d, %s): forward it by hand in the router's settings, or use "
             "a VPN.",
             (unsigned)port, r, upnp_error_text(r));
    }
    publish(gen, &st);
}

/* The lease is running out: add the same mapping again. */
static void renew(void)
{
    int lease = 0, r;
    unsigned short port;
    lock();
    port = g.held_port;
    unlock();
    r = add_mapping(port, w_lan, w_desc, &lease);
    lock();
    w_renew_at = lease > 0 && r == UPNPCOMMAND_SUCCESS
                     ? now_ms() + (unsigned long long)(g.renew_s > 0 ? g.renew_s : PORT_UPNP_LEASE_S / 2) * 1000ull
                     : 0;
    if (r == UPNPCOMMAND_SUCCESS) {
        w_mapped.lease_s = lease;
        if (g.st.state == PORT_UPNP_MAPPED) g.st.lease_s = lease;
    } else {
        /* the router may have lost it (a restart): the status stays MAPPED, the add is tried again in a minute */
        w_renew_at = now_ms() + 60000ull;
    }
    unlock();
}

#ifdef _WIN32
static DWORD WINAPI worker_main(LPVOID unused)
#else
static void* worker_main(void* unused)
#endif
{
    unsigned done_gen = 0;
#ifdef _WIN32
    WSADATA wsa;
    int wsa_ok = WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
#endif
    (void)unused;
    lock();
    for (;;) {
        if (g.gen != done_gen) {
            unsigned gen = g.gen;
            int want = g.want, held = g.held;
            unsigned short port = g.want_port, held_port = g.held_port;
            char desc[96], url[512];
            int forbid = g.forbid;
            copy_str(desc, sizeof desc, g.want_desc);
            copy_str(url, sizeof url, g.test_url_set ? g.test_url : "");
            if (!g.test_url_set) {
                const char* env = getenv("PORT_UPNP_IGD_URL");
                if (env != NULL) copy_str(url, sizeof url, env);
            }
            g.busy = 1;
            unlock();

            if (held && (!want || held_port != port)) remove_held();
            if (want) {
                lock();
                held = g.held;
                unlock();
                if (!held) {
                    do_map(gen, port, desc, url, forbid);
                } else {
                    /* the same port is mapped already: keep it (and show it again: a second start of the port while the first
                     * was still adding it reset the status to SEARCHING) */
                    publish(gen, &w_mapped);
                }
            } else {
                PortUpnpStatus st;
                memset(&st, 0, sizeof st);
                publish(gen, &st);
            }

            lock();
            g.busy = 0;
            done_gen = gen;
            wake();
            continue;
        }
        if (g.quit) break;
        if (g.held && w_renew_at != 0 && now_ms() >= w_renew_at) {
            g.busy = 1;
            unlock();
            renew();
            lock();
            g.busy = 0;
            continue;
        }
        {
            unsigned ms = 60000;
            if (g.held && w_renew_at != 0) {
                unsigned long long t = now_ms();
                ms = w_renew_at > t ? (unsigned)(w_renew_at - t < 60000ull ? w_renew_at - t : 60000ull) : 0;
            }
            if (ms > 0) wait_ms(ms);
        }
    }
    g.thread_exited = 1;
    wake();
    unlock();
    forget_igd();
#ifdef _WIN32
    if (wsa_ok) WSACleanup();
    return 0;
#else
    return NULL;
#endif
}

static void at_exit(void) { port_upnp_shutdown(PORT_UPNP_EXIT_WAIT_MS); }

/* With the lock held. */
static int ensure_thread(void)
{
    if (g.thread_started && !g.thread_exited) {
        g.quit = 0; /* a shutdown that timed out: the worker is still there, keep it */
        return 1;
    }
    if (g.thread_started && g.thread_exited) {
#ifdef _WIN32
        if (g_thread != NULL) {
            WaitForSingleObject(g_thread, INFINITE);
            CloseHandle(g_thread);
            g_thread = NULL;
        }
#else
        pthread_join(g_thread, NULL);
#endif
    }
    g.quit = 0;
    g.thread_exited = 0;
#ifdef _WIN32
    g_thread = CreateThread(NULL, 0, worker_main, NULL, 0, NULL);
    if (g_thread == NULL) return 0;
#else
    if (pthread_create(&g_thread, NULL, worker_main, NULL) != 0) return 0;
#endif
    g.thread_started = 1;
    if (!g.atexit_done) {
        g.atexit_done = 1;
        atexit(at_exit);
    }
    return 1;
}

/* ---- the main-thread API ---------------------------------------------------------------------------------------------------------- */

int port_upnp_start(unsigned short port, const char* description)
{
    if (port == 0) return -1;
    lock();
    if (!ensure_thread()) {
        memset(&g.st, 0, sizeof g.st);
        g.st.port = port;
        g.st.state = PORT_UPNP_FAILED;
        copy_str(g.st.reason, sizeof g.st.reason, "UPnP could not start (no thread).");
        unlock();
        return -1;
    }
    g.gen++;
    g.want = 1;
    g.want_port = port;
    copy_str(g.want_desc, sizeof g.want_desc, description != NULL && description[0] != '\0' ? description : DEFAULT_DESCRIPTION);
    if (!(g.held && g.held_port == port)) {
        memset(&g.st, 0, sizeof g.st);
        g.st.state = PORT_UPNP_SEARCHING;
        g.st.port = port;
    }
    wake();
    unlock();
    return 0;
}

void port_upnp_poll(PortUpnpStatus* out)
{
    if (out == NULL) return;
    lock();
    *out = g.st;
    unlock();
}

void port_upnp_stop(void)
{
    lock();
    if (!g.thread_started || g.thread_exited) {
        memset(&g.st, 0, sizeof g.st);
        unlock();
        return;
    }
    g.gen++;
    g.want = 0;
    if (g.held || g.busy) {
        unsigned short port = g.st.port;
        memset(&g.st, 0, sizeof g.st);
        g.st.state = PORT_UPNP_REMOVING;
        g.st.port = port;
    } else {
        memset(&g.st, 0, sizeof g.st);
    }
    wake();
    unlock();
}

int port_upnp_shutdown(int wait_ms_total)
{
    unsigned long long end;
    int done;
    lock();
    if (!g.thread_started || g.thread_exited) {
        unlock();
        return 1;
    }
    unlock();
    port_upnp_stop();
    lock();
    g.quit = 1;
    wake();
    end = now_ms() + (unsigned long long)(wait_ms_total > 0 ? wait_ms_total : 0);
    while (!g.thread_exited) {
        unsigned long long t = now_ms();
        if (t >= end) break;
        wait_ms((unsigned)(end - t));
    }
    done = g.thread_exited;
    unlock();
    if (done) {
#ifdef _WIN32
        if (g_thread != NULL) {
            WaitForSingleObject(g_thread, INFINITE);
            CloseHandle(g_thread);
            g_thread = NULL;
        }
#else
        pthread_join(g_thread, NULL);
#endif
        lock();
        g.thread_started = 0;
        g.thread_exited = 0;
        unlock();
    }
    /* else: the router is not answering; the thread is left to finish (or to end with the process) and the lease ends the mapping */
    return done;
}

const char* port_upnp_state_name(PortUpnpState s)
{
    switch (s) {
    case PORT_UPNP_IDLE: return "idle";
    case PORT_UPNP_SEARCHING: return "searching";
    case PORT_UPNP_MAPPED: return "mapped";
    case PORT_UPNP_FAILED: return "failed";
    case PORT_UPNP_REMOVING: return "removing";
    }
    return "?";
}

void port_upnp_set_test_igd_url(const char* url)
{
    lock();
    g.test_url_set = url != NULL;
    copy_str(g.test_url, sizeof g.test_url, url);
    unlock();
}

void port_upnp_forbid_discovery(int on)
{
    lock();
    g.forbid = on;
    unlock();
}

void port_upnp_set_renew_s(int seconds)
{
    lock();
    g.renew_s = seconds;
    unlock();
}
