/*
 * The flight recorder (port/docs/flight-recorder.md): keeps the last few seconds of every frame that was presented, with
 * the data that explains them, and writes them to a folder on a key press.
 *
 * Off by default (it keeps the frames in memory). When it is on, every present of the frame loop (the live 30 Hz path and
 * the frame generation presents of port_framegen.c alike) hands a small description of the present to
 * port_flight_present_stream_end() right after the game's picture was put into Aurora's frame, which queues a copy of the
 * frame's picture on the GPU (a compute pass that shrinks it and a copy into a mappable buffer; see port_flight.cpp);
 * the pixels come back a frame or two later without anyone waiting for them. Frame generation also hands over, once per
 * game tick, how that tick's matrices were paired with the previous tick's (port_flight_tick).
 *
 * The recorder is its own static library (no decomp prelude, no dolphin headers shims); this header is plain C.
 */
#ifndef PORT_FLIGHT_H
#define PORT_FLIGHT_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct AuroraEvent;

/* Registers dev.flight_enabled, dev.flight_seconds, dev.flight_scale, dev.flight_key. Call with the other define functions. */
void port_flight_define_settings(void);

/* After aurora_initialize: registers the GPU task. Safe when the GPU part is unavailable (the recorder then says why). */
void port_flight_init(void);
void port_flight_shutdown(void);

/* The save key (dev.flight_key). Call for every event the pump returns, like port_menu_handle_event. */
void port_flight_handle_event(const struct AuroraEvent* event);

/* 1 when the recorder is on and able to record: the frame generation layer then publishes its pairing data. */
int port_flight_wants_meta(void);

/* ---- per tick (port_framegen.c) -------------------------------------------------------------------------------------------- */

enum {
    PORT_FLIGHT_MAT_POS = 0,  /* position (model-view) matrix, 12 words */
    PORT_FLIGHT_MAT_NRM = 1,  /* normal matrix, 9 words */
    PORT_FLIGHT_MAT_PROJ = 2, /* projection, 7 words */
};

enum {
    PORT_FLIGHT_ST_UNPAIRED = 0, /* no write with the same identity in the previous tick */
    PORT_FLIGHT_ST_STILL = 1,    /* paired, and the matrix did not change (nothing to interpolate) */
    PORT_FLIGHT_ST_LERP = 2,     /* paired, interpolated linearly (a projection) */
    PORT_FLIGHT_ST_SLERP = 3,    /* paired, interpolated as rotation + scale + translation */
    PORT_FLIGHT_ST_CAMERA = 4,   /* paired, moves with the camera only (the previous pose carried by the camera's motion) */
    PORT_FLIGHT_ST_REFUSED = 5,  /* paired, but the motion looked like a jump (a teleport): the matrix steps at the tick */
    PORT_FLIGHT_ST_CUT = 6,      /* the tick was a scene cut (camera or most objects jumped): nothing interpolated */
    PORT_FLIGHT_ST_NOINTERP = 7, /* the tick was not interpolated at all (scene change, pause, first tick after a setting change, ...) */
    PORT_FLIGHT_ST_AMBIGUOUS = 8,/* identical models that could not be told apart (another match was nearly as good): drawn as this tick has it, not interpolated */
};

/* How a model's block of matrix writes was matched with the previous tick's (PortFlightMat.how; port_framegen_inst.h FG_HOW_*). */
enum {
    PORT_FLIGHT_HOW_NONE = 0,      /* the only block with this identity in both ticks: paired by identity, nothing to tell apart */
    PORT_FLIGHT_HOW_SAME = 1,      /* identical models: paired by draw order; the matrices did not change at all */
    PORT_FLIGHT_HOW_ORDER = 2,     /* identical models: paired by draw order, which is also the best match by motion */
    PORT_FLIGHT_HOW_MOTION = 3,    /* identical models: paired by motion (the draw order of the identical models had changed) */
    PORT_FLIGHT_HOW_AMBIGUOUS = 4, /* identical models: two matches nearly as good: not paired */
    PORT_FLIGHT_HOW_NEW = 5,       /* identical models: more of them than before, this one has no partner */
    PORT_FLIGHT_HOW_WINDOW = 6,    /* a large group of identical models: the draw order's partner, checked against the blocks around its place */
};

