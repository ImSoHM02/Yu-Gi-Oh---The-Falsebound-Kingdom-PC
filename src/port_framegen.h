/*
 * Frame generation: more presented frames than game ticks (port/docs/frame-rate.md).
 *
 * The game's logic and drawing stay at their original 30 Hz (two virtual retraces per tick). With a frame rate above 30 the
 * port holds back each tick's GX commands (the stream Aurora's GX calls write, a real GX hardware command stream), takes them
 * out of Aurora's FIFO buffer at the end of the tick, and presents them several times: the later presents in a tick's
 * 33 ms interval are the same stream with the matrices (model-view, normal, projection) interpolated between the previous
 * tick's and this tick's values, so the picture moves smoothly in between. The game never sees any of it: its code runs once
 * per tick exactly as before, the retrace clock, the audio and the pad polling are not touched.
 *
 * port_loop.c drives the per-tick calls; sdk_vi.c's VIWaitForRetrace calls port_framegen_wait instead of sleeping, so the
 * extra presents fall into the time the original spent idle; the GXDrawDone shim (port_GXDrawDone) is where the tick's
 * commands are taken.
 */
#ifndef PORT_FRAMEGEN_H
#define PORT_FRAMEGEN_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Registers graphics.fps and graphics.interpolation. Call with the other define functions, before the settings file is read. */
void port_framegen_define_settings(void);

/* 1 when the frame rate setting asks for VSync as the pacing ("display"): port_display.c turns VSync on for it. */
int port_framegen_wants_vsync(void);

/*
 * Start of a game tick (after the host events were pumped, before the game's frame). Returns 1 when this tick is held back and
 * presented by this layer: the caller must then not call aurora_begin_frame/aurora_end_frame for the tick, and the tick's
 * commands stay out of Aurora until port_framegen_tick_end. Returns 0 at 30 Hz: the caller runs the tick exactly as it always did.
 * `min_retraces` is the nominal length of the tick in retraces (2).
 */
int port_framegen_tick_begin(int game_frame, int scene, int min_retraces);

/*
 * End of the tick's drawing (after the XFB copy): takes the rest of the tick's commands, walks them, pairs their matrices with
 * the previous tick's and prepares the replay. `allow_interp` is 0 for a tick that must be shown as it is (the pause and disc
 * error screens).
 */
void port_framegen_tick_end(int allow_interp);

/* Presents the tick's first frame now (the one that always happens). Returns 0 when Aurora could not start a frame. */
int port_framegen_present_first(void);

/*
 * Hold-to-fast-forward (port_fastfwd.h). port_framegen_set_ff(mode) is called with the tick's PortFfMode right before
 * port_framegen_tick_begin: a PORT_FF_SILENT tick is held back whatever the frame rate setting is (so that its commands can be
 * taken out of Aurora), a PORT_FF_PRESENT tick is live and not interpolated even above 30 fps. The silent tick ends with
 * port_framegen_tick_discard (its commands are taken out and thrown away), or, when it has to be shown after all, with
 * port_framegen_tick_end(0) and port_framegen_present_now (one present as it is, no planning or waiting).
 */
void port_framegen_set_ff(int mode);
void port_framegen_tick_discard(void);
int port_framegen_present_now(void);

/* Between port_framegen_tick_end and the next tick, the game's retrace waits (VIWaitForRetrace) present frames. */
void port_framegen_wait_arm(int on);

/* VIWaitForRetrace: waits for deadline_ns (a port_clock_ns value) and presents the extra frames of the tick while it does. */
void port_framegen_wait(uint64_t deadline_ns);
/* Unpaced runs (PORT_TURBO): the tick's remaining frames at once, at fixed positions between the two ticks. */
void port_framegen_wait_turbo(void);

/* GXDrawDone as the game calls it (port/include/dolphin/gx.h redirects it): takes the tick's commands instead of waiting for them. */
void port_GXDrawDone(void);

