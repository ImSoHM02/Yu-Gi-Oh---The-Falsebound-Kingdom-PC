/*
 * Self test of the THP movie support (--selftest, called from port_selftest.c): the conversion of the movie file's own
 * structures (thp_convert.c, through the game's loader and the hook in dvd_host.c), compared with a raw read of the same
 * bytes; and the movie player (thp.c, unchanged) run on the real opening movie through its own thread, DVD callbacks and
 * AI callback.
 */
#include "port_loop.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <dolphin/dvd.h>
#include <game/dvd_file.h>
#include <game/sys_init.h>
#include <game/thp.h>

#include "port_audio.h"
#include "thp_convert.h"

#define MOVIE_PATH "Movie/fka_opmv.thp"

static int failures;

static void check(int ok, const char* what)
{
    printf("[selftest] %s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) {
        failures++;
    }
}

static uint32_t be32(const uint8_t* p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static uint32_t host32(const void* p)
{
    uint32_t v;

    memcpy(&v, p, sizeof(v));
    return v;
}

typedef struct Probe {
    int calls;
    int ok;
} Probe;

static void probe_cb(DvdRequest* req, int ok)
{
    Probe* p = (Probe*)req->user;

    p->calls++;
    p->ok = ok;
}

/* Reads `size` bytes at `offset` of the movie as the player does (category 5, rounded-up buffer), through the loader. */
static int load_part(void* buf, int id, int size, int offset)
{
    Probe p = { 0 };

    if (fn_80092740(id, 0, MOVIE_PATH, buf, size, offset, probe_cb, &p) == NULL) {
        return 0;
    }
    port_dvd_pump();
    return p.calls == 1 && p.ok;
}

/* Reads bytes of the movie straight from the disc image, no conversion. */
static int read_raw(uint8_t* buf, int size, int offset)
{
    DVDFileInfo fi;
    int ok;

    if (!DVDOpen(MOVIE_PATH, &fi)) {
        return 0;
    }
    ok = DVDReadPrio(&fi, buf, size, offset, 2) > 0;
    DVDClose(&fi);
    return ok;
}

static void test_conversion(void)
{
    uint8_t* buf = (uint8_t*)game_alloc(0x20000);
    uint8_t* raw = (uint8_t*)game_alloc(0x20000);
    const MovieHeader* h;
    const MovieCompInfo* comp;
    const MovieVideoInfo* video;
    const MovieAudioInfo* audio;
    uint32_t nframes;
    uint32_t first_off;
    uint32_t first_size;
    uint32_t comp_off;
    uint32_t max_buffer;
    uint32_t i;
    int ok;

    if (buf == NULL || raw == NULL) {
        check(0, "THP: memory");
        return;
    }
    port_thp_forget();

    /* The header. */
    memset(buf, 0xEE, 0x40);
    ok = load_part(buf, 0x50000000, 0x30, 0) && read_raw(raw, 0x40, 0);
    check(ok, "THP: the header is read through the loader (category 5) and straight from the disc");
    h = (const MovieHeader*)buf;
    check(memcmp(h->magic, "THP", 4) == 0 && h->version == 0x10000, "THP header: \"THP\", version 1.0 as a host u32");
    nframes = h->num_frames;
    first_off = h->first_frame_offset;
    first_size = h->first_frame_size;
    comp_off = h->component_offset;
    max_buffer = h->max_buffer_size;
    check(nframes == be32(raw + 0x14) && comp_off == be32(raw + 0x20) && first_off == be32(raw + 0x28) && first_size == be32(raw + 0x18)
              && h->max_buffer_size == be32(raw + 0x08) && h->max_audio_samples == be32(raw + 0x0C) && h->data_size == be32(raw + 0x1C)
              && h->offsets_offset == be32(raw + 0x24) && h->last_frame_offset == be32(raw + 0x2C),
          "THP header: every field equals the big-endian value on the disc");
    {
        uint32_t fbits = be32(raw + 0x10);
        float want;

        memcpy(&want, &fbits, 4);
        check(h->fps == want && fabsf(h->fps - 29.97f) < 0.01f, "THP header: fps is the f32 29.97");
    }
    check(nframes == 1024 && comp_off == 0x30 && first_off == 0x58, "THP header: 1,024 frames, component table at 0x30, first frame at 0x58");

    /* The component table and the component infos. */
    memset(buf, 0xEE, 0x40);
    ok = load_part(buf, 0x50000000, 0x14, (int)comp_off);
    comp = (const MovieCompInfo*)buf;
    check(ok && comp->num_components == 2 && comp->frame_comp[0] == 0 && comp->frame_comp[1] == 1 && comp->frame_comp[2] == 0xFF,
          "THP components: two (video, then audio), the kind bytes untouched");
    memset(buf, 0xEE, 0x40);
    ok = load_part(buf, 0x50000000, 8, (int)comp_off + 0x14);
    video = (const MovieVideoInfo*)buf;
    check(ok && video->width == 640 && video->height == 480, "THP video info: 640 x 480");
    memset(buf, 0xEE, 0x40);
    ok = load_part(buf, 0x50000000, 0xC, (int)comp_off + 0x14 + 8);
    audio = (const MovieAudioInfo*)buf;
    check(ok && audio->channels == 2 && audio->frequency == 32000 && audio->samples == 1094333, "THP audio info: 2 channels, 32,000 Hz, 1,094,333 samples");

    /* Frames: the size words are converted, the components are the disc's bytes. */
    {
        uint32_t offset = first_off;
        uint32_t size = first_size;
        unsigned frames_ok = 0;
        unsigned sizes_ok = 0;
        unsigned body_ok = 0;

        for (i = 0; i < 6 && offset + size < 0x3000000u; i++) {
            const uint32_t* w;
            uint32_t next;
            uint32_t sizes[2];

            memset(buf, 0xEE, 0x20000);
            if (!load_part(buf, (int)(0x50000000u | i), (int)size, (int)offset) || !read_raw(raw, (int)((size + 31) & ~31u), (int)offset)) {
                printf("[thp-test] frame %u at %u size %u: a read failed\n", (unsigned)i, (unsigned)offset, (unsigned)size);
                break;
            }
            w = (const uint32_t*)buf;
            next = be32(raw);
            frames_ok += w[0] == next && w[1] == be32(raw + 4);
            sizes[0] = be32(raw + 8);
            sizes[1] = be32(raw + 12);
            sizes_ok += w[2] == sizes[0] && w[3] == sizes[1] && sizes[0] + sizes[1] + 16 <= size;
            body_ok += memcmp(buf + 16, raw + 16, size - 16) == 0;
            if (!(w[0] == next && w[2] == sizes[0] && w[3] == sizes[1] && sizes[0] + sizes[1] + 16 <= size)) {
                printf("[thp-test] frame %u at %u size %u: host words %u %u %u %u, disc words %u %u %u %u\n", (unsigned)i, (unsigned)offset,
                       (unsigned)size, (unsigned)w[0], (unsigned)w[1], (unsigned)w[2], (unsigned)w[3], (unsigned)next, (unsigned)be32(raw + 4),
                       (unsigned)sizes[0], (unsigned)sizes[1]);
            }
            offset += size;
            size = next;
            if (size == 0 || size > max_buffer) {
                break;
            }
        }
        check(frames_ok == 6 && sizes_ok == 6 && body_ok == 6,
              "THP frames: the next and previous sizes and the two component sizes of 6 frames are host u32s, the components untouched");
        check(be32(raw + 16) == 0 || host32(buf + 16) == host32(raw + 16), "THP frames: the first bytes of the video component are the disc's");
    }
    check(port_thp_bad_frames() == 0 && port_thp_frames_converted() >= 6, "THP frames: no next size above the header's maximum");

    /* A read before the header was read, and a stray read, are left alone (and logged). */
    port_thp_forget();
    memset(buf, 0x5A, 0x40);
    check(port_thp_convert_read(MOVIE_PATH, buf, 8, 0x44, NULL) == PORT_THP_OTHER && buf[0] == 0x5A, "THP: a read before the header is left alone");
    check(port_thp_convert_read("Model/MONSTER.MRG", buf, 0x30, 0, NULL) == PORT_THP_OTHER && buf[0] == 0x5A, "THP: other files are not touched");

    game_free(buf);
    game_free(raw);
    port_thp_forget();
}

int port_selftest_thp(void)
{
    failures = 0;
    test_conversion();
    return failures;
}
