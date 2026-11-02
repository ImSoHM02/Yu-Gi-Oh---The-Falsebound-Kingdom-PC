/*
 * Self test of the router port mapping (--selftest, called from port_selftest.c; port_upnp.h, docs/upnp.md): a mock UPnP router
 * (an Internet Gateway Device: its device description and the four SOAP actions the module uses) on 127.0.0.1 with a port the system
 * picks, so nothing is reachable from outside and no firewall prompt appears. Discovery is forbidden before anything runs: the test
 * never sends an SSDP search and never talks to a real router.
 *
 * Cases: success and removal, a router that refuses leases (then the retry without one), a port forwarded to another device, error
 * 718 on the add, a mapping left by this PC (taken back), a private and a shared (CGNAT) external address, no router, discovery
 * forbidden, a slow router (the main-thread calls stay fast), a stop while the add is in flight, lease renewal and the exit path.
 */
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
typedef SOCKET mock_sock;
#define MOCK_BAD INVALID_SOCKET
#define mock_close closesocket
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
typedef int mock_sock;
#define MOCK_BAD (-1)
#define mock_close close
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "port_upnp.h"

static int failures;

static void check(int ok, const char* what)
{
    printf("[selftest] %s: upnp: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) failures++;
}

#ifdef _WIN32
static unsigned long long ms_now(void) { return GetTickCount64(); }
static void ms_sleep(unsigned ms) { Sleep(ms); }
static CRITICAL_SECTION m_lock;
static void m_lock_init(void) { InitializeCriticalSection(&m_lock); }
static void m_lock_free(void) { DeleteCriticalSection(&m_lock); }
static void mlock(void) { EnterCriticalSection(&m_lock); }
static void munlock(void) { LeaveCriticalSection(&m_lock); }
#else
static unsigned long long ms_now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (unsigned long long)ts.tv_sec * 1000ull + (unsigned long long)(ts.tv_nsec / 1000000L);
}
static void ms_sleep(unsigned ms) { usleep(ms * 1000u); }
static pthread_mutex_t m_lock = PTHREAD_MUTEX_INITIALIZER;
static void m_lock_init(void) {}
static void m_lock_free(void) {}
static void mlock(void) { pthread_mutex_lock(&m_lock); }
static void munlock(void) { pthread_mutex_unlock(&m_lock); }
#endif

/* ---- the mock router ------------------------------------------------------------------------------------------------------------- */

typedef struct MockMap {
    int used;
    int port;
    char client[64];
    char desc[96];
    int lease;
} MockMap;

static struct {
    /* behaviour */
    char ext_ip[64];
    int refuse_leases;     /* AddPortMapping with a lease other than 0: 725 OnlyPermanentLeasesSupported */
    int strict_overwrite;  /* AddPortMapping of a port that has an entry (even the same client's): 718 */
    int no_get_specific;   /* GetSpecificPortMappingEntry: 401 Invalid Action (a router without it) */
    int add_conflict;      /* AddPortMapping always answers 718 */
    unsigned desc_delay_ms; /* the device description is answered this late */
    unsigned add_delay_ms;  /* AddPortMapping is applied at once and answered this late */
    /* what happened */
    int n_desc, n_ext, n_spec, n_add, n_del;
    MockMap maps[8];
    /* the server */
    mock_sock ls;
    int port;
    volatile int stop;
} mock;

static void mock_reset_behaviour(void)
{
    mlock();
    strcpy(mock.ext_ip, "203.0.113.7");
    mock.refuse_leases = mock.strict_overwrite = mock.no_get_specific = mock.add_conflict = 0;
    mock.desc_delay_ms = mock.add_delay_ms = 0;
    mock.n_desc = mock.n_ext = mock.n_spec = mock.n_add = mock.n_del = 0;
    memset(mock.maps, 0, sizeof mock.maps);
    munlock();
}

static MockMap* mock_find(int port)
{
    int i;
    for (i = 0; i < 8; i++)
        if (mock.maps[i].used && mock.maps[i].port == port) return &mock.maps[i];
    return NULL;
}

static void mock_put(int port, const char* client, const char* desc, int lease)
{
    MockMap* m = mock_find(port);
    int i;
    for (i = 0; m == NULL && i < 8; i++)
        if (!mock.maps[i].used) m = &mock.maps[i];
    if (m == NULL) return;
    m->used = 1;
    m->port = port;
    snprintf(m->client, sizeof m->client, "%s", client);
    snprintf(m->desc, sizeof m->desc, "%s", desc);
    m->lease = lease;
}

