/*
 * Hold-to-fast-forward (port/docs/fast-forward.md).
 *
 * While the fast-forward key (or the gamepad button) is down, the game runs several of its own 30 Hz logic ticks for every
 * frame that is shown, and the retrace clock runs that much faster: ff.speed = 4 means four ticks in the 33 ms in which the
 * game normally runs one. The ticks themselves are the game's own and unchanged (same code, same order, the retrace count
 * advances by two per tick as always); what changes is how many of them are drawn and how fast the host clock lets them go by.
 *
 * Per group of N = ff.speed ticks:
 *   - the first N - 1 are SILENT: the game runs them completely (logic, its draw code, the pad, the sound driver), but their
 *     GX commands are taken out of Aurora's FIFO at the end of the tick and thrown away (port_framegen_tick_discard), and no
 *     frame is presented;
 *   - the last one is PRESENT: an ordinary live tick (aurora_begin_frame ... aurora_end_frame, the menu drawn on it), never
 *     interpolated: frame generation is bypassed while the key is held.
 * A silent tick that asks for a snapshot of its picture (the pause screen) is presented after all (port_framegen_present_now).
 *
 * The sound driver keeps running on the same virtual clock (it owes 200/60 AX frames per retrace), but its mixer is bypassed
 * (silence, voices advance by arithmetic only: port_audio_set_fastforward), so the driver's state stays right and nothing
 * is heard until the key is released.
 *
 * Not available (the key does nothing) while a movie plays, on the pause and disc error screens.
 */
#ifndef PORT_FASTFWD_H
#define PORT_FASTFWD_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct AuroraEvent;

typedef enum PortFfMode {
    PORT_FF_OFF = 0,     /* a normal tick: nothing changes */
    PORT_FF_SILENT = 1,  /* run it, draw it into the void, show nothing */
    PORT_FF_PRESENT = 2, /* the last tick of a group: a live tick that is shown */
} PortFfMode;

#define PORT_FF_SPEED_MIN 2
#define PORT_FF_SPEED_MAX 8

/* Registers ff.speed, ff.key, ff.pad and ff.indicator. Call with the other define functions, before the settings file is read. */
void port_ff_define_settings(void);

/* Feeds one Aurora event (the key going down and up, the window losing the focus). Call for every event the pump returns. */
void port_ff_handle_event(const struct AuroraEvent* event);

/*
 * Start of a game tick (right after the events were pumped): decides whether this tick is silent, presented or an ordinary tick.
 * `blocked` is 1 when the game is in a state where fast forward must not act (a movie, the pause or the disc error screen);
 * the group in progress then ends. Idempotent until port_ff_tick_end: calling it again for the same tick (a tick that was
 * abandoned and retried) gives the same answer.
 */
PortFfMode port_ff_tick_begin(int blocked);

/* End of the tick that port_ff_tick_begin(...) answered `mode` for. `shown` is 1 when the tick was presented (always for
 * PORT_FF_PRESENT; for PORT_FF_SILENT only when it had to be shown after all, which ends the group). */
void port_ff_tick_end(PortFfMode mode, int shown);

/* 1 while fast forward is in force (the key is down and the game allows it), as of the last port_ff_tick_begin. */
int port_ff_active(void);
/* The ticks per group in force: 1 when not fast forwarding. The virtual retrace clock runs this many times faster (sdk_vi.c). */
int port_ff_speed(void);

typedef struct PortFfStats {
    uint64_t activations;     /* times the key was pressed and took effect */
    uint64_t ticks_silent;    /* ticks run and thrown away */
    uint64_t ticks_presented; /* ticks of fast forward that were shown (the last of a group) */
    uint64_t forced_shown;    /* silent ticks that had to be shown after all (a snapshot was requested) */
    uint64_t groups;          /* complete groups */
    uint64_t blocked_ticks;   /* ticks on which the key was down but the game did not allow it */
} PortFfStats;
void port_ff_stats(PortFfStats* out);

/* ---- test hooks (port_selftest_fastfwd.c) ------------------------------------------------------------------------------------ */

/* Forces the key down (1) or up (0) without an event; -1 returns to the real key. */
void port_ff_test_force(int held);
/* The scancode that ff.key resolves to (0 = none). */
int port_ff_test_scancode(void);
/* Forgets the group in progress and the statistics. */
void port_ff_test_reset(void);

/* Self test: the group logic, the key events, the settings, the retrace period. Returns the number of failures. */
int port_selftest_fastfwd(void);

#ifdef __cplusplus
}
#endif

#endif