/* pairs.bin version 1 had records of 124 bytes (up to and including `a`); version 2 adds the identical-models fields below. */
#define PORT_FLIGHT_PAIRS_VERSION 2

#pragma pack(push, 1)
/* One matrix write of a tick's command stream, in stream order (= the order the game drew). 146 bytes; the layout is the file format of pairs.bin. */
typedef struct PortFlightMat {
    uint32_t order;   /* index of the write in the tick (draw order) */
    uint32_t ctx;     /* identity: hash of the draw command that follows the write (command, vertex count, first vertex bytes); of the viewport for a projection */
    uint16_t slot;    /* position / normal matrix index */
    uint16_t occ;     /* how many writes with the same (kind, slot, ctx) came before in the tick: told apart only by their order */
    uint8_t kind;     /* PORT_FLIGHT_MAT_* */
    uint8_t nwords;
    uint8_t status;   /* PORT_FLIGHT_ST_* */
    uint8_t mode;     /* the interpolation mode (0 as written, 1 linear, 2 decomposed 3x4, 3 decomposed 3x3, 4 camera only) */
    int32_t pair;     /* the write of the previous tick it was paired with (index into that tick's list), -1 if none */
    float motion;     /* the translation it moved, as a fraction of the object's distance (position matrices) */
    float turn;       /* the rotation it made, degrees */
    float v[12];      /* the values this tick */
    float a[12];      /* the values of the paired write in the previous tick (0 if there is none) */
    /* version 2: how models drawn from the same data were told apart */
    uint32_t blk;     /* the draw (block of writes) this write belongs to, in stream order; 0xFFFFFFFF for a projection */
    uint16_t inst;    /* position of its block among the blocks with the same identity this tick (draw order) */
    uint16_t pinst;   /* position of the block it was matched with among those of the previous tick (0xFFFF: none) */
    uint16_t ninst;   /* blocks with this identity this tick */
    uint16_t pninst;  /* ... in the previous tick */
    uint8_t how;      /* PORT_FLIGHT_HOW_* */
    uint8_t pad;
    float cost;       /* motion of the chosen match, summed over all meshes of the same models (view-space units) */
    float cost_alt;   /* cost of the best different match involving this block (-1: none) */
} PortFlightMat;

/* One game tick. 56 bytes. */
typedef struct PortFlightTick {
    uint32_t tick;
    int32_t scene;
    uint32_t nmats;
    uint32_t flags;        /* bit 0 interpolated, 1 cut, 2 camera motion found, 3 stream walked, 4 carried (the previous stream was never shown) */
    uint32_t stream_bytes;
    int32_t pairs, moving, jumps;
    float cam_rot_deg, cam_rel_trans;
    int32_t cam_inliers, cam_samples;
    uint64_t t_ns;         /* start of the tick (host clock) */
} PortFlightTick;
#pragma pack(pop)

enum {
    PORT_FLIGHT_TF_INTERP = 1,
    PORT_FLIGHT_TF_CUT = 2,
    PORT_FLIGHT_TF_CAMERA = 4,
    PORT_FLIGHT_TF_WALKED = 8,
    PORT_FLIGHT_TF_CARRIED = 16,
};

/* Called by the frame generation layer after it paired a tick. The recorder copies the records. */
void port_flight_tick(const PortFlightTick* tick, const PortFlightMat* mats);

/* ---- per present ---------------------------------------------------------------------------------------------------------- */