static int mock_count(void)
{
    int i, n = 0;
    mlock();
    for (i = 0; i < 8; i++) n += mock.maps[i].used;
    munlock();
    return n;
}

/* The text of <name>...</name> in a SOAP body ("" when absent). */
static void soap_arg(const char* body, const char* name, char* out, size_t n)
{
    char open[64];
    const char *p, *e;
    out[0] = '\0';
    snprintf(open, sizeof open, "<%s>", name);
    p = strstr(body, open);
    if (p == NULL) return;
    p += strlen(open);
    e = strchr(p, '<');
    if (e == NULL || (size_t)(e - p) >= n) return;
    memcpy(out, p, (size_t)(e - p));
    out[e - p] = '\0';
}

static void send_all(mock_sock s, const char* d, int n)
{
    while (n > 0) {
        int k = (int)send(s, d, n, 0);
        if (k <= 0) return;
        d += k;
        n -= k;
    }
}

static void respond(mock_sock s, int status, const char* ctype, const char* body)
{
    char head[256];
    int n = snprintf(head, sizeof head,
                     "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %d\r\nConnection: close\r\nServer: mock/1.0 UPnP/1.1\r\n\r\n",
                     status, status == 200 ? "OK" : "Internal Server Error", ctype, (int)strlen(body));
    send_all(s, head, n);
    send_all(s, body, (int)strlen(body));
}

#define SVC "urn:schemas-upnp-org:service:WANIPConnection:1"

static void soap_ok(mock_sock s, const char* action, const char* inner)
{
    char body[2048];
    snprintf(body, sizeof body,
             "<?xml version=\"1.0\"?>\r\n<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
             "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body><u:%sResponse xmlns:u=\"" SVC "\">%s"
             "</u:%sResponse></s:Body></s:Envelope>\r\n",
             action, inner, action);
    respond(s, 200, "text/xml; charset=\"utf-8\"", body);
}

static void soap_fault(mock_sock s, int code, const char* text)
{
    char body[1024];
    snprintf(body, sizeof body,
             "<?xml version=\"1.0\"?>\r\n<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
             "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body><s:Fault><faultcode>s:Client</faultcode>"
             "<faultstring>UPnPError</faultstring><detail><UPnPError xmlns=\"urn:schemas-upnp-org:control-1-0\">"
             "<errorCode>%d</errorCode><errorDescription>%s</errorDescription></UPnPError></detail></s:Fault></s:Body>"
             "</s:Envelope>\r\n",
             code, text);
    respond(s, 500, "text/xml; charset=\"utf-8\"", body);
}

static const char ROOT_DESC[] =
    "<?xml version=\"1.0\"?>\r\n<root xmlns=\"urn:schemas-upnp-org:device-1-0\"><specVersion><major>1</major><minor>0</minor>"
    "</specVersion><device><deviceType>urn:schemas-upnp-org:device:InternetGatewayDevice:1</deviceType>"
    "<friendlyName>Mock router</friendlyName><manufacturer>selftest</manufacturer><modelName>mock</modelName>"
    "<UDN>uuid:00000000-0000-0000-0000-000000000001</UDN><deviceList><device>"
    "<deviceType>urn:schemas-upnp-org:device:WANDevice:1</deviceType><friendlyName>WAN</friendlyName>"
    "<UDN>uuid:00000000-0000-0000-0000-000000000002</UDN><serviceList><service>"
    "<serviceType>urn:schemas-upnp-org:service:WANCommonInterfaceConfig:1</serviceType>"
    "<serviceId>urn:upnp-org:serviceId:WANCommonIFC1</serviceId><SCPDURL>/WANCfg.xml</SCPDURL>"
    "<controlURL>/ctl/CmnIfCfg</controlURL><eventSubURL>/evt/CmnIfCfg</eventSubURL></service></serviceList>"
    "<deviceList><device><deviceType>urn:schemas-upnp-org:device:WANConnectionDevice:1</deviceType>"
    "<friendlyName>WAN connection</friendlyName><UDN>uuid:00000000-0000-0000-0000-000000000003</UDN><serviceList><service>"
    "<serviceType>" SVC "</serviceType><serviceId>urn:upnp-org:serviceId:WANIPConn1</serviceId>"
    "<SCPDURL>/WANIPCn.xml</SCPDURL><controlURL>/ctl/IPConn</controlURL><eventSubURL>/evt/IPConn</eventSubURL>"
    "</service></serviceList></device></deviceList></device></deviceList></device></root>\r\n";

