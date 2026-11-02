/*
 * The game side of the network layer (docs/netcore.md): the lockstep pad under port_PADRead, the loop's stall path and tick end, the
 * default state hash and the --net-* test hooks. The network layer itself (port_net.h) knows no game type.
 */
#ifndef PORT_NET_GAME_H
#define PORT_NET_GAME_H

#ifdef __cplusplus
extern "C" {
#endif

struct PADStatus;

/* Command line: consumes argv[*i] (and its value) when it is a --net-* option; returns 1 when consumed, 0 when not one, -1 on a bad
 * value (message printed). build_id is the program's version string (the handshake compares it). */
int port_net_game_parse_arg(int argc, char** argv, int* i);
void port_net_game_set_build(const char* build_id);
/* --net-host or --net-join was given. */
int port_net_game_cli_active(void);
/* The test hooks' start (port_run_game, before the first tick): host or join, wait until both are ready, then start the lockstep at
 * tick 0, so both processes share their whole history. Returns 0, or the process exit status on failure. */
int port_net_game_cli_connect(void);

/* port_PADRead, after the local read: in lockstep the four statuses become [host, guest, none, none] (the local pad is sent for
 * tick + delay) and `clamp_bits` the host's stick clamp; `ret` (the connected bits) is made the same on both PCs. Returns the bits. */
unsigned port_net_game_pad_read(struct PADStatus* status, unsigned ret, int* clamp_bits);

/* The loop, every frame before the tick: services the connection; returns 1 when the tick must wait for the other player's input
 * (the loop sleeps a little and asks again), 0 when it may run. */
int port_net_game_stall(void);
/* Right after the stall check passed (the tick is going to run): the test hook --net-test-desync. */
void port_net_game_tick_begin(int game_frame);
/* After the tick (game_frame is the number of completed ticks): the hash exchange, the per-tick log (--net-log). */
void port_net_game_tick_end(int game_frame);
/* The loop should end: the test hooks' session ended (desync, disconnect, the other side left). The exit status is
 * port_net_game_exit_code. */
int port_net_game_quit_requested(void);
int port_net_game_exit_code(void);
/* At the end of the run: says goodbye, prints the traffic. */
void port_net_game_shutdown(void);

#ifdef __cplusplus
}
#endif

#endif