typedef struct PortFlightPresent {
    uint32_t tick;        /* game frame the picture belongs to */
    int32_t index_in_tick;/* 0 for the tick's first present; -1 on the live 30 Hz path */
    float alpha;          /* 0 = the previous tick's pose, 1 = this tick's; 1 on the live path */
    int32_t interpolated; /* the matrices of this present were interpolated (the tick was paired) */
    int32_t path;         /* 0 live path, 1 frame generation */
    uint64_t t_start_ns;  /* the present started (before aurora_begin_frame), host clock */
    uint64_t begin_wait_ns; /* aurora_begin_frame took this long (waiting for a free frame) */
} PortFlightPresent;

/*
 * The game's picture is complete in Aurora's frame (the stream was submitted; the menu is not drawn yet): queues the capture.
 * Returns 1 if a capture was queued. Cheap when the recorder is off.
 */
int port_flight_present_stream_end(const PortFlightPresent* p);
/* After aurora_end_frame returned: the time the whole present took on the game thread. */
void port_flight_present_end(uint64_t total_ns);

/* ---- status, for the menu and the tests ------------------------------------------------------------------------------------- */

typedef enum PortFlightState {
    PORT_FLIGHT_OFF = 0,
    PORT_FLIGHT_RECORDING,
    PORT_FLIGHT_SAVING,
    PORT_FLIGHT_UNAVAILABLE, /* switched on, but this device/backend cannot do it (reason in the status) */
} PortFlightState;

typedef struct PortFlightStatus {
    PortFlightState state;
    int frames;               /* presents held (pixels arrived or not) */
    int frames_ready;
    double seconds;           /* time covered by the frames */
    double ring_mb;           /* memory held by the frames */
    int width, height;        /* size of a recorded frame */
    uint64_t captured;        /* captures queued since the recorder was switched on */
    uint64_t dropped_no_buffer; /* presents not captured because no read-back buffer was free */
    uint64_t dropped_other;
    double gpu_ms;            /* average cost of the capture on the GPU side, measured by the render thread (0 = not measured) */
    double game_ms;           /* average cost of port_flight_present_stream_end on the game thread */
    int ticks;                /* ticks of pairing data held */
    char reason[160];         /* why UNAVAILABLE */
    char last_dir[520];       /* the folder of the last save ('' if none) */
    int last_frames;
    char message[200];        /* the last result, 'Saved 432 frames to ...' or an error */
} PortFlightStatus;
void port_flight_status(PortFlightStatus* out);

/* Saves what the ring holds into a new folder (flight/<date-time> next to the executable, or below dev.screenshot_dir) on a
 * background thread. The game keeps running; no new frames are recorded until the files are written. Returns 1 if a save started. */
int port_flight_save_now(void);
/* Forgets everything held. */
void port_flight_clear(void);

/* ---- test hooks (port_selftest_flight.c) ------------------------------------------------------------------------------------ */

/* A ring without a GPU: `frames` fake frames of w x h pixels (pixel (x, y) of frame i is a pattern that depends on i) are put in, the
 * ring evicts by age, and a save is run into `dir`. Returns the number of failures found (0 = fine); text of the first one in err. */
int port_flight_selftest_ring(const char* dir, char* err, int errlen);

/* The `index`-th frame of the ring (0 = oldest): returns 1 with its pixels (RGB, w x h) when they have arrived, 0 when pending, -1 past the end. */
int port_flight_test_peek(int index, uint32_t* tick, int32_t* index_in_tick, float* alpha, int* w, int* h, const uint8_t** px);

/* How many entries the ring holds: in the ring, on the free list, retired (dropped from the ring while a capture of theirs was in flight), with a capture
 * in flight, and the memory they take. For the toggle self test. */
void port_flight_test_counts(int* live, int* free_list, int* retired, int* inflight, double* total_mb);

/* Runs the process-exit guard (the one that keeps a still-running collector or saver thread from calling std::terminate when an exit path
 * skipped port_flight_shutdown) on the live recorder, then shuts down and starts again. Call only with the recorder off and settled.
 * Returns 1 when the collector was running, the guard stopped and joined it (and the saver), and the restart has a new collector. */
int port_flight_test_exit_guard(void);

#ifdef __cplusplus
}
#endif

#endif
