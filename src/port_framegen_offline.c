/*
 * Frame generation, offline: pairs the ticks of a flight recording (pairs.bin) again with the code the game runs, and writes the result as a
 * new pairs.bin. It exists to judge a change of the pairing on a recording someone made (port/docs/flight-recorder.md, frame-rate.md):
 *
 *     yugioh_fk.exe --framegen-offline <in pairs.bin> <out pairs.bin> [--no-inst] [--ticks]
 *
 * Every tick's matrix writes (kind, slot, draw hash, values) go through the same pair_ticks the game uses, with the previous recorded tick as
 * its neighbour (a gap in the tick numbers starts afresh), and the pairing it makes is written as pairs.bin version 2: `python
 * port/tools/flight_view.py <folder>` then judges that pairing (copy presents.csv and frames next to it, or use --no-pictures with
 * the file in a folder that has presents.csv). `--no-inst` switches the matching of identical models off (the pairing by draw order the first version had).
 * Nothing is drawn; no disc and no window are needed. The summary goes to standard output.
 */
#include "port_framegen.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "port_flight.h"
#include "port_framegen_inst.h"
#include "port_time.h"

#ifdef _WIN32
#include <stdlib.h>
#define SETENV(k, v) _putenv_s((k), (v))
#else
#define SETENV(k, v) setenv((k), (v), 1)
#endif

#pragma pack(push, 1)
typedef struct MatV1 { /* a matrix record of pairs.bin version 1: the first 124 bytes of PortFlightMat */
    uint32_t order, ctx;
    uint16_t slot, occ;
    uint8_t kind, nwords, status, mode;
    int32_t pair;
    float motion, turn;
    float v[12], a[12];
} MatV1;
#pragma pack(pop)

static uint8_t* read_all(const char* path, size_t* n)
{
    FILE* f = fopen(path, "rb");
    uint8_t* d;
    long len;

    if (f == NULL) {
        return NULL;
    }
    fseek(f, 0, SEEK_END);
    len = ftell(f);
    fseek(f, 0, SEEK_SET);
    d = (uint8_t*)malloc((size_t)len + 1);
    if (d == NULL || fread(d, 1, (size_t)len, f) != (size_t)len) {
        fclose(f);
        free(d);
        return NULL;
    }
    fclose(f);
    *n = (size_t)len;
    return d;
}

/* Version 1 recordings do not say which writes belong to one draw: a block is a run of writes with the same draw hash and occurrence number,
 * with every (kind, slot) at most once. */
static void derive_blocks(PortFlightMat* m, int n)
{
    uint32_t draw = 0;
    int i, j, start = -1;

    for (i = 0; i < n; i++) {
        int fresh;

        if (m[i].kind == PORT_FLIGHT_MAT_PROJ) {
            m[i].blk = FG_NO_BLK;
            continue;
        }
        fresh = start < 0 || m[i].ctx != m[start].ctx || m[i].occ != m[start].occ;
        for (j = start; !fresh && j >= 0 && j < i; j++) {
            if (m[j].blk == draw && m[j].kind == m[i].kind && m[j].slot == m[i].slot) {
                fresh = 1;
            }
        }
        if (fresh) {
            if (start >= 0) {
                draw++;
            }
            start = i;
        }
        m[i].blk = draw;
    }
}

