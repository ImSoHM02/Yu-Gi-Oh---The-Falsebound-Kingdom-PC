/*
 * The flight recorder's writer (port/docs/flight-recorder.md): turns what the ring held into a folder.
 *
 *   flight/<date-time>/
 *     summary.txt     what was recorded, the settings, the counters
 *     presents.csv    one row per presented frame: tick, position in the tick, alpha, timing, the frame's file
 *     ticks.csv       one row per game tick: pairing totals, camera motion
 *     pairs.bin       every matrix write of every tick with its pairing (binary; layout in the doc, read by port/tools/flight_view.py)
 *     frames/f00001.png ...   the frames, oldest first, numbered like presents.csv's n column
 *
 * Runs on a background thread (port_flight.cpp starts it); the PNG encoding is spread over a few more.
 */
#include "port_flight_internal.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <thread>

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_timer.h>

#ifdef PORT_FLIGHT_HAVE_ZLIB
#include <zlib.h>
#endif

namespace flight {

namespace {

uint32_t g_crc_table[256];

void crc_init()
{
    if (g_crc_table[1] != 0) {
        return;
    }
    for (uint32_t n = 0; n < 256; n++) {
        uint32_t c = n;

        for (int k = 0; k < 8; k++) {
            c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        }
        g_crc_table[n] = c;
    }
}

uint32_t crc_update(uint32_t crc, const uint8_t* buf, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        crc = g_crc_table[(crc ^ buf[i]) & 0xFF] ^ (crc >> 8);
    }
    return crc;
}

void put_be32(uint8_t* p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

void add_chunk(std::vector<uint8_t>& out, const char* type, const uint8_t* data, size_t len)
{
    uint8_t hdr[8];
    uint8_t tail[4];
    uint32_t crc;

    put_be32(hdr, (uint32_t)len);
    memcpy(hdr + 4, type, 4);
    out.insert(out.end(), hdr, hdr + 8);
    if (len != 0) {
        out.insert(out.end(), data, data + len);
    }
    crc = crc_update(0xFFFFFFFFu, (const uint8_t*)type, 4);
    crc = crc_update(crc, data, len) ^ 0xFFFFFFFFu;
    put_be32(tail, crc);
    out.insert(out.end(), tail, tail + 4);
}

bool write_file(const std::string& path, const void* data, size_t len)
{
    SDL_IOStream* io = SDL_IOFromFile(path.c_str(), "wb");
    bool ok;

    if (io == nullptr) {
        return false;
    }
    ok = len == 0 || SDL_WriteIO(io, data, len) == len;
    return SDL_CloseIO(io) && ok;
}

bool write_text(const std::string& path, const std::string& text)
{
    return write_file(path, text.data(), text.size());
}

} // namespace

bool encode_png_rgb(const uint8_t* rgb, int w, int h, std::vector<uint8_t>& out)
{
    static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
    const size_t stride = (size_t)w * 3;
    const size_t raw_len = (stride + 1) * (size_t)h;
    std::vector<uint8_t> raw(raw_len);
    uint8_t ihdr[13];

    crc_init();
    for (int y = 0; y < h; y++) {
        const uint8_t* in = rgb + (size_t)y * stride;
        uint8_t* o = raw.data() + (size_t)y * (stride + 1);

        o[0] = 1; /* filter: Sub */
        for (size_t i = 0; i < stride; i++) {
            o[1 + i] = (uint8_t)(in[i] - (i >= 3 ? in[i - 3] : 0));
        }
    }
    std::vector<uint8_t> z;
#ifdef PORT_FLIGHT_HAVE_ZLIB
    {
        uLongf zlen = compressBound((uLong)raw_len);

        z.resize(zlen);
        if (compress2(z.data(), &zlen, raw.data(), (uLong)raw_len, 3) != Z_OK) {
            return false;
        }
        z.resize(zlen);
    }
#else
    {
        uint32_t a = 1, b = 0;
        size_t off = 0;

        z.push_back(0x78);
        z.push_back(0x01);
        while (off < raw_len) {
            size_t n = std::min<size_t>(raw_len - off, 65535);

            z.push_back((off + n == raw_len) ? 1 : 0);
            z.push_back((uint8_t)(n & 0xFF));
            z.push_back((uint8_t)(n >> 8));
            z.push_back((uint8_t)(~n & 0xFF));
            z.push_back((uint8_t)((~n >> 8) & 0xFF));
            z.insert(z.end(), raw.begin() + (long)off, raw.begin() + (long)(off + n));
            for (size_t i = 0; i < n; i++) {
                a = (a + raw[off + i]) % 65521u;
                b = (b + a) % 65521u;
            }
            off += n;
        }
        uint8_t ad[4];

        put_be32(ad, (b << 16) | a);
        z.insert(z.end(), ad, ad + 4);
    }
#endif
    out.clear();
    out.insert(out.end(), sig, sig + 8);
    put_be32(ihdr, (uint32_t)w);
    put_be32(ihdr + 4, (uint32_t)h);
    ihdr[8] = 8;
    ihdr[9] = 2; /* RGB */
    ihdr[10] = ihdr[11] = ihdr[12] = 0;
    add_chunk(out, "IHDR", ihdr, 13);
    add_chunk(out, "IDAT", z.data(), z.size());
    add_chunk(out, "IEND", nullptr, 0);
    return true;
}

namespace {

template <typename T>
void put(std::vector<uint8_t>& v, const T& x)
{
    const uint8_t* p = (const uint8_t*)&x;

    v.insert(v.end(), p, p + sizeof(T));
}

std::string fmt(const char* f, ...) __attribute__((format(printf, 1, 2)));
std::string fmt(const char* f, ...)
{
    char buf[1024];
    va_list ap;

    va_start(ap, f);
    vsnprintf(buf, sizeof(buf), f, ap);
    va_end(ap);
    return buf;
}

} // namespace

SaveResult write_recording(const SaveJob& job)
{
    SaveResult res;
    const uint64_t t_begin = SDL_GetTicksNS();
    const std::string frames_dir = job.dir + "/frames";
    const size_t n = job.frames.size();
    std::vector<int> has_px(n, 0);
    uint64_t t0 = n != 0 ? job.frames.front()->t_start_ns : 0;

    if (!SDL_CreateDirectory(job.dir.c_str()) || !SDL_CreateDirectory(frames_dir.c_str())) {
        res.message = "Could not create " + job.dir;
        return res;
    }
    for (size_t i = 0; i < n; i++) {
        has_px[i] = job.frames[i]->state.load(std::memory_order_acquire) == ES_READY && job.frames[i]->px != nullptr;
    }

    /* frames: a few threads, each takes the next frame */
    std::atomic<size_t> next{ 0 };
    std::atomic<int> written{ 0 }, failed{ 0 };
    unsigned hw = std::thread::hardware_concurrency();
    unsigned nthreads = std::max(1u, std::min(8u, hw / 2));
    std::vector<std::thread> pool;

    for (unsigned t = 0; t < nthreads; t++) {
        pool.emplace_back([&] {
            std::vector<uint8_t> png;

            for (;;) {
                size_t i = next.fetch_add(1);

                if (i >= n) {
                    return;
                }
                if (!has_px[i]) {
                    continue;
                }
                const Entry* e = job.frames[i];
                char name[64];

                snprintf(name, sizeof(name), "/f%05d.png", (int)i + 1);
                if (encode_png_rgb(e->px, (int)e->w, (int)e->h, png) && write_file(frames_dir + name, png.data(), png.size())) {
                    written++;
                } else {
                    failed++;
                }
            }
        });
    }

    /* presents.csv */
    {
        std::string csv = "n,file,seq,tick,index_in_tick,path,alpha,interpolated,t_ms,begin_wait_ms,total_ms,gap_ms,done_ms,width,height,note\n";

        for (size_t i = 0; i < n; i++) {
            const Entry* e = job.frames[i];
            uint64_t done = e->gpu_done_ns.load();
            double gap = i > 0 ? (double)(e->t_start_ns - job.frames[i - 1]->t_start_ns) * 1e-6 : 0.0;

            csv += fmt("%d,%s,%llu,%u,%d,%s,%.4f,%d,%.3f,%.3f,%.3f,%.3f,%s,%u,%u,%s\n", (int)i + 1,
                       has_px[i] ? fmt("frames/f%05d.png", (int)i + 1).c_str() : "", (unsigned long long)e->seq, e->tick, e->index_in_tick,
                       e->path == 1 ? "framegen" : "live", (double)e->alpha, e->interpolated, (double)(e->t_start_ns - t0) * 1e-6,
                       (double)e->begin_wait_ns * 1e-6, (double)e->total_ns * 1e-6, gap,
                       done != 0 ? fmt("%.3f", ((double)done - (double)t0) * 1e-6).c_str() : "", e->w, e->h,
                       has_px[i] ? "" : (e->failure != nullptr ? e->failure : "the pixels had not arrived"));
        }
        write_text(job.dir + "/presents.csv", csv);
    }

    /* ticks.csv and pairs.bin */
    {
        std::string csv = "tick,scene,interp,cut,camera,walked,carried,stream_bytes,mats,pairs,moving,jumps,cam_rot_deg,cam_rel_trans,cam_inliers,cam_samples,t_ms,presents\n";
        std::vector<uint8_t> bin;

        bin.insert(bin.end(), { 'F', 'L', 'T', 'P' });
        put<uint32_t>(bin, PORT_FLIGHT_PAIRS_VERSION);
        put<uint32_t>(bin, (uint32_t)sizeof(PortFlightTick));
        put<uint32_t>(bin, (uint32_t)sizeof(PortFlightMat));
        put<uint32_t>(bin, (uint32_t)job.ticks.size());
        for (const TickBlock& tb : job.ticks) {
            int presents = 0;

            for (const Entry* e : job.frames) {
                presents += e->tick == tb.t.tick;
            }
            csv += fmt("%u,%d,%d,%d,%d,%d,%d,%u,%u,%d,%d,%d,%.3f,%.4f,%d,%d,%.3f,%d\n", tb.t.tick, tb.t.scene, (tb.t.flags & PORT_FLIGHT_TF_INTERP) != 0,
                       (tb.t.flags & PORT_FLIGHT_TF_CUT) != 0, (tb.t.flags & PORT_FLIGHT_TF_CAMERA) != 0, (tb.t.flags & PORT_FLIGHT_TF_WALKED) != 0,
                       (tb.t.flags & PORT_FLIGHT_TF_CARRIED) != 0, tb.t.stream_bytes, tb.t.nmats, tb.t.pairs, tb.t.moving, tb.t.jumps,
                       (double)tb.t.cam_rot_deg, (double)tb.t.cam_rel_trans, tb.t.cam_inliers, tb.t.cam_samples,
                       tb.t.t_ns >= t0 ? (double)(tb.t.t_ns - t0) * 1e-6 : -(double)(t0 - tb.t.t_ns) * 1e-6, presents);
            put(bin, tb.t);
            if (!tb.mats.empty()) {
                const uint8_t* p = (const uint8_t*)tb.mats.data();

                bin.insert(bin.end(), p, p + tb.mats.size() * sizeof(PortFlightMat));
            }
        }
        write_text(job.dir + "/ticks.csv", csv);
        write_file(job.dir + "/pairs.bin", bin.data(), bin.size());
    }

    for (auto& t : pool) {
        t.join();
    }

    /* summary.txt */
    {
        std::string s = "Flight recorder\n===============\n";
        double span = n >= 2 ? (double)(job.frames.back()->t_start_ns - job.frames.front()->t_start_ns) * 1e-9 : 0.0;
        int live = 0, gen = 0;

        for (const Entry* e : job.frames) {
            (e->path == 1 ? gen : live)++;
        }
        s += fmt("frames: %d (%d with pixels, %d without), %d from frame generation and %d from the live 30 Hz path\n", (int)n, written.load(), (int)n - written.load(), gen, live);
        if (n > 0) {
            s += fmt("size of a frame: %ux%u\n", job.frames.front()->w, job.frames.front()->h);
        }
        s += fmt("covers %.3f s, %.1f frames per second on average\n", span, span > 0 ? (double)(n - 1) / span : 0.0);
        s += fmt("ticks with pairing data: %d\n", (int)job.ticks.size());
        s += job.recorder_note;
        s += fmt("cost: %.3f ms per present on the game thread, %.3f ms to record the capture on the render thread\n", job.game_ms, job.gpu_ms);
        s += "\nsettings of this run\n";
        for (const auto& kv : job.settings) {
            s += "  " + kv.first + " = " + kv.second + "\n";
        }
        s += "\nfiles\n  presents.csv  one row per frame; ticks.csv  one row per game tick; pairs.bin  the matrix pairing (see port/docs/flight-recorder.md)\n";
        s += "  frames/       the frames as PNG, named like the n column of presents.csv\n";
        s += "\nview it\n  python port/tools/flight_view.py <this folder>\n";
        write_text(job.dir + "/summary.txt", s);
    }
    res.frames_written = written.load();
    res.frames_without_pixels = (int)n - written.load();
    res.ok = failed.load() == 0;
    if (res.ok) {
        res.message = fmt("Saved %d frames to %s in %.1f s", res.frames_written, job.dir.c_str(), (double)(SDL_GetTicksNS() - t_begin) * 1e-9);
        if (res.frames_without_pixels > 0) {
            res.message += fmt(" (%d without pixels)", res.frames_without_pixels);
        }
    } else {
        res.message = fmt("Could not write all frames to %s (%d failed)", job.dir.c_str(), failed.load());
    }
    return res;
}

} // namespace flight
