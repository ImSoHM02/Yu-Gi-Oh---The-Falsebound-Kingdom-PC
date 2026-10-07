/*
 * Monotonic host clock and precise sleeping for the port's frame pacing (virtual retrace, see sdk_vi.c).
 */
#ifndef PORT_TIME_H
#define PORT_TIME_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Nanoseconds on a monotonic clock with an arbitrary origin. */
uint64_t port_clock_ns(void);

/* Blocks until port_clock_ns() >= deadline_ns: sleeps for the bulk of the wait and spins for the last stretch. */
void port_sleep_until_ns(uint64_t deadline_ns);

#ifdef __cplusplus
}
#endif

#endif
