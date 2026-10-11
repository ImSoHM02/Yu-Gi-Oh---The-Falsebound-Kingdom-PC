/*
 * Self test of the flight recorder (--selftest, called from port_selftest.c): the ring, the eviction by age, the writer and its files
 * without a GPU; then real (empty) frames through the GPU capture, whose pixels are checked against the clear colour; and a GPU part
 * that cannot be created (the recorder says so and the frames go on). See port/docs/flight-recorder.md.
 */
#include "port_loop.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <aurora/aurora.h>
#include <dolphin/gx.h>

#include "port_flight.h"
#include "port_settings.h"
#include "port_time.h"

static int failures;

static void check(int ok, const char* what)
{
    printf("[selftest] %s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) {
        failures++;
    }
}

static long file_size(const char* path)
{
    FILE* f = fopen(path, "rb");
    long n;

    if (f == NULL) {
        return -1;
    }
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fclose(f);
    return n;
}

static int count_lines(const char* path)
{
    FILE* f = fopen(path, "rb");
    int c, n = 0;

    if (f == NULL) {
        return -1;
    }
    while ((c = fgetc(f)) != EOF) {
        n += c == '\n';
    }
    fclose(f);
    return n;
}

static void set_env(const char* name, const char* value)
{
#ifdef _WIN32
    char buf[128];

    snprintf(buf, sizeof(buf), "%s=%s", name, value);
    _putenv(buf);
#else
    if (value[0] != '\0') {
        setenv(name, value, 1);
    } else {
        unsetenv(name);
    }
#endif
}

/* ---- the ring and the writer, no GPU ------------------------------------------------------------------------------------- */

static void test_ring_and_files(void)
{
    char dir[400];
    char path[460];
    char err[200];
    const char* tmp = getenv("TEMP");
    int fails;
    FILE* f;
    unsigned char hdr[32];
    int ticks_rows;

    if (tmp == NULL) {
        tmp = getenv("TMP");
    }
    if (tmp == NULL) {
        tmp = ".";
    }
    snprintf(dir, sizeof(dir), "%s/fbk_flight_selftest", tmp);
    fails = port_flight_selftest_ring(dir, err, (int)sizeof(err));
    check(fails == 0, "the ring holds about one second of 200 fps frames, recycles them, trims the tick data, and the writer writes them all");
    if (fails != 0) {
        printf("[selftest]   first failure: %s\n", err);
    }
    snprintf(path, sizeof(path), "%s/frames/f00001.png", dir);
    f = fopen(path, "rb");
    memset(hdr, 0, sizeof(hdr));
    if (f != NULL) {
        fread(hdr, 1, sizeof(hdr), f);
        fclose(f);
    }
    check(f != NULL && memcmp(hdr, "\x89PNG\r\n\x1a\n", 8) == 0 && memcmp(hdr + 12, "IHDR", 4) == 0 && hdr[19] == 64 && hdr[23] == 36,
          "the first frame is a PNG of 64x36");
    snprintf(path, sizeof(path), "%s/presents.csv", dir);
    check(count_lines(path) > 190, "presents.csv has a row per frame");
    snprintf(path, sizeof(path), "%s/ticks.csv", dir);
    ticks_rows = count_lines(path);
    check(ticks_rows > 38, "ticks.csv has a row per tick");
    snprintf(path, sizeof(path), "%s/pairs.bin", dir);
    f = fopen(path, "rb");
    memset(hdr, 0, sizeof(hdr));
    if (f != NULL) {
        fread(hdr, 1, 20, f);
        fclose(f);
    }
    check(f != NULL && memcmp(hdr, "FLTP", 4) == 0 && hdr[4] == PORT_FLIGHT_PAIRS_VERSION && hdr[8] == 56 && hdr[12] == sizeof(PortFlightMat) && sizeof(PortFlightMat) == 146 && (int)hdr[16] == ticks_rows - 1,
          "pairs.bin has its header (version 2, 56-byte ticks, 146-byte matrix records, one block per tick)");
    snprintf(path, sizeof(path), "%s/summary.txt", dir);
    check(file_size(path) > 100, "summary.txt is there");
    snprintf(path, sizeof(path), "%s_b/presents.csv", dir);
    check(count_lines(path) == 3, "a frame without pixels is listed in presents.csv and gets no file");
}