/* 1 while a tick is held back (the game is between port_framegen_tick_begin and port_framegen_tick_end). */
int port_framegen_holding(void);

/* The game has just loaded a shadow texture matrix (port_shadow_gx.c, called through the GXLoadTexMtxImm wrapper): `m` are its 12 floats. The
 * walker takes the writes of the tick's stream that carry such a value and interpolates them with the shadow pass. */
void port_framegen_note_shadow_mtx(const float* m);

typedef struct PortFramegenStats {
    uint64_t ticks;        /* ticks held back and presented by this layer */
    uint64_t presents;     /* frames presented by it */
    uint64_t patched;      /* matrices written into replayed frames */
    uint64_t walk_fail;    /* ticks whose command stream could not be walked (shown as they are) */
    uint32_t last_stream;  /* bytes of the last tick's stream */
    uint32_t last_mats;    /* matrices in it */
    uint32_t last_pairs;   /* of which paired with the previous tick */
    uint32_t last_moving;  /* of which differ from the previous tick's and are interpolated */
    uint32_t last_jumps;   /* pairs refused because the matrix jumped (teleport, cut) */
    int last_cut;          /* the last tick was treated as a scene cut */
    int fps;               /* the setting: 30 = off, 0 = display / unlimited */
    int presents_last_tick;
    /* timing (milliseconds of the host clock) */
    double present_avg_ms; /* one present: begin_frame, the replay, the menu, end_frame (Aurora's drain of the stream included) */
    double present_max_ms;
    double tick_avg_ms;    /* the game's own tick: from the start of the loop iteration to the end of its drawing */
    double tick_max_ms;
    double sub_avg_ms[5];  /* of a present: aurora_begin_frame, patching, GXCallDisplayList, the menu, aurora_end_frame */
    uint64_t late_slots;   /* extra frames that started more than a frame period after their slot */
    uint64_t skipped;      /* extra frames not started because they would have run over the retrace, or left out to let the display catch up */
    float refresh_hz;      /* the refresh of the display the window is on (0 = unknown) */
    double nominal_ms;     /* frame period the presents aim at: the setting capped by the refresh (0 = unlimited) */
    double slot_ms;        /* frame period in force (longer than nominal while the display or GPU holds frames back) */
    double wait_avg_ms;    /* running average of the wait for a free frame in aurora_begin_frame */
    uint64_t throttled;    /* presents that waited long for a free frame (each backs the grid off) */
    uint64_t first_dropped;/* ticks whose first present was left out because it would have delayed the next tick */
    double gap_avg_ms, gap_sd_ms, gap_max_ms; /* time between the starts of consecutive presents (the evenness of the frames) */
    double prep_avg_ms, prep_max_ms; /* tick_end: walk, pairing and interpolation set-up of one tick */
    double prep_walk_ms, prep_pair_ms; /* of which the walk, and the pairing with the set-up of the interpolation */
    uint64_t gap_long;     /* of those, how many were longer than 1.5 frame periods (a frame the display showed twice) */
} PortFramegenStats;
void port_framegen_stats(PortFramegenStats* out);

/* ---- test hooks (port_selftest_framegen.c) ----------------------------------------------------------------------------------- */

/* Decomposes the 3x3 part of two matrices and interpolates (the math of the replay). `a` and `b` are `nwords` floats (12 = a 3x4
 * position matrix, 9 = a 3x3 normal matrix). Returns 0 and leaves `out` unset when the pair is refused as a jump. */
int port_framegen_test_interpolate(const float* a, const float* b, int nwords, float alpha, float* out);
/* Walks a command stream and reports what it found: the number of matrix writes, DRAWDONE commands and whether it ended cleanly. */
int port_framegen_test_walk(const uint8_t* stream, uint32_t size, int* mats, int* drawdone);
/* Walks a stream, rewrites its EFB copy texture references for replay `j` of a tick (`written_n` replays of the previous tick wrote the
 * images) and returns the pointers, data version words, kinds (0 read, 1 copy destination, 2 destroy) and after-copy flags of the
 * references in stream order. Returns their number, or -1 if the stream cannot be walked. */