int port_framegen_offline_main(int argc, char** argv)
{
    const char *in_path = NULL, *out_path = NULL;
    int no_inst = 0, per_tick = 0, i;
    size_t n = 0, off;
    uint8_t* data;
    uint32_t version, tick_size, mat_size, nticks, t;
    FILE* out;
    PortFlightMat *in_m = NULL, *out_m = NULL;
    int cap = 0;
    uint32_t prev_tick = 0;
    int have_prev = 0;
    long changed_ticks = 0, changed_recs = 0, amb_blocks = 0, motion_blocks = 0, order_blocks = 0, same_blocks = 0, new_blocks = 0, total_ticks = 0;
    double ns_sum = 0.0, ns_max = 0.0;

    for (i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--no-inst") == 0) {
            no_inst = 1;
        } else if (strcmp(argv[i], "--ticks") == 0) {
            per_tick = 1;
        } else if (in_path == NULL) {
            in_path = argv[i];
        } else if (out_path == NULL) {
            out_path = argv[i];
        }
    }
    if (in_path == NULL || out_path == NULL) {
        fprintf(stderr, "usage: yugioh_fk --framegen-offline <in pairs.bin> <out pairs.bin> [--no-inst] [--ticks]\n");
        return 2;
    }
    if (no_inst) {
        SETENV("PORT_FRAMEGEN_INST", "0");
    }
    data = read_all(in_path, &n);
    if (data == NULL || n < 20 || memcmp(data, "FLTP", 4) != 0) {
        fprintf(stderr, "%s: not a flight recorder pairs.bin\n", in_path);
        return 2;
    }
    memcpy(&version, data + 4, 4);
    memcpy(&tick_size, data + 8, 4);
    memcpy(&mat_size, data + 12, 4);
    memcpy(&nticks, data + 16, 4);
    if ((version != 1 && version != 2) || tick_size != sizeof(PortFlightTick) || (version == 1 ? mat_size != sizeof(MatV1) : mat_size != sizeof(PortFlightMat))) {
        fprintf(stderr, "%s: version %u with %u-byte ticks and %u-byte records is not one this build reads\n", in_path, version, tick_size, mat_size);
        return 2;
    }
    out = fopen(out_path, "wb");
    if (out == NULL) {
        fprintf(stderr, "cannot write %s\n", out_path);
        return 2;
    }
    {
        uint32_t v2 = PORT_FLIGHT_PAIRS_VERSION, ts = (uint32_t)sizeof(PortFlightTick), ms = (uint32_t)sizeof(PortFlightMat);

        fwrite("FLTP", 1, 4, out);
        fwrite(&v2, 4, 1, out);
        fwrite(&ts, 4, 1, out);
        fwrite(&ms, 4, 1, out);
        fwrite(&nticks, 4, 1, out);
    }
    off = 20;
    for (t = 0; t < nticks; t++) {
        PortFlightTick tick;
        PortFlightTick st;
        int nm, k, changed = 0, amb;
        uint64_t t0, t1;

        if (off + tick_size > n) {
            break;
        }
        memcpy(&tick, data + off, sizeof(tick));
        off += tick_size;
        nm = (int)tick.nmats;
        if (off + (size_t)nm * mat_size > n) {
            break;
        }
        if (nm > cap) {
            cap = nm + 1024;
            in_m = (PortFlightMat*)realloc(in_m, (size_t)cap * sizeof(PortFlightMat));
            out_m = (PortFlightMat*)realloc(out_m, (size_t)cap * sizeof(PortFlightMat));
        }
        for (k = 0; k < nm; k++) {
            if (version == 1) {
                MatV1 v1;

                memcpy(&v1, data + off + (size_t)k * mat_size, sizeof(v1));
                memset(&in_m[k], 0, sizeof(in_m[k]));
                memcpy(&in_m[k], &v1, sizeof(v1));
                in_m[k].blk = 0;
            } else {
                memcpy(&in_m[k], data + off + (size_t)k * mat_size, sizeof(PortFlightMat));
            }
        }
        off += (size_t)nm * mat_size;
        if (version == 1) {
            derive_blocks(in_m, nm);
        }
        if (!have_prev || tick.tick != prev_tick + 1) {
            port_framegen_offline_reset();
        }
        t0 = port_clock_ns();
        amb = port_framegen_offline_tick(in_m, nm, (tick.flags & PORT_FLIGHT_TF_INTERP) != 0, out_m, &st);
        t1 = port_clock_ns();
        ns_sum += (double)(t1 - t0);
        ns_max = (double)(t1 - t0) > ns_max ? (double)(t1 - t0) : ns_max;
        total_ticks++;
        for (k = 0; k < nm; k++) {
            if (out_m[k].pair != in_m[k].pair) {
                changed++;
            }
            if (out_m[k].how == PORT_FLIGHT_HOW_AMBIGUOUS) {
                amb_blocks++;
            } else if (out_m[k].how == PORT_FLIGHT_HOW_MOTION) {
                motion_blocks++;
            } else if (out_m[k].how == PORT_FLIGHT_HOW_ORDER) {
                order_blocks++;
            } else if (out_m[k].how == PORT_FLIGHT_HOW_SAME) {
                same_blocks++;
            } else if (out_m[k].how == PORT_FLIGHT_HOW_NEW) {
                new_blocks++;
            }
        }
        changed_ticks += changed > 0;
        changed_recs += changed;
        if (per_tick) {
            printf("tick %u: %d writes, %d pairs differ from the recording, %d pairs, %d moving, %d refused, ambiguous blocks %d, %.3f ms\n", tick.tick, nm, changed,
                   st.pairs, st.moving, st.jumps, amb, (double)(t1 - t0) * 1e-6);
        }
        st.tick = tick.tick;
        st.scene = tick.scene;
        st.stream_bytes = tick.stream_bytes;
        st.t_ns = tick.t_ns;
        fwrite(&st, sizeof(st), 1, out);
        if (nm > 0) {
            fwrite(out_m, sizeof(PortFlightMat), (size_t)nm, out);
        }
        prev_tick = tick.tick;
        have_prev = 1;
    }
    fclose(out);
    free(data);
    free(in_m);
    free(out_m);
    printf("offline pairing of %s (version %u): %ld ticks, %ld ticks whose pairing differs from the recording (%ld matrix writes paired with another partner)\n", in_path, version,
           total_ticks, changed_ticks, changed_recs);
    printf("matrix writes by how they were matched: %ld by draw order and unchanged, %ld by draw order and best by motion, %ld by motion (draw order was wrong), %ld ambiguous, %ld without a partner\n",
           same_blocks, order_blocks, motion_blocks, amb_blocks, new_blocks);
    printf("pairing time per tick: average %.3f ms, worst %.3f ms\n", total_ticks > 0 ? ns_sum / (double)total_ticks * 1e-6 : 0.0, ns_max * 1e-6);
    printf("wrote %s (pairs.bin version %u)\n", out_path, (unsigned)PORT_FLIGHT_PAIRS_VERSION);
    return 0;
}
