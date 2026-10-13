/*
 * Port-side virtual vertical retrace (see port/src/sdk_vi.c).
 */
#ifndef PORT_VI_H
#define PORT_VI_H

#ifdef __cplusplus
extern "C" {
#endif

/* Rate of the virtual retrace (an NTSC console runs 59.94 Hz; the port runs the game's 2-retrace frame at 30 Hz). */
#define PORT_VI_RETRACE_HZ 60

/*
 * Advance the virtual retrace by one: bumps the count VIGetRetraceCount returns and runs the pre- and
 * post-retrace callbacks the game registered. VIWaitForRetrace calls it once per wait, after sleeping
 * until the next 1/PORT_VI_RETRACE_HZ boundary of the host clock.
 */
void port_vi_retrace(void);

/* Restarts the retrace clock at the next VIWaitForRetrace (after a pause); the retrace count is kept. */
void port_vi_resync(void);

/* The host time of one virtual retrace in nanoseconds: 1/60 s, or that divided by the speed while hold-to-fast-forward is on. */
unsigned long long port_vi_period_ns(void);

#ifdef __cplusplus
}
#endif

#endif