static void mock_handle(mock_sock s)
{
    char req[8192];
    int n = 0, need = -1, head_end = -1;
    unsigned delay = 0;
    /* read the head, then Content-Length bytes of body */
    while (n < (int)sizeof req - 1) {
        int k = (int)recv(s, req + n, (int)sizeof req - 1 - n, 0);
        if (k <= 0) break;
        n += k;
        req[n] = '\0';
        if (head_end < 0) {
            char* e = strstr(req, "\r\n\r\n");
            if (e != NULL) {
                const char* cl;
                head_end = (int)(e - req) + 4;
                cl = strstr(req, "Content-Length:");
                if (cl == NULL) cl = strstr(req, "Content-length:");
                if (cl == NULL) cl = strstr(req, "content-length:");
                need = head_end + (cl != NULL && cl < e ? atoi(cl + 15) : 0);
            }
        }
        if (head_end >= 0 && n >= need) break;
    }
    req[n] = '\0';
    if (head_end < 0) return;

    if (strncmp(req, "GET ", 4) == 0) {
        mlock();
        mock.n_desc++;
        delay = mock.desc_delay_ms;
        munlock();
        if (delay) ms_sleep(delay);
        if (strncmp(req + 4, "/rootDesc.xml", 13) == 0)
            respond(s, 200, "text/xml", ROOT_DESC);
        else
            respond(s, 404, "text/plain", "not found");
        return;
    }
    if (strncmp(req, "POST /ctl/IPConn", 16) != 0) {
        respond(s, 404, "text/plain", "not found");
        return;
    }
    {
        const char* body = req + head_end;
        char port_s[16], client[64], desc[96], lease_s[16], inner[512];
        int port;
        soap_arg(body, "NewExternalPort", port_s, sizeof port_s);
        port = atoi(port_s);
        if (strstr(req, "#GetExternalIPAddress") != NULL) {
            mlock();
            mock.n_ext++;
            snprintf(inner, sizeof inner, "<NewExternalIPAddress>%s</NewExternalIPAddress>", mock.ext_ip);
            munlock();
            soap_ok(s, "GetExternalIPAddress", inner);
        } else if (strstr(req, "#GetSpecificPortMappingEntry") != NULL) {
            MockMap* m;
            int unsupported;
            mlock();
            mock.n_spec++;
            unsupported = mock.no_get_specific;
            m = mock_find(port);
            if (m != NULL)
                snprintf(inner, sizeof inner,
                         "<NewInternalPort>%d</NewInternalPort><NewInternalClient>%s</NewInternalClient><NewEnabled>1</NewEnabled>"
                         "<NewPortMappingDescription>%s</NewPortMappingDescription><NewLeaseDuration>%d</NewLeaseDuration>",
                         m->port, m->client, m->desc, m->lease);
            munlock();
            if (unsupported)
                soap_fault(s, 401, "Invalid Action");
            else if (m == NULL)
                soap_fault(s, 714, "NoSuchEntryInArray");
            else
                soap_ok(s, "GetSpecificPortMappingEntry", inner);
        } else if (strstr(req, "#AddPortMapping") != NULL) {
            int lease, err = 0;
            soap_arg(body, "NewInternalClient", client, sizeof client);
            soap_arg(body, "NewPortMappingDescription", desc, sizeof desc);
            soap_arg(body, "NewLeaseDuration", lease_s, sizeof lease_s);
            lease = atoi(lease_s);
            mlock();
            mock.n_add++;
            if (mock.add_conflict)
                err = 718;
            else if (mock.refuse_leases && lease != 0)
                err = 725;
            else if (mock_find(port) != NULL && (mock.strict_overwrite || strcmp(mock_find(port)->client, client) != 0))
                err = 718;
            else
                mock_put(port, client, desc, lease);
            delay = mock.add_delay_ms;
            munlock();
            if (delay) ms_sleep(delay); /* applied already: the answer is what is late */
            if (err == 718)
                soap_fault(s, 718, "ConflictInMappingEntry");
            else if (err == 725)
                soap_fault(s, 725, "OnlyPermanentLeasesSupported");
            else
                soap_ok(s, "AddPortMapping", "");
        } else if (strstr(req, "#DeletePortMapping") != NULL) {
            MockMap* m;
            mlock();
            mock.n_del++;
            m = mock_find(port);
            if (m != NULL) m->used = 0;
            munlock();
            if (m != NULL)
                soap_ok(s, "DeletePortMapping", "");
            else
                soap_fault(s, 714, "NoSuchEntryInArray");
        } else {
            soap_fault(s, 401, "Invalid Action");
        }
    }
}

