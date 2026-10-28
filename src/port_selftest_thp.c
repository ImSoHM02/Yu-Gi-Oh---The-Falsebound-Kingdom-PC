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

#include <aurora/aurora.h>
#include <dolphin/dvd.h>
#include <game/dvd_file.h>
#include <game/sound_if.h>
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

    if (dvd_request_queue(id, 0, MOVIE_PATH, buf, size, offset, probe_cb, &p) == NULL) {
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

/* ---- the player, run on the real opening movie ----------------------------------------------------------------------- */

/* Independent DSP-ADPCM decoder for one channel of a THP audio record (written from the format, not from Aurora's code). */
static void ref_decode_channel(const uint8_t* data, uint32_t n, const int16_t coef[8][2], int yn1, int yn2, int16_t* out)
{
    uint32_t pos = 0;
    uint32_t nib = 0;
    unsigned pred = 0;
    unsigned scale = 0;
    uint32_t i;

    for (i = 0; i < n; i++) {
        int s;
        long long acc;
        long long v;

        if ((nib & 15) == 0) {
            pred = (data[pos] >> 4) & 7;
            scale = data[pos] & 15;
            pos++;
            nib += 2;
        }
        s = (nib & 1) ? (data[pos++] & 15) : (data[pos] >> 4);
        nib++;
        if (s >= 8) {
            s -= 16;
        }
        acc = (long long)coef[pred][1] * yn2 + (long long)coef[pred][0] * yn1 + ((long long)s * (1LL << scale)) * 2048;
        v = acc * 32 + 0x8000;
        v = v < -2147483648LL ? -2147483648LL : v > 2147483647LL ? 2147483647LL : v;
        out[i] = (int16_t)(v >> 16);
        yn2 = yn1;
        yn1 = out[i];
    }
}

/* The audio of one movie frame as the file holds it (two components: video, then audio): left = the record's first channel,
 * right = its second. `frame` is the disc's bytes, big-endian. */
static uint32_t ref_frame_audio(const uint8_t* frame, int16_t* left, int16_t* right)
{
    const uint8_t* audio = frame + 8 + 4 * 2 + be32(frame + 8); /* behind the header words and the video component */
    uint32_t next = be32(audio);
    uint32_t n = be32(audio + 4);
    int16_t lc[8][2];
    int16_t rc[8][2];
    int i;

    for (i = 0; i < 16; i++) {
        lc[i / 2][i % 2] = (int16_t)(((unsigned)audio[8 + 2 * i] << 8) | audio[9 + 2 * i]);
        rc[i / 2][i % 2] = (int16_t)(((unsigned)audio[40 + 2 * i] << 8) | audio[41 + 2 * i]);
    }
    ref_decode_channel(audio + 80, n, lc, (int16_t)(((unsigned)audio[72] << 8) | audio[73]), (int16_t)(((unsigned)audio[74] << 8) | audio[75]), left);
    if (next != 0) {
        ref_decode_channel(audio + 80 + next, n, rc, (int16_t)(((unsigned)audio[76] << 8) | audio[77]), (int16_t)(((unsigned)audio[78] << 8) | audio[79]), right);
    } else {
        memcpy(right, left, n * sizeof(int16_t));
    }
    return n;
}

#define MOVIE_STATE() (&((MoviePlayer*)(game_arena_base + MOVIE_ARENA_OFFSET))->st)
extern s32 movie_active[2];
#define SKIP_FRAMES 262   /* the movie is silent for its first 8 s (frame 240); frames from 262 on carry the music */
#define CHECK_FRAMES 20
#define GOT_MAX (32000 * 16)

static void test_player(void)
{
    const MovieState* st = MOVIE_STATE();
    int mode = snd_is_active() != 0 ? 1 : 0;
    uint8_t* raw = (uint8_t*)game_alloc(0x40000);
    int16_t* expect_l = (int16_t*)calloc(4096 * (CHECK_FRAMES + 2), sizeof(int16_t));
    int16_t* expect_r = (int16_t*)calloc(4096 * (CHECK_FRAMES + 2), sizeof(int16_t));
    int16_t* got_l = (int16_t*)calloc(GOT_MAX, sizeof(int16_t));
    int16_t* got_r = (int16_t*)calloc(GOT_MAX, sizeof(int16_t));
    uint32_t got = 0;
    uint32_t exp_n = 0;
    uint32_t ax_before;
    int ticks = 0;
    int decoded = 0;
    int i;

    if (raw == NULL || expect_l == NULL || expect_r == NULL || got_l == NULL || got_r == NULL) {
        check(0, "THP player: memory");
        return;
    }
    port_thp_forget();
    if (movie_active[0] != 0) {
        /* game_init entered the title scene, which brought a player up for its opening movie (and opened nothing yet): shut it down
         * first, as fn_800CBFC0 does when the scene ends. Bringing a player up twice would chain its callback to itself. */
        movie_shutdown();
    }
    check(movie_init(mode) == 1 && movie_active[0] == 1,
          "THP player: movie_init brings the player up (AIRegisterDMACallback returns the sound driver's callback in mode 1)");
    check(movie_open(0, 0) == 1, "THP player: movie_open opens the opening movie");
    check(st->stage == MOVIE_STAGE_OPEN, "THP player: stage 2 (open) before anything ran");
    port_dvd_pump();
    check(st->stage == MOVIE_STAGE_PLAYING && !st->error,
          "THP player: one loader pass runs the thread through the header, the component table, the infos and the first 20 frames to the playing state");
    check(movie_get_frame_count() == 1024 && st->video.width == 640 && st->video.height == 480 && st->has_audio, "THP player: 1,024 frames, 640 x 480, with audio");
    ax_before = port_ax_frame_count();

    /* Play 9.6 s of the movie: per game tick one frame and 6 or 7 AI ticks (the retrace accumulator of snd_ax.cpp). Collect what the
     * player programs into the AI (the buffer AIInitDMA was given last, right then left) from the first tick with audio on. */
    {
        uint32_t acc = 0;
        int audio_on = 0;

        for (i = 0; i < 288 && !st->error; i++) {
            int n;

            if (movie_update()) {
                decoded++;
            }
            if (!audio_on && movie_get_cur_frame() > 0) {
                movie_set_audio_on(1); /* the title does this when the movie is past frame 0 */
                audio_on = 1;
            }
            acc += PORT_AX_FRAMES_PER_SEC * 2; /* two retraces per game frame */
            for (n = (int)(acc / 60), acc %= 60; n > 0; n--) {
                const int16_t* buf;

                port_ai_tick();
                ticks++;
                buf = (const int16_t*)port_AIGetDMAStartPtr(); /* THP programmed its own buffer in this tick's callback */
                if (audio_on && got + 160 <= GOT_MAX) {
                    int j;

                    for (j = 0; j < 160; j++) {
                        got_r[got + j] = buf[2 * j];
                        got_l[got + j] = buf[2 * j + 1];
                    }
                    got += 160;
                }
            }
            port_dvd_pump();
            /* The window keeps being pumped: a window that is not pumped for several seconds is one that Windows calls "not
             * responding", and the keyboard test that follows (port_selftest_input.c) then misses its first key (found with a
             * plain four second sleep in this place). */
            aurora_update();
        }
    }
    check(decoded >= 280 && !st->error, "THP player: 280 frames decoded in 288 game ticks, no error");
    check(port_ax_frame_count() - ax_before == (uint32_t)ticks, "THP player: the sound driver's AX frame ran once per AI tick while the player was chained to it");
    check(port_thp_bad_frames() == 0, "THP player: no frame named a next frame bigger than the header's maximum");

    /* The audio: frames SKIP_FRAMES.. of the file, decoded independently, against what the AI was programmed with. */
    {
        uint32_t off = 0x58;
        uint32_t size = 6752;
        uint32_t found = 0;
        uint32_t k;
        int f;

        for (f = 0; f < SKIP_FRAMES + CHECK_FRAMES; f++) {
            if (!read_raw(raw, (int)((size + 31) & ~31u), (int)off)) {
                break;
            }
            if (f >= SKIP_FRAMES) {
                exp_n += ref_frame_audio(raw, expect_l + exp_n, expect_r + exp_n);
            }
            off += size;
            size = be32(raw);
        }
        /* The output starts with sample 0 of the movie when the audio was switched on. The position of frame SKIP_FRAMES in it is found by
         * scanning for a stretch of the decode that is not silent (the sample counts of the frames before it are not summed up: that
         * would take them from the file's own words), then every sample of the 20 frames is compared at that offset. */
        uint32_t e0 = 0;
        uint32_t same = 0;
        uint32_t i2;

        while (e0 + 2000 < exp_n && (expect_l[e0] < 200 && expect_l[e0] > -200)) {
            e0++;
        }
        for (k = 0; k + 2000 <= got && !found; k++) {
            if (memcmp(got_l + k, expect_l + e0, 2000 * sizeof(int16_t)) == 0 && memcmp(got_r + k, expect_r + e0, 2000 * sizeof(int16_t)) == 0) {
                found = k + 1;
            }
        }
        check(found != 0 && exp_n > 2000,
              "THP player: the movie's audio as the AI is programmed with it (sound driver silent) equals an independent decode of the file, both channels");
        if (found != 0) {
            int64_t delta = (int64_t)(found - 1) - (int64_t)e0; /* index in the AI's stream = index in the decode + delta */

            for (i2 = 0; i2 < exp_n; i2++) {
                int64_t g = (int64_t)i2 + delta;

                if (g >= 0 && g < (int64_t)got && got_l[g] == expect_l[i2] && got_r[g] == expect_r[i2]) {
                    same++;
                }
            }
            printf("[thp-test] the AI's stream equals the independent decode of frames %d..%d for %u of %u samples (frame %d starts at sample %lld = %.2f s into the movie)\n",
                   SKIP_FRAMES, SKIP_FRAMES + CHECK_FRAMES - 1, (unsigned)same, (unsigned)exp_n, SKIP_FRAMES, (long long)delta, (double)delta / 32000.0);
            check(same == exp_n, "THP player: and all 20 frames of it agree, sample for sample, both channels");
        }
    }

    /* Pause, stop, shut down: the AI goes back to the sound driver alone. */
    check(movie_set_paused(1) == 1 && st->paused, "THP player: movie_set_paused pauses");
    check(movie_update() == 0, "THP player: a paused player decodes nothing");
    check(movie_set_paused(0) == 1 && !st->paused, "THP player: and resumes");
    check(movie_stop() == 1 && st->stage == MOVIE_STAGE_STOPPED, "THP player: movie_stop stops (stage 1)");
    check(movie_shutdown() == 1 && movie_active[0] == 0, "THP player: movie_shutdown shuts the player down");
    ax_before = port_ax_frame_count();
    for (i = 0; i < 20; i++) {
        port_ai_tick();
    }
    check(port_ax_frame_count() - ax_before == 20, "THP player: after the shutdown every AI tick is the sound driver's AX frame again");
    port_dvd_pump();
    port_thp_forget();
    free(expect_l);
    free(expect_r);
    free(got_l);
    free(got_r);
    game_free(raw);
}

int port_selftest_thp(void)
{
    failures = 0;
    test_conversion();
    if (getenv("PORT_SKIP_THP_PLAYER_TEST") == NULL) {
        test_player();
    }
    return failures;
}
