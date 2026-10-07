/*
 * Port-side virtual vertical retrace (see port/src/sdk_vi.c).
 */
#ifndef PORT_VI_H
#define PORT_VI_H

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Advance the virtual retrace by one: bumps the count VIGetRetraceCount returns and runs the pre- and
 * post-retrace callbacks the game registered. The port's main loop calls this at 60 Hz (TODO(port-runtime)).
 */
void port_vi_retrace(void);

#ifdef __cplusplus
}
#endif

#endif