#ifdef _WIN32
static DWORD WINAPI mock_main(LPVOID unused)
#else
static void* mock_main(void* unused)
#endif
{
    (void)unused;
    while (!mock.stop) {
        fd_set set;
        struct timeval tv;
        mock_sock c;
        FD_ZERO(&set);
        FD_SET(mock.ls, &set);
        tv.tv_sec = 0;
        tv.tv_usec = 50000;
        if (select((int)mock.ls + 1, &set, NULL, NULL, &tv) <= 0) continue;
        c = accept(mock.ls, NULL, NULL);
        if (c == MOCK_BAD) continue;
        mock_handle(c);
        mock_close(c);
    }
    return 0;
}

#ifdef _WIN32
static HANDLE mock_thread;
#else
static pthread_t mock_thread;
#endif

/* A listening TCP socket on 127.0.0.1 with a system-picked port; 0 on failure. */
static mock_sock listen_loopback(int* port_out)
{
    struct sockaddr_in a;
    socklen_t len = sizeof a;
    mock_sock s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == MOCK_BAD) return MOCK_BAD;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = 0;
    if (bind(s, (struct sockaddr*)&a, sizeof a) != 0 || listen(s, 8) != 0 ||
        getsockname(s, (struct sockaddr*)&a, &len) != 0) {
        mock_close(s);
        return MOCK_BAD;
    }
    *port_out = ntohs(a.sin_port);
    return s;
}

static int mock_start(void)
{
    mock.stop = 0;
    mock.ls = listen_loopback(&mock.port);
    if (mock.ls == MOCK_BAD) return 0;
#ifdef _WIN32
    mock_thread = CreateThread(NULL, 0, mock_main, NULL, 0, NULL);
    return mock_thread != NULL;
#else
    return pthread_create(&mock_thread, NULL, mock_main, NULL) == 0;
#endif
}

static void mock_end(void)
{
    mock.stop = 1;
#ifdef _WIN32
    WaitForSingleObject(mock_thread, INFINITE);
    CloseHandle(mock_thread);
#else
    pthread_join(mock_thread, NULL);
#endif
    mock_close(mock.ls);
}

/* ---- helpers ---------------------------------------------------------------------------------------------------------------------- */

static PortUpnpStatus wait_state(PortUpnpState a, PortUpnpState b, unsigned timeout_ms)
{
    PortUpnpStatus st;
    unsigned long long end = ms_now() + timeout_ms;
    for (;;) {
        port_upnp_poll(&st);
        if (st.state == a || st.state == b || ms_now() >= end) return st;
        ms_sleep(5);
    }
}

static int stop_and_idle(void)
{
    PortUpnpStatus st;
    port_upnp_stop();
    st = wait_state(PORT_UPNP_IDLE, PORT_UPNP_IDLE, 5000);
    /* the worker may still be finishing a removal that the status already shows as done: wait for the router's table too */
    {
        unsigned long long end = ms_now() + 2000;
        while (mock_count() != 0 && ms_now() < end) ms_sleep(5);
    }
    return st.state == PORT_UPNP_IDLE;
}

#define TEST_PORT 47777

/* ---- the test --------------------------------------------------------------------------------------------------------------------- */

