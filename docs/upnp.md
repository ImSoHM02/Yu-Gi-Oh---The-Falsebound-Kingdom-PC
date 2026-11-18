# Router port mapping for online versus (lane OV4U, 2026-11-02)

The host of an online match must be reachable on one UDP port (multiplayer-plan.md section 3: direct UDP, UPnP as a convenience, a
VPN as the documented fallback). `src/port_upnp.c` asks the host's router to forward that port with UPnP IGD (miniupnpc), keeps the
forwarding alive and removes it again. It has no UI of its own: the Versus tab's Host panel calls it. Player help:
[online-connect.md](online-connect.md).

## Library

- **miniupnpc 2.3.3** (BSD-3, Thomas Bernard), pinned in `cmake/NetLibs.cmake` to GitHub's archive of the tag `miniupnpc_2_3_3` by
  SHA-256, built from its own `miniupnpc/CMakeLists.txt` as the static `libminiupnpc-static` only (shared library, samples, tests
  and install rules off). Windows: it links `ws2_32` and `iphlpapi` (a part of Windows; `tools/package.py` knows both). Elsewhere it
  defines its own socket timeouts (`MINIUPNPC_SET_SOCKET_TIMEOUT`) and the module links `Threads::Threads`.
- Licence text: `dist/THIRD_PARTY_NOTICES.txt` entry `[miniupnpc]` (`tools/gen_notices.py`); credited in `CREDITS.md`.
- NAT-PMP / PCP (libnatpmp) is not included: UPnP IGD covers most home routers; it can be added later behind the same API.

## API (`src/port_upnp.h`)

Every call is made on the main thread and returns at once; one background thread (started at the first start, kept until exit)
talks to the router.

| Call | What it does |
|---|---|
| `port_upnp_start(port, description)` | wants a UDP mapping of external `port` to this PC's LAN address and the same port; `description` is the name in the router's list (NULL = "Falsebound Kingdom versus"). A mapping of another port is removed first; a start of the port already mapped keeps it. Returns 0, or -1 for port 0. |
| `port_upnp_poll(&st)` | copies the status (no network). |
| `port_upnp_stop()` | wants no mapping: the state is REMOVING until the worker has deleted it, then IDLE. A mapping whose add is still in flight is deleted as soon as the router has answered. |
| `port_upnp_shutdown(wait_ms)` | stop, then waits up to `wait_ms` for the removal and ends the thread. Registered with `atexit` at the first start (`PORT_UPNP_EXIT_WAIT_MS`, 3 s). Returns 1 when done. |
| `port_upnp_state_name(s)` | "idle", "searching", "mapped", "failed", "removing". |

`PortUpnpStatus`: `state` (IDLE, SEARCHING, MAPPED, FAILED, REMOVING), `fail`, `code` (the router's UPnP error, 0 if none), `port`,
`lease_s` (7200, or 0 = permanent), `external_ip` (the router's internet address: what the guest types), `lan_ip` (this PC on the
router's network), `taken_by` (the device a taken port points at, when the router says), `reason` (one sentence for the player when
FAILED).

| `fail` | When | The sentence says |
|---|---|---|
| `NO_ROUTER` | no answer to the search (or the test URL), or the device is not an IGD | UPnP may be off: forward by hand or use a VPN |
| `PORT_TAKEN` | the port is forwarded to another device (GetSpecificPortMappingEntry), or the add answered 718 | pick another port or free it; no other port is tried |
| `REFUSED` | any other error of the add (606 not authorised, 501 ...) or no answer | the error code and its name; forward by hand or use a VPN |
| `DOUBLE_NAT` | the router's internet address is private (RFC 1918 or other reserved) or shared (100.64.0.0/10) | forward on the outer router too, or use a VPN (CGNAT: a VPN) |
| `NOT_CONNECTED` | the router says its internet address is empty or 0.0.0.0 | the router seems not connected |
| `DISABLED` | discovery forbidden and no test URL (tests only) | |

**How a start runs** (worker thread): find the router (`PORT_UPNP_IGD_URL` → `UPNP_GetIGDFromUrl`; otherwise `upnpDiscover` 2 s and
`UPNP_GetValidIGD`, which also gives the LAN address) → `GetExternalIPAddress` and the address check (a router that does not answer
it can still map: the address stays "") → `GetSpecificPortMappingEntry` on the port: this PC's own entry (same LAN address and port,
left by a crash or an earlier run) is taken back, another device's entry fails as PORT_TAKEN → `AddPortMapping` with a 7200 s lease;
on 725 (OnlyPermanentLeasesSupported), 402 or 501 once more with lease 0; on 718 for this PC's own entry (a router that will not
overwrite) delete and add again. While mapped with a lease the worker adds the mapping again every hour (`PORT_UPNP_LEASE_S / 2`;
on a failed renewal it tries again a minute later, the state stays MAPPED). Between the steps the worker checks for a newer request
(every start and stop bumps a generation number), so a stop never waits for a slow router; whatever a late call added is removed.

**Double NAT:** no mapping is added then (the state is FAILED, not MAPPED), although a mapping on the inner router would be half of
a manual fix (forward on the outer router to the inner one). Revisit if players ask.