int port_framegen_test_copy_refs(const uint8_t* stream, uint32_t size, int written_n, int j, int interp, uint64_t* ptrs, uint32_t* vers,
                                 int* kinds, int* after, int max);
/* Walks two command streams and pairs the second one's matrix writes with the first one's: how many were paired, how many of the
 * pairs move, how many were refused as jumps. Returns 0 if either stream could not be walked. */
int port_framegen_test_pair(const uint8_t* prev, uint32_t pn, const uint8_t* cur, uint32_t cn, int* pairs, int* moving, int* jumps);

typedef struct PortFramegenCamTest {
    int cam_ok, inliers, samples; /* the camera's motion was found, and how many sampled pairs agree on it */
    double rot_deg, rel_trans;    /* its turn in degrees and its translation as a fraction of the scene's distance */
    int pairs, moving, jumps, cut;
    int rec_refused;              /* the position matrix asked for is not interpolated (refused, or not paired) */
    float out[12];                /* that matrix at `alpha`, as a replay writes it */
} PortFramegenCamTest;
/* Like port_framegen_test_pair, with the camera estimate (`camera` 0 switches it off: the judgement of every object by its own view-space
 * motion) and the interpolated value of the `rec`-th position matrix of the second stream at `alpha`. Returns 0 if a stream cannot be walked. */
int port_framegen_test_camera(const uint8_t* prev, uint32_t pn, const uint8_t* cur, uint32_t cn, int camera, double alpha, int rec,
                              PortFramegenCamTest* out);

typedef struct PortFramegenShadowTest {
    int writes, prev_writes; /* shadow texture matrix writes the walker took from the second / the first stream */
    int paired, moving;      /* of the second stream's: paired with the first's, interpolated */
    float at_alpha[12];      /* the `which`-th write of the second stream as a replay at `alpha` writes it */
    int restored;            /* patching at alpha 1 gives the second stream back byte for byte */
} PortFramegenShadowTest;
/* Shadow texture matrices on small synthetic streams: `notes_*` are the values (12 floats each) the game "noted" as shadow matrices while it built each
 * stream (port_framegen_note_shadow_mtx). Returns 0 if a stream cannot be walked. */
int port_framegen_test_shadow(const uint8_t* prev, uint32_t pn, const float* notes_prev, int nprev, const uint8_t* cur, uint32_t cn,
                              const float* notes_cur, int ncur, double alpha, int which, PortFramegenShadowTest* out);

/* The matching of identical models on small synthetic streams (port_selftest_framegen.c): walks both streams, pairs, and reports for the
 * position matrix writes of the second stream, in stream order, the index (among the position writes of the first stream) of the one each was
 * paired with (-1: none), the status (PORT_FLIGHT_ST_*) and how (PORT_FLIGHT_HOW_*). Returns the number of position writes, or -1 if a stream cannot be walked.
 * `inst` 0 switches the matching off (the pairing by draw order of the first version). */
int port_framegen_test_instances(const uint8_t* prev, uint32_t pn, const uint8_t* cur, uint32_t cn, int inst, int* pair, int* status, int* how, int max);

/* Offline use of the pairing on recorded ticks (port_framegen_offline.c, `yugioh_fk --framegen-offline`): the matrix writes of consecutive ticks go in
 * (kind, slot, ctx, occ, nwords, v, blk filled), the pairing the current code makes comes out as flight records (pair, a, status, how, ...). */
struct PortFlightMat;
struct PortFlightTick;
void port_framegen_offline_reset(void);
int port_framegen_offline_tick(const struct PortFlightMat* in, int n, int interp, struct PortFlightMat* out, struct PortFlightTick* st);
int port_framegen_offline_main(int argc, char** argv);

#ifdef __cplusplus
}
#endif

#endif
