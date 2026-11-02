/*
 * Retrace-related VI symbols that Aurora declares but does not define (link bring-up).
 *
 * Aurora presents a frame in aurora_end_frame; there is no vertical retrace and no XFB. The game
 * paces itself on retraces (main.c waits until GameSysState.min_retraces of them passed, the RNG
 * advances on one) and HSD's video.c flips its XFBs from the retrace callbacks. This file models a
 * virtual 60 Hz retrace: a counter plus the two callbacks, advanced by port_vi_retrace().
 */
#include <stdlib.h>

#include <dolphin/vi.h>

#include "port_audio.h"
#include "port_fastfwd.h"
#include "port_framegen.h"
#include "port_time.h"
#include "port_vi.h"
#include "port_vs_online.h"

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
 * The virtual retrace clock. One retrace is delivered per VIWaitForRetrace call (pacing happens there,
 * on the caller's thread: the SDK's retrace interrupt has no counterpart, so the callbacks run
 * synchronously inside the wait, exactly where the game could observe them). The game counts retraces
 * (main.c waits for GameSysState.min_retraces of them per frame, the RNG advances on each), so a slow
 * frame delays the clock instead of dropping retraces: the retraces it missed are delivered back to
 * back by the next calls until the clock has caught up. A stall of more than a few periods (loading,
 * a window drag, a debugger) is forgiven instead of replayed.
 *
 * The sound driver's AX frames (5 ms) run from here too, before the sleep: each retrace owes 200 / 60 of them
 * (port_audio_retrace), so the driver's state machines advance on the same virtual clock as the game, on the
 * main thread, and the disc reads and ARAM copies they start run in time that would be idle anyway.
 */
#define PORT_VI_PERIOD_NS (1000000000ull / PORT_VI_RETRACE_HZ)
#define PORT_VI_RESYNC_NS (PORT_VI_PERIOD_NS * 4)

static uint64_t next_retrace_ns; /* 0 = clock not started */

/* PORT_TURBO=1 (diagnostic, for scripted runs): no pacing at all. Every retrace is delivered at once, so the game logic
 * and the audio clock see the same virtual time as in a paced run (they count retraces, not host time) and the run is as
 * deterministic, only as fast as the host renders. */
static int turbo_enabled(void)
{
    static int turbo = -1;

    if (turbo < 0) {
        const char* v = getenv("PORT_TURBO");

        turbo = v != NULL && v[0] != '\0' && v[0] != '0';
    }
    return turbo && !port_vso_locks_pacing(); /* online versus: off for the session (its test hooks may keep it, --vs-auto turbo) */
}

/* The length of one virtual retrace in host time: 1/60 s, divided by the fast-forward speed while hold-to-fast-forward is on. */
unsigned long long port_vi_period_ns(void) /* as port_vi.h says: uint64_t is unsigned long on Linux */
{
    return PORT_VI_PERIOD_NS / (uint64_t)port_ff_speed();
}

void VIWaitForRetrace(void)
{
    uint64_t now;
    uint64_t period;

    port_audio_retrace();
    if (turbo_enabled()) {
        port_framegen_wait_turbo(); /* frame generation, unpaced: the tick's extra frames at fixed positions (port_framegen.c) */
        port_vi_retrace();
        return;
    }
    now = port_clock_ns();
    /* Hold-to-fast-forward (port_fastfwd.c): the clock runs ff.speed times faster, so a tick (two retraces) takes 1/speed of its 33 ms.
     * The game counts retraces, not time, so nothing but the host time of a tick changes. */
    period = port_vi_period_ns();
    if (next_retrace_ns == 0) {
        next_retrace_ns = now + period;
    }
    if (now < next_retrace_ns) {
        /* The time the original game spent idle. With a frame rate above 30 the extra frames of the tick are presented in it
         * (port_framegen.c); otherwise this is the plain sleep. The retrace still happens at the same instant. */
        port_framegen_wait(next_retrace_ns);
    } else if (now - next_retrace_ns > PORT_VI_RESYNC_NS) {
        next_retrace_ns = now;
    }
    next_retrace_ns += period;
    port_vi_retrace();
}

/* Restarts the clock at the next wait (after a pause or a long load); the retrace count is kept. */
void port_vi_resync(void)
{
    next_retrace_ns = 0;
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
