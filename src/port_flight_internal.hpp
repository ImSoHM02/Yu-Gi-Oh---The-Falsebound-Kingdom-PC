/*
 * Shared pieces of the flight recorder's two files (port_flight.cpp: the ring and the GPU capture; port_flight_save.cpp: the
 * background writer). Not for other modules: they use port_flight.h.
 */
#ifndef PORT_FLIGHT_INTERNAL_HPP
#define PORT_FLIGHT_INTERNAL_HPP

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

#include "port_flight.h"

namespace flight {

enum EntryState : int {
    ES_PENDING = 0, /* the capture is queued; the pixels have not arrived */
    ES_READY = 1,   /* the pixels are in `px` */
    ES_FAILED = 2,  /* no pixels (no read-back buffer was free, the GPU task failed): the metadata is still there */
};

/* One presented frame. Entries are allocated once and recycled. An entry is never recycled, reset or freed while `inflight` is not 0:
 * the game thread sets it to 1 when it queues the capture (inside the ring lock that claimed the entry), and the LAST step that touches
 * the entry clears it (Aurora's after-submit callback when no read-back was started, the map callback when the mapping failed, the
 * collector thread once the pixels are copied). Every access to an entry from the render thread or the collector happens before that
 * clear, which is what makes it safe to toggle the recorder off or change the frame size while read-backs are in flight, and to shut
 * down (port/docs/flight-recorder.md, "Teardown"). */
struct Entry {
    uint64_t seq = 0;          /* present number since the recorder was switched on */
    uint32_t tick = 0;
    int32_t index_in_tick = 0;
    float alpha = 1.0f;
    int32_t interpolated = 0;
    int32_t path = 0;
    uint64_t t_start_ns = 0;   /* the present started, host clock */
    uint64_t begin_wait_ns = 0;
    uint64_t total_ns = 0;     /* the whole present on the game thread (0 until it ended) */
    uint64_t t_queued_ns = 0;  /* the capture was queued */
    std::atomic<uint64_t> gpu_done_ns{ 0 }; /* the render thread submitted and presented the frame (host clock) */
    uint32_t w = 0, h = 0;     /* size of `px` */
    uint8_t* px = nullptr;     /* w * h * 3, rows top to bottom, R G B */
    std::atomic<int> state{ ES_PENDING };
    std::atomic<int> stage{ -1 }; /* read-back buffer of the capture, -1 none */
    std::atomic<int> inflight{ 0 }; /* 1 from the moment the capture is queued until the last GPU-side or collector step is done with the entry */
    const char* failure = nullptr;
};

/* A tick's pairing data (copied from the frame generation layer). */
struct TickBlock {
    PortFlightTick t;
    std::vector<PortFlightMat> mats;
};

/* What the writer gets: everything copied or owned by the ring, which stays frozen while the writer runs. */
struct SaveJob {
    std::string dir;                 /* the new folder */
    std::vector<Entry*> frames;      /* oldest first */
    std::vector<TickBlock> ticks;    /* oldest first */
    std::vector<std::pair<std::string, std::string>> settings; /* key, value */
    std::string recorder_note;       /* free text for summary.txt: scale, seconds, key, memory, costs */
    double game_ms = 0, gpu_ms = 0;
    uint64_t dropped_no_buffer = 0, dropped_other = 0, captured = 0;
};

struct SaveResult {
    bool ok = false;
    int frames_written = 0;
    int frames_without_pixels = 0;
    std::string message;
};

/* Writes the folder (frames/f00001.png and so on, presents.csv, ticks.csv, pairs.bin, summary.txt). Runs on the caller's thread and spawns its own PNG workers. */
SaveResult write_recording(const SaveJob& job);

/* A zlib-compressed (or stored, without zlib) PNG of w x h RGB pixels. */
bool encode_png_rgb(const uint8_t* rgb, int w, int h, std::vector<uint8_t>& out);

} // namespace flight

#endif