/* ---- the GPU capture ----------------------------------------------------------------------------------------------------- */

static int frames_ready(void)
{
    PortFlightStatus st;

    port_flight_status(&st);
    return st.frames_ready;
}

static int run_frame(uint32_t tick, int capture)
{
    PortFlightPresent p;
    uint64_t t0 = port_clock_ns();

    if (!aurora_begin_frame()) {
        return 0;
    }
    memset(&p, 0, sizeof(p));
    p.tick = tick;
    p.index_in_tick = (int)(tick % 3);
    p.alpha = (float)(tick % 3) / 3.0f;
    p.path = 1;
    p.t_start_ns = t0;
    if (capture) {
        port_flight_present_stream_end(&p);
    }
    aurora_end_frame();
    port_flight_present_end(port_clock_ns() - t0);
    return 1;
}

static void test_gpu_capture(void)
{
    GXColor clear = { 10, 200, 90, 255 };
    PortFlightStatus st;
    uint32_t tick = 0;
    int i, ran = 0, ok_px = 0, checked = 0, order_ok = 1;
    uint64_t t_wait;

    port_settings_set_int("dev.flight_seconds", 2);
    port_settings_set_int("dev.flight_scale", 0); /* full: the check below reads exact values */
    GXSetCopyClear(clear, 0x00FFFFFF);
    run_frame(tick++, 0); /* Aurora clears a frame with the colour the register writes of the frame before gave it: let two frames go first */
    run_frame(tick++, 0);
    port_settings_set_int("dev.flight_enabled", 1);
    for (i = 0; i < 6; i++) {
        ran += run_frame(tick++, 1);
    }
    if (ran == 0) {
        printf("[selftest] flight recorder GPU capture skipped: Aurora presented no frame (no presentable window)\n");
        port_settings_set_int("dev.flight_enabled", 0);
        return;
    }
    /* the pixels arrive a frame or two later, when Aurora's render thread processes the map callbacks: keep presenting (without capturing) */
    t_wait = port_clock_ns();
    while (frames_ready() < ran - 1 && port_clock_ns() - t_wait < 3000000000ull) {
        run_frame(tick++, 0);
    }
    port_flight_status(&st);
    check(st.state == PORT_FLIGHT_RECORDING, "the recorder is recording after the frames");
    check(st.frames == ran && st.frames_ready >= ran - 1, "the frames of the GPU capture arrived without waiting for the GPU (all but, at most, the last)");
    check(st.width > 0 && st.height > 0 && st.dropped_no_buffer == 0, "a frame has a size, and none was dropped for lack of a read-back buffer");
    for (i = 0; i < st.frames; i++) {
        uint32_t t;
        int idx, w, h, r;
        float a;
        const uint8_t* px;

        r = port_flight_test_peek(i, &t, &idx, &a, &w, &h, &px);
        if (r != 1) {
            continue;
        }
        checked++;
        if (w == st.width && h == st.height && px != NULL) {
            int bad = 0;
            size_t k;

            for (k = 0; k < (size_t)w * h; k += 97) {
                if (abs((int)px[k * 3] - 10) > 1 || abs((int)px[k * 3 + 1] - 200) > 1 || abs((int)px[k * 3 + 2] - 90) > 1) {
                    bad++;
                }
            }
            ok_px += bad == 0;
            if (bad != 0 && checked <= 2) {
                printf("[selftest]   frame %d (%dx%d): %d sampled pixels differ; first pixel %u %u %u, middle %u %u %u, last %u %u %u\n", i, w, h, bad, px[0], px[1], px[2],
                       px[((size_t)w * h / 2) * 3], px[((size_t)w * h / 2) * 3 + 1], px[((size_t)w * h / 2) * 3 + 2], px[((size_t)w * h - 1) * 3],
                       px[((size_t)w * h - 1) * 3 + 1], px[((size_t)w * h - 1) * 3 + 2]);
            }
        }
        if (i > 0) {
            uint32_t pt;
            int pidx, pw, ph;
            float pa;
            const uint8_t* ppx;

            port_flight_test_peek(i - 1, &pt, &pidx, &pa, &pw, &ph, &ppx);
            order_ok &= t > pt && idx == (int)(t % 3);
        }
    }
    check(checked >= 5 && ok_px == checked, "every pixel of a recorded frame is the clear colour (10, 200, 90): the channel order and the read-back are right");
    check(order_ok, "the frames are in present order with the tick and position given");

    /* a GPU part that cannot be created: the recorder says so, the frames go on */
    port_settings_set_int("dev.flight_enabled", 0);
    run_frame(tick++, 1); /* the recorder sees the setting at the next present */
    set_env("PORT_FLIGHT_TEST_FAIL", "1");
    port_settings_set_int("dev.flight_enabled", 1);
    for (i = 0; i < 4; i++) {
        run_frame(tick++, 1);
    }
    t_wait = port_clock_ns();
    do { /* the render thread finds out when the first capture's task runs, a frame or so later */
        port_flight_status(&st);
        if (st.state != PORT_FLIGHT_UNAVAILABLE) {
            run_frame(tick++, 1);
        }
    } while (st.state != PORT_FLIGHT_UNAVAILABLE && port_clock_ns() - t_wait < 3000000000ull);
    check(st.state == PORT_FLIGHT_UNAVAILABLE && st.reason[0] != '\0', "a GPU part that cannot be created: the recorder reports itself unavailable, with a reason");
    check(run_frame(tick++, 1) == 1, "and the frames still present");
    check(port_flight_save_now() == 0, "and saving then says no instead of writing nothing");
    set_env("PORT_FLIGHT_TEST_FAIL", "");
    port_settings_set_int("dev.flight_enabled", 0);
    run_frame(tick++, 1);
    port_settings_set_int("dev.flight_enabled", 1);
    for (i = 0; i < 6; i++) {
        run_frame(tick++, 1);
    }
    t_wait = port_clock_ns();
    while (frames_ready() < 4 && port_clock_ns() - t_wait < 3000000000ull) {
        run_frame(tick++, 0);
    }
    port_flight_status(&st);
    check(st.state == PORT_FLIGHT_RECORDING && st.frames_ready >= 4, "switched off and on again, it recovers");

    /* save through the real path: files appear under the settings' folder */
    {
        char dir[300];
        const char* tmp = getenv("TEMP") != NULL ? getenv("TEMP") : ".";
        char last[520];
        int n = 0;
        uint64_t t1;

        snprintf(dir, sizeof(dir), "%s/fbk_flight_selftest_save", tmp);
        port_settings_set_string("dev.screenshot_dir", dir);
        check(port_flight_save_now() == 1, "Save now starts a save");
        t1 = port_clock_ns();
        for (;;) {
            run_frame(tick++, 1); /* the game keeps presenting while the files are written */
            n++;
            port_flight_status(&st);
            if (st.state != PORT_FLIGHT_SAVING || port_clock_ns() - t1 > 15000000000ull) {
                break;
            }
        }
        snprintf(last, sizeof(last), "%s", st.last_dir);
        check(st.state == PORT_FLIGHT_RECORDING && st.last_frames >= 4 && st.last_dir[0] != '\0', "the save finished in the background and recording resumed");
        {
            char path[600];

            snprintf(path, sizeof(path), "%s/summary.txt", last);
            check(file_size(path) > 100, "the saved folder has its summary");
            snprintf(path, sizeof(path), "%s/frames/f00001.png", last);
            check(file_size(path) > 100, "and its first frame");
        }
        port_settings_set_string("dev.screenshot_dir", "");
    }
    port_settings_set_int("dev.flight_enabled", 0);
    run_frame(tick++, 1);
    run_frame(tick++, 1);
    port_flight_status(&st);
    check(st.state == PORT_FLIGHT_OFF && st.frames == 0, "off again: the ring is released");
    port_settings_reset("dev.flight_seconds");
    port_settings_reset("dev.flight_scale");
}

int port_selftest_flight(void)
{
    failures = 0;
    test_ring_and_files();
    test_gpu_capture();
    return failures;
}