int port_upnp_selftest(void)
{
    char url[128], line[256];
    PortUpnpStatus st;
    MockMap* m;
    int ok;
    unsigned long long t_start = ms_now();
#ifdef _WIN32
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
    failures = 0;
    /* first, before any start: no SSDP search may ever leave this process during the test */
    port_upnp_forbid_discovery(1);
    m_lock_init();

    /* addresses */
    check(port_upnp_classify_ip("203.0.113.7") == 0 && port_upnp_classify_ip("8.8.8.8") == 0 &&
              port_upnp_classify_ip("10.1.2.3") == 1 && port_upnp_classify_ip("172.16.0.1") == 1 &&
              port_upnp_classify_ip("172.31.255.255") == 1 && port_upnp_classify_ip("172.32.0.1") == 0 &&
              port_upnp_classify_ip("192.168.1.1") == 1 && port_upnp_classify_ip("100.64.0.1") == 2 &&
              port_upnp_classify_ip("100.127.255.255") == 2 && port_upnp_classify_ip("100.128.0.1") == 0 &&
              port_upnp_classify_ip("127.0.0.1") == 3 && port_upnp_classify_ip("169.254.3.4") == 3 &&
              port_upnp_classify_ip("") == -1 && port_upnp_classify_ip("1.2.3") == -1 && port_upnp_classify_ip("1.2.3.4x") == -1,
          "address classes (public, RFC 1918, 100.64.0.0/10, other reserved, not an address)");

    /* discovery forbidden and no URL: refuses without sending anything */
    port_upnp_set_test_igd_url("");
    port_upnp_start(TEST_PORT, NULL);
    st = wait_state(PORT_UPNP_FAILED, PORT_UPNP_MAPPED, 3000);
    check(st.state == PORT_UPNP_FAILED && st.fail == PORT_UPNP_FAIL_DISABLED, "discovery forbidden: fails at once, no SSDP search");
    stop_and_idle();

    /* no router: a URL on a loopback port nobody listens on */
    {
        int dead_port = 0;
        mock_sock s = listen_loopback(&dead_port);
        if (s != MOCK_BAD) mock_close(s);
        snprintf(url, sizeof url, "http://127.0.0.1:%d/rootDesc.xml", dead_port);
        port_upnp_set_test_igd_url(url);
        port_upnp_start(TEST_PORT, NULL);
        st = wait_state(PORT_UPNP_FAILED, PORT_UPNP_MAPPED, 8000);
        check(st.state == PORT_UPNP_FAILED && st.fail == PORT_UPNP_FAIL_NO_ROUTER && st.reason[0] != '\0',
              "no router: FAILED, NO_ROUTER, with a reason");
        printf("[selftest] upnp: no router: \"%s\"\n", st.reason);
        stop_and_idle();
    }

    if (!mock_start()) {
        check(0, "mock router on 127.0.0.1");
        m_lock_free();
        return failures;
    }
    snprintf(url, sizeof url, "http://127.0.0.1:%d/rootDesc.xml", mock.port);
    port_upnp_set_test_igd_url(url);

    /* success and removal */
    mock_reset_behaviour();
    check(port_upnp_start(0, NULL) == -1, "port 0 refused");
    port_upnp_start(TEST_PORT, "selftest mapping");
    st = wait_state(PORT_UPNP_MAPPED, PORT_UPNP_FAILED, 5000);
    mlock();
    m = mock_find(TEST_PORT);
    ok = st.state == PORT_UPNP_MAPPED && strcmp(st.external_ip, "203.0.113.7") == 0 && strcmp(st.lan_ip, "127.0.0.1") == 0 &&
         st.lease_s == PORT_UPNP_LEASE_S && m != NULL && strcmp(m->client, "127.0.0.1") == 0 && m->lease == PORT_UPNP_LEASE_S &&
         strcmp(m->desc, "selftest mapping") == 0;
    munlock();
    snprintf(line, sizeof line, "success: MAPPED, external %s, LAN %s, lease %d s, the router's entry matches", st.external_ip,
             st.lan_ip, st.lease_s);
    check(ok, line);
    port_upnp_start(TEST_PORT, "selftest mapping");
    port_upnp_poll(&st);
    ms_sleep(100);
    check(st.state == PORT_UPNP_MAPPED && mock.n_add == 1, "a second start of the same port keeps the mapping (no new add)");
    check(stop_and_idle() && mock_count() == 0 && mock.n_del == 1, "stop: IDLE, the router's entry deleted");

    /* a router that refuses leases */
    mock_reset_behaviour();
    mock.refuse_leases = 1;
    port_upnp_start(TEST_PORT, NULL);
    st = wait_state(PORT_UPNP_MAPPED, PORT_UPNP_FAILED, 5000);
    mlock();
    m = mock_find(TEST_PORT);
    ok = st.state == PORT_UPNP_MAPPED && st.lease_s == 0 && mock.n_add == 2 && m != NULL && m->lease == 0;
    munlock();
    check(ok, "lease refused (725): retried without a lease, MAPPED, permanent");
    check(stop_and_idle() && mock_count() == 0, "permanent mapping removed at stop");

    /* the port forwarded to another device */
    mock_reset_behaviour();
    mlock();
    mock_put(TEST_PORT, "192.168.1.50", "someone else", 0);
    munlock();
    port_upnp_start(TEST_PORT, NULL);
    st = wait_state(PORT_UPNP_FAILED, PORT_UPNP_MAPPED, 5000);
    check(st.state == PORT_UPNP_FAILED && st.fail == PORT_UPNP_FAIL_PORT_TAKEN && strcmp(st.taken_by, "192.168.1.50") == 0 &&
              mock.n_add == 0,
          "port taken by another device: FAILED, PORT_TAKEN, names it, nothing added");
    printf("[selftest] upnp: port taken: \"%s\"\n", st.reason);
    port_upnp_stop();
    wait_state(PORT_UPNP_IDLE, PORT_UPNP_IDLE, 5000);
    mlock();
    m = mock_find(TEST_PORT);
    ok = m != NULL && strcmp(m->client, "192.168.1.50") == 0 && mock.n_del == 0;
    munlock();
    check(ok, "stop after a conflict leaves the other device's entry alone");

    /* 718 on the add (a router without GetSpecificPortMappingEntry) */
    mock_reset_behaviour();
    mock.no_get_specific = 1;
    mock.add_conflict = 1;
    port_upnp_start(TEST_PORT, NULL);
    st = wait_state(PORT_UPNP_FAILED, PORT_UPNP_MAPPED, 5000);
    check(st.state == PORT_UPNP_FAILED && st.fail == PORT_UPNP_FAIL_PORT_TAKEN && st.code == 718 && mock.n_add == 1,
          "conflict 718 on the add: FAILED, PORT_TAKEN, code 718, no other port tried");
    stop_and_idle();

    /* this PC's own entry, left by a crash, on a router that will not overwrite: deleted and added again */
    mock_reset_behaviour();
    mock.strict_overwrite = 1;
    mlock();
    mock_put(TEST_PORT, "127.0.0.1", "left over", PORT_UPNP_LEASE_S);
    munlock();
    port_upnp_start(TEST_PORT, NULL);
    st = wait_state(PORT_UPNP_MAPPED, PORT_UPNP_FAILED, 5000);
    mlock();
    m = mock_find(TEST_PORT);
    ok = st.state == PORT_UPNP_MAPPED && mock.n_del == 1 && mock.n_add == 2 && m != NULL && strcmp(m->desc, "left over") != 0;
    munlock();
    check(ok, "this PC's left-over entry taken back (718, delete, add)");
    check(stop_and_idle() && mock_count() == 0, "taken-back entry removed at stop");

    /* double NAT: a private, then a shared external address */
    mock_reset_behaviour();
    strcpy(mock.ext_ip, "192.168.0.2");
    port_upnp_start(TEST_PORT, NULL);
    st = wait_state(PORT_UPNP_FAILED, PORT_UPNP_MAPPED, 5000);
    check(st.state == PORT_UPNP_FAILED && st.fail == PORT_UPNP_FAIL_DOUBLE_NAT && strcmp(st.external_ip, "192.168.0.2") == 0 &&
              mock.n_add == 0,
          "private external address: FAILED, DOUBLE_NAT, nothing added");
    printf("[selftest] upnp: double NAT: \"%s\"\n", st.reason);
    stop_and_idle();
    mock_reset_behaviour();
    strcpy(mock.ext_ip, "100.72.10.20");
    port_upnp_start(TEST_PORT, NULL);
    st = wait_state(PORT_UPNP_FAILED, PORT_UPNP_MAPPED, 5000);
    check(st.state == PORT_UPNP_FAILED && st.fail == PORT_UPNP_FAIL_DOUBLE_NAT && strstr(st.reason, "carrier-grade") != NULL &&
              mock.n_add == 0,
          "shared (CGNAT) external address: FAILED, DOUBLE_NAT, the carrier-grade sentence");
    printf("[selftest] upnp: CGNAT: \"%s\"\n", st.reason);
    stop_and_idle();

    /* a slow router: the main-thread calls stay fast while it searches */
    mock_reset_behaviour();
    mock.desc_delay_ms = 1500;
    {
        unsigned long long t0 = ms_now(), worst = 0, t;
        int searching = 0, polls = 0;
        port_upnp_start(TEST_PORT, NULL);
        t = ms_now() - t0;
        while (ms_now() - t0 < 6000) {
            unsigned long long p0 = ms_now();
            port_upnp_poll(&st);
            p0 = ms_now() - p0;
            if (p0 > worst) worst = p0;
            polls++;
            if (st.state == PORT_UPNP_SEARCHING) searching++;
            if (st.state == PORT_UPNP_MAPPED || st.state == PORT_UPNP_FAILED) break;
            ms_sleep(5);
        }
        snprintf(line, sizeof line, "slow router (1.5 s): start took %llu ms, %d of %d polls SEARCHING, slowest poll %llu ms, then %s",
                 t, searching, polls, worst, port_upnp_state_name(st.state));
        check(t < 50 && worst < 50 && searching > 10 && st.state == PORT_UPNP_MAPPED, line);
    }
    check(stop_and_idle() && mock_count() == 0, "slow router: mapping removed at stop");

    /* a stop while the add is in flight: the router has applied it, its answer is late */
    mock_reset_behaviour();
    mock.add_delay_ms = 800;
    {
        unsigned long long t0, end = ms_now() + 5000;
        port_upnp_start(TEST_PORT, NULL);
        while (mock_count() == 0 && ms_now() < end) ms_sleep(2);
        t0 = ms_now();
        port_upnp_stop();
        t0 = ms_now() - t0;
        port_upnp_poll(&st);
        ok = st.state == PORT_UPNP_REMOVING && t0 < 50;
        st = wait_state(PORT_UPNP_IDLE, PORT_UPNP_IDLE, 5000);
        end = ms_now() + 3000;
        while (mock_count() != 0 && ms_now() < end) ms_sleep(5);
        snprintf(line, sizeof line, "stop during the add: returns in %llu ms, REMOVING, then IDLE with the router's entry deleted",
                 t0);
        check(ok && st.state == PORT_UPNP_IDLE && mock_count() == 0 && mock.n_del == 1, line);
    }

    /* a second start of the same port while the first is still adding it (a double click) */
    mock_reset_behaviour();
    mock.add_delay_ms = 500;
    {
        unsigned long long end = ms_now() + 5000;
        port_upnp_start(TEST_PORT, NULL);
        while (mock_count() == 0 && ms_now() < end) ms_sleep(2);
        port_upnp_start(TEST_PORT, NULL);
        st = wait_state(PORT_UPNP_MAPPED, PORT_UPNP_FAILED, 5000);
        check(st.state == PORT_UPNP_MAPPED && mock.n_add == 1 && mock_count() == 1,
              "second start during the add: MAPPED once, no second add");
    }
    check(stop_and_idle() && mock_count() == 0, "second start during the add: removed at stop");

    /* lease renewal */
    mock_reset_behaviour();
    port_upnp_set_renew_s(1);
    port_upnp_start(TEST_PORT, NULL);
    st = wait_state(PORT_UPNP_MAPPED, PORT_UPNP_FAILED, 5000);
    {
        unsigned long long end = ms_now() + 4000;
        while (mock.n_add < 2 && ms_now() < end) ms_sleep(10);
    }
    port_upnp_poll(&st);
    check(st.state == PORT_UPNP_MAPPED && mock.n_add >= 2 && mock_count() == 1, "lease renewed while mapped (the add repeated)");
    port_upnp_set_renew_s(0);
    stop_and_idle();

    /* the exit path: shutdown removes the mapping and ends the thread */
    mock_reset_behaviour();
    port_upnp_start(TEST_PORT, NULL);
    st = wait_state(PORT_UPNP_MAPPED, PORT_UPNP_FAILED, 5000);
    ok = st.state == PORT_UPNP_MAPPED;
    check(ok && port_upnp_shutdown(PORT_UPNP_EXIT_WAIT_MS) == 1 && mock_count() == 0 && mock.n_del == 1,
          "shutdown (the exit path): mapping removed, thread ended");
    port_upnp_poll(&st);
    check(st.state == PORT_UPNP_IDLE, "after shutdown: IDLE");

    mock_end();
    port_upnp_set_test_igd_url(NULL);
    m_lock_free();
    /* discovery stays forbidden for the rest of this process (a self-test run) */
    printf("[selftest] upnp: %d failure(s) in %llu ms\n", failures, ms_now() - t_start);
    return failures;
}
