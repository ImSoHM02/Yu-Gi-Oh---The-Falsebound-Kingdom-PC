/*
 * Retrace-related VI symbols that Aurora declares but does not define (link bring-up).
 *
 * Aurora presents a frame in aurora_end_frame; there is no vertical retrace and no XFB. The game
 * paces itself on retraces (main.c waits until GameSysState.min_retraces of them passed, the RNG
 * advances on one) and HSD's video.c flips its XFBs from the retrace callbacks. This file models a
 * virtual 60 Hz retrace: a counter plus the two callbacks, advanced by port_vi_retrace().
 */
#include <dolphin/vi.h>

#include "port_vi.h"

static u32 retrace_count;
static VIRetraceCallback pre_callback;
static VIRetraceCallback post_callback;

void port_vi_retrace(void)
{
    ++retrace_count;
    if (pre_callback != NULL) {
        pre_callback(retrace_count);
    }
    if (post_callback != NULL) {
        post_callback(retrace_count);
    }
}

u32 VIGetRetraceCount(void)
{
    return retrace_count;
}

VIRetraceCallback VISetPreRetraceCallback(VIRetraceCallback cb)
{
    VIRetraceCallback old = pre_callback;

    pre_callback = cb;
    return old;
}

VIRetraceCallback VISetPostRetraceCallback(VIRetraceCallback cb)
{
    VIRetraceCallback old = post_callback;

    post_callback = cb;
    return old;
}

/*
 * TODO(port-runtime): the game expects this to block until the next vertical retrace (about 16.7 ms),
 * with the callbacks having run. Minimal version: advance the virtual retrace by one and return at
 * once, which keeps the game's "wait for N retraces" loops (main.c, fn_8009E094) finite but unpaced.
 * The port's main loop should block here (or own the retrace and make this a wait on it).
 */
void VIWaitForRetrace(void)
{
    port_vi_retrace();
}

/* TODO(port-runtime): HSD's retrace callback hands the finished XFB to the VI here; Aurora presents
 * from the GX copy instead, so the pointer is dropped. */
void VISetNextFrameBuffer(void* fb)
{
    (void)fb;
}

/* TODO(port-runtime): the game blanks the screen during loads and scene changes (sys_init.c, HSD video
 * callbacks); the port would clear or hold the presented frame. */
void VISetBlack(BOOL black)
{
    (void)black;
}

/* Interlace field of the next frame (cobj.c uses it to jitter the projection); the port renders progressive. */
u32 VIGetNextField(void)
{
    return 0;
}