**Crash:** the crash handler does not remove the mapping (network calls from a crash filter are unsafe: the heap may be broken). The
lease ends it within two hours; the next `port_upnp_start` of the same port takes it back. A permanent mapping (router refused
leases) stays until the next start and stop, or until it is removed in the router's settings.

## Test hooks

- `PORT_UPNP_IGD_URL` (env): the router's device-description URL, used instead of discovery (read at each start).
  `port_upnp_set_test_igd_url(url)` overrides it ("" = no URL even when the env is set; NULL = back to the env).
- `port_upnp_forbid_discovery(1)`: never send an SSDP search; a start without a URL fails with `DISABLED`. The self test sets it
  before anything else, so `--selftest` can never reach a real router.
- `port_upnp_set_renew_s(n)`: renewal period in seconds (the test uses 1).
- `port_upnp_classify_ip(ip)`: 0 public, 1 private, 2 shared (CGNAT), 3 other reserved, -1 not an IPv4 address.

## Tests

`src/port_upnp_selftest.c` (in `--selftest`, after the network layer) runs a mock router in C on 127.0.0.1 with a system-picked
port: the root description and the four SOAP actions, with switches for each behaviour. 24 checks in about 6 s (the no-router case
waits for Windows' refused connect, the slow router 1.5 s):

| Case | Checks |
|---|---|
| address classes | public, 10/8, 172.16/12 (and 172.32 public), 192.168/16, 100.64/10 edges, 127/8, 169.254/16, malformed |
| discovery forbidden, no URL | FAILED/DISABLED at once |
| no router (a loopback port nobody listens on) | FAILED/NO_ROUTER with a reason |
| success and removal | MAPPED, external 203.0.113.7, LAN 127.0.0.1, lease 7200, the router's entry; a second start adds nothing; stop deletes it |
| refused lease | 725, retry with lease 0, MAPPED permanent; removed at stop |
| port taken | another device's entry: FAILED/PORT_TAKEN naming it, nothing added; stop leaves that entry alone |
| conflict 718 | a router without GetSpecificPortMappingEntry answering 718: FAILED/PORT_TAKEN code 718, no other port tried |
| left-over entry | this PC's entry on a router that answers 718 to any overwrite: deleted and added again, MAPPED |
| double NAT | external 192.168.0.2: FAILED/DOUBLE_NAT, nothing added; external 100.72.10.20: the carrier-grade sentence |
| slow router | description answered after 1.5 s: start returns in under 50 ms, every poll under 50 ms and SEARCHING, then MAPPED |
| stop during the add | the add applied, its answer 800 ms late, stop called then: returns at once, REMOVING, then IDLE and the entry deleted |
| second start during the add | a start of the same port while the first add is in flight: MAPPED once, one add; removed at stop |
| lease renewal | renewal every 1 s: the add is repeated while MAPPED |
| exit path | `port_upnp_shutdown(3000)` removes the mapping and ends the thread; IDLE after |

Result 2026-11-02 (Windows, `<scratch>/review2`): `--selftest` 2,328 PASS / 0 FAIL, all 24 UPnP checks PASS (6.1 s).

A Python version of the mock for manual runs (the game with `PORT_UPNP_IGD_URL` set, once the Host panel calls the module):
`decomp/build/cw/worker_tools/ov4u/upnp_mock.py` (`--ext-ip`, `--refuse-leases`, `--taken-by`, `--strict-overwrite`,
`--add-conflict`, `--desc-delay-ms`, `--add-delay-ms`; prints the URL to set). It binds 127.0.0.1 only.

## Not verified

- **Real routers.** Only the mock was used (the lane's rule: no SSDP, no AddPortMapping to a real device). The SSDP discovery path
  (`upnpDiscover`, `UPNP_GetValidIGD`) has never run. Routers differ in their errors (some answer 402 or 501 to a lease, some 606 to
  any add from the LAN, some accept an add and drop it); the handling above follows the IGD spec and miniupnpc's own client.
- **Linux.** The CMake path (pthreads, miniupnpc's non-Windows defines) is written but not built.
- **IPv6** (WANIPv6FirewallControl pinholes) is not handled; the network layer is IPv4.
- **Exit wait.** At exit the removal waits up to 3 s; a router that has vanished could make Windows' connect take longer, in which case
  the process ends without the removal and the lease ends the mapping.

## For the Host panel (OV4)

Wired by lane OV4W (2026-11-02) as planned below: [versus-online.md](versus-online.md), "Try UPnP". The mock is also in the port
repository as `tools/checks/upnp_mock.py`; `tools/checks/vs_online_test.py upnp` runs the Host panel's path against it (mapped, and the port taken by
another device), with discovery forbidden.


- When hosting starts with "Try UPnP" ticked: `port_upnp_start(port, NULL)` with the same port as `port_net_host` (either order;
  the network layer does not need the mapping to listen).
- Every frame while the Host panel is shown: `port_upnp_poll(&st)`. SEARCHING: "Asking the router to forward the port...". MAPPED:
  show `st.external_ip:port` as the address to give (`lan_ip` for players on the same network). FAILED: show `st.reason` and a link
  to the help (online-connect.md); hosting goes on (a manual forwarding or a VPN may work).
- When hosting ends (cancel, the match is over, the tab's Stop): `port_upnp_stop()`. Exit is covered by atexit.
- With the box unticked, or over a VPN, call nothing; the address to show is then the VPN address, which the module does not know.
