/*
 * Model import, textures: a PNG reader (8-bit and 16-bit greyscale, grey+alpha, RGB, RGBA and palette images, not interlaced)
 * and encoders to the GameCube texture formats the game's models use (CMPR with optional 1-bit alpha, RGB5A3, RGBA8), with box-
 * filtered mipmaps. The encoders write the big-endian tiled layout the GPU reads (the decoder is mv_texdec.c).
 * See port/modelview/IMPORT.md "Textures".
 */
#include "mv_texenc.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <zlib.h>

static uint32_t rd32(const uint8_t* p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static int paeth(int a, int b, int c)
{
    int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);

    return (pa <= pb && pa <= pc) ? a : (pb <= pc ? b : c);
}

int mv_png_read_mem(const uint8_t* d, size_t n, MvImage* out, char* err, int err_size)
{
    uint32_t w = 0, h = 0;
    int depth = 0, ctype = -1, interlace = 0;
    uint8_t* idat = NULL;
    size_t idat_n = 0, pos = 8;
    uint8_t pal[256 * 4];
    int n_pal = 0, chans, bpp;
    size_t stride, raw_n;
    uint8_t* raw;
    uint32_t x, y;

    memset(pal, 255, sizeof(pal));
    memset(out, 0, sizeof(*out));
    if (n < 8 || memcmp(d, "\x89PNG\r\n\x1a\n", 8) != 0) {
        snprintf(err, (size_t)err_size, "not a PNG file (JPEG and other formats are not supported: save the texture as PNG)");
        return 0;
    }
    while (pos + 12 <= n) {
        uint32_t len = rd32(d + pos);
        const uint8_t* t = d + pos + 4;
        const uint8_t* c = d + pos + 8;

        if (pos + 12 + (size_t)len > n) {
            break;
        }
        if (memcmp(t, "IHDR", 4) == 0 && len >= 13) {
            w = rd32(c);
            h = rd32(c + 4);
            depth = c[8];
            ctype = c[9];
            interlace = c[12];
        } else if (memcmp(t, "PLTE", 4) == 0) {
            uint32_t i;

            n_pal = (int)(len / 3);
            for (i = 0; i < (uint32_t)n_pal && i < 256; i++) {
                pal[i * 4] = c[i * 3];
                pal[i * 4 + 1] = c[i * 3 + 1];
                pal[i * 4 + 2] = c[i * 3 + 2];
            }
        } else if (memcmp(t, "tRNS", 4) == 0 && ctype == 3) {
            uint32_t i;

            for (i = 0; i < len && i < 256; i++) {
                pal[i * 4 + 3] = c[i];
            }
        } else if (memcmp(t, "IDAT", 4) == 0) {
            idat = (uint8_t*)realloc(idat, idat_n + len + 1);
            memcpy(idat + idat_n, c, len);
            idat_n += len;
        } else if (memcmp(t, "IEND", 4) == 0) {
            break;
        }
        pos += 12 + len;
    }
    if (w == 0 || h == 0 || w > 8192 || h > 8192 || idat == NULL) {
        snprintf(err, (size_t)err_size, "PNG without image data");
        free(idat);
        return 0;
    }
    if (interlace != 0 || (depth != 8 && depth != 16) || (ctype == 3 && depth != 8)) {
        snprintf(err, (size_t)err_size, "PNG is interlaced or not 8/16 bits per channel (re-save it as a plain 8-bit PNG)");
        free(idat);
        return 0;
    }
    chans = ctype == 0 ? 1 : ctype == 2 ? 3 : ctype == 3 ? 1 : ctype == 4 ? 2 : ctype == 6 ? 4 : 0;
    if (chans == 0) {
        snprintf(err, (size_t)err_size, "PNG colour type %d is not supported", ctype);
        free(idat);
        return 0;
    }
    bpp = chans * (depth / 8);
    stride = (size_t)w * (size_t)bpp;
    raw_n = (stride + 1) * h;
    raw = (uint8_t*)malloc(raw_n);
    {
        z_stream z;
        int r;

        memset(&z, 0, sizeof(z));
        inflateInit(&z);
        z.next_in = idat;
        z.avail_in = (uInt)idat_n;
        z.next_out = raw;
        z.avail_out = (uInt)raw_n;
        r = inflate(&z, Z_FINISH);
        inflateEnd(&z);
        free(idat);
        if ((r != Z_STREAM_END && r != Z_OK && r != Z_BUF_ERROR) || z.total_out != raw_n) {
            snprintf(err, (size_t)err_size, "PNG data is damaged");
            free(raw);
            return 0;
        }
    }
    /* unfilter in place */
    for (y = 0; y < h; y++) {
        uint8_t* row = raw + y * (stride + 1);
        uint8_t* cur = row + 1;
        const uint8_t* prev = y > 0 ? raw + (y - 1) * (stride + 1) + 1 : NULL;
        int f = row[0];
        size_t i;

        for (i = 0; i < stride; i++) {
            int a = i >= (size_t)bpp ? cur[i - (size_t)bpp] : 0;
            int b = prev != NULL ? prev[i] : 0;
            int c = (prev != NULL && i >= (size_t)bpp) ? prev[i - (size_t)bpp] : 0;

            switch (f) {
            case 1: cur[i] = (uint8_t)(cur[i] + a); break;
            case 2: cur[i] = (uint8_t)(cur[i] + b); break;
            case 3: cur[i] = (uint8_t)(cur[i] + ((a + b) >> 1)); break;
            case 4: cur[i] = (uint8_t)(cur[i] + paeth(a, b, c)); break;
            default: break;
            }
        }
    }
    out->w = (int)w;
    out->h = (int)h;
    out->rgba = (uint8_t*)malloc((size_t)w * h * 4);
    for (y = 0; y < h; y++) {
        const uint8_t* s = raw + y * (stride + 1) + 1;

        for (x = 0; x < w; x++) {
            uint8_t* o = out->rgba + ((size_t)y * w + x) * 4;
            int step = depth / 8; /* 16-bit: take the high byte */
            const uint8_t* px = s + (size_t)x * (size_t)bpp;

            switch (ctype) {
            case 0: o[0] = o[1] = o[2] = px[0]; o[3] = 255; break;
            case 2: o[0] = px[0]; o[1] = px[step]; o[2] = px[2 * step]; o[3] = 255; break;
            case 3: memcpy(o, pal + (size_t)px[0] * 4, 4); break;
            case 4: o[0] = o[1] = o[2] = px[0]; o[3] = px[step]; break;
            default: o[0] = px[0]; o[1] = px[step]; o[2] = px[2 * step]; o[3] = px[3 * step]; break;
            }
        }
    }
    (void)n_pal;
    free(raw);
    return 1;
}

int mv_png_read(const char* path, MvImage* out, char* err, int err_size)
{
    FILE* f = fopen(path, "rb");
    long n;
    uint8_t* d;
    int ok;

    if (f == NULL) {
        snprintf(err, (size_t)err_size, "cannot open %s", path);
        return 0;
    }
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    d = (uint8_t*)malloc((size_t)n + 1);
    if (fread(d, 1, (size_t)n, f) != (size_t)n) {
        n = 0;
    }
    fclose(f);
    ok = mv_png_read_mem(d, (size_t)n, out, err, err_size);
    free(d);
    return ok;
}

/* ---- encoders ------------------------------------------------------------------------------------------------------- */

static void put16(uint8_t* p, unsigned v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static const uint8_t* px(const uint8_t* rgba, int w, int h, int x, int y)
{
    if (x >= w) x = w - 1;
    if (y >= h) y = h - 1;
    return rgba + ((size_t)y * (size_t)w + (size_t)x) * 4;
}

static unsigned rgb565(int r, int g, int b)
{
    return (unsigned)(((r * 31 + 127) / 255) << 11 | ((g * 63 + 127) / 255) << 5 | ((b * 31 + 127) / 255));
}

static void unpack565(unsigned c, int* rgb)
{
    int r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;

    rgb[0] = (r << 3) | (r >> 2);
    rgb[1] = (g << 2) | (g >> 4);
    rgb[2] = (b << 3) | (b >> 2);
}

/* one 4x4 DXT1-style sub-block: endpoints along the principal axis (refined by a few least-squares passes) */
static void cmpr_block(const uint8_t* rgba, int w, int h, int bx, int by, uint8_t out[8])
{
    float c[16][3], mean[3] = { 0, 0, 0 };
    int trans[16], n_op = 0, any_trans = 0, i, k;
    unsigned c0, c1;
    int pal[4][3];
    uint32_t bits = 0;

    for (i = 0; i < 16; i++) {
        const uint8_t* p = px(rgba, w, h, bx + (i & 3), by + (i >> 2));

        trans[i] = p[3] < 128;
        any_trans |= trans[i];
        for (k = 0; k < 3; k++) {
            c[i][k] = p[k];
        }
        if (!trans[i]) {
            for (k = 0; k < 3; k++) {
                mean[k] += c[i][k];
            }
            n_op++;
        }
    }
    if (n_op == 0) { /* all transparent: 3-colour mode, every index 3 */
        put16(out, 0);
        put16(out + 2, 0xFFFF);
        out[4] = out[5] = out[6] = out[7] = 0xFF;
        return;
    }
    for (k = 0; k < 3; k++) {
        mean[k] /= (float)n_op;
    }
    {
        float cov[6] = { 0 }, axis[3] = { 1, 1, 1 }, lo = 1e9f, hi = -1e9f;
        int it;
        float e0[3], e1[3];

        for (i = 0; i < 16; i++) {
            float d[3];

            if (trans[i]) continue;
            for (k = 0; k < 3; k++) d[k] = c[i][k] - mean[k];
            cov[0] += d[0] * d[0]; cov[1] += d[0] * d[1]; cov[2] += d[0] * d[2];
            cov[3] += d[1] * d[1]; cov[4] += d[1] * d[2]; cov[5] += d[2] * d[2];
        }
        for (it = 0; it < 8; it++) {
            float v[3] = { cov[0] * axis[0] + cov[1] * axis[1] + cov[2] * axis[2], cov[1] * axis[0] + cov[3] * axis[1] + cov[4] * axis[2],
                           cov[2] * axis[0] + cov[4] * axis[1] + cov[5] * axis[2] };
            float m = fabsf(v[0]) > fabsf(v[1]) ? fabsf(v[0]) : fabsf(v[1]);

            if (fabsf(v[2]) > m) m = fabsf(v[2]);
            if (m < 1e-6f) break;
            for (k = 0; k < 3; k++) axis[k] = v[k] / m;
        }
        for (i = 0; i < 16; i++) {
            float t;

            if (trans[i]) continue;
            t = (c[i][0] - mean[0]) * axis[0] + (c[i][1] - mean[1]) * axis[1] + (c[i][2] - mean[2]) * axis[2];
            if (t < lo) lo = t;
            if (t > hi) hi = t;
        }
        {
            float l2 = axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2];

            if (l2 < 1e-12f) l2 = 1;
            for (k = 0; k < 3; k++) {
                e0[k] = mean[k] + axis[k] * hi / l2;
                e1[k] = mean[k] + axis[k] * lo / l2;
                if (e0[k] < 0) e0[k] = 0;
                if (e0[k] > 255) e0[k] = 255;
                if (e1[k] < 0) e1[k] = 0;
                if (e1[k] > 255) e1[k] = 255;
            }
        }
        c0 = rgb565((int)(e0[0] + 0.5f), (int)(e0[1] + 0.5f), (int)(e0[2] + 0.5f));
        c1 = rgb565((int)(e1[0] + 0.5f), (int)(e1[1] + 0.5f), (int)(e1[2] + 0.5f));
    }
    if (any_trans) { /* 3-colour mode needs c0 <= c1 */
        if (c0 > c1) { unsigned t = c0; c0 = c1; c1 = t; }
    } else {
        if (c0 < c1) { unsigned t = c0; c0 = c1; c1 = t; }
        if (c0 == c1) { /* a flat block: force 4-colour mode */
            if (c0 > 0) c1 = c0 - 1; else c0 = 1;
        }
    }
    unpack565(c0, pal[0]);
    unpack565(c1, pal[1]);
    for (k = 0; k < 3; k++) {
        if (c0 > c1) {
            pal[2][k] = (2 * pal[0][k] + pal[1][k]) / 3;
            pal[3][k] = (pal[0][k] + 2 * pal[1][k]) / 3;
        } else {
            pal[2][k] = (pal[0][k] + pal[1][k]) / 2;
            pal[3][k] = 0;
        }
    }
    for (i = 0; i < 16; i++) {
        int best = 0, bd = 1 << 30, j;

        if (trans[i]) {
            best = 3;
        } else {
            for (j = 0; j < (c0 > c1 ? 4 : 3); j++) {
                int d = 0;

                for (k = 0; k < 3; k++) {
                    int e = (int)c[i][k] - pal[j][k];
                    d += e * e;
                }
                if (d < bd) {
                    bd = d;
                    best = j;
                }
            }
        }
        bits |= (uint32_t)best << (30 - 2 * i); /* GameCube: first texel in the top bits */
    }
    put16(out, c0);
    put16(out + 2, c1);
    out[4] = (uint8_t)(bits >> 24);
    out[5] = (uint8_t)(bits >> 16);
    out[6] = (uint8_t)(bits >> 8);
    out[7] = (uint8_t)bits;
}

static size_t level_size(int w, int h, int fmt)
{
    int bw = fmt == MV_TF_CMPR ? 8 : 4, bh = fmt == MV_TF_CMPR ? 8 : 4, bb = fmt == MV_TF_RGBA8 ? 64 : 32;

    return (size_t)((w + bw - 1) / bw) * (size_t)((h + bh - 1) / bh) * (size_t)bb;
}

static void encode_level(const uint8_t* rgba, int w, int h, int fmt, uint8_t* out)
{
    int bx, by;
    uint8_t* o = out;

    if (fmt == MV_TF_CMPR) {
        for (by = 0; by < h; by += 8) {
            for (bx = 0; bx < w; bx += 8) {
                int s;

                for (s = 0; s < 4; s++) {
                    cmpr_block(rgba, w, h, bx + (s & 1) * 4, by + (s >> 1) * 4, o);
                    o += 8;
                }
            }
        }
        return;
    }
    for (by = 0; by < h; by += 4) {
        for (bx = 0; bx < w; bx += 4) {
            int i;

            if (fmt == MV_TF_RGBA8) {
                for (i = 0; i < 16; i++) {
                    const uint8_t* p = px(rgba, w, h, bx + (i & 3), by + (i >> 2));

                    o[i * 2] = p[3];
                    o[i * 2 + 1] = p[0];
                    o[32 + i * 2] = p[1];
                    o[32 + i * 2 + 1] = p[2];
                }
                o += 64;
            } else { /* RGB5A3 */
                for (i = 0; i < 16; i++) {
                    const uint8_t* p = px(rgba, w, h, bx + (i & 3), by + (i >> 2));
                    unsigned v;

                    if (p[3] >= 0xF0) {
                        v = 0x8000 | (unsigned)((p[0] * 31 + 127) / 255) << 10 | (unsigned)((p[1] * 31 + 127) / 255) << 5 | (unsigned)((p[2] * 31 + 127) / 255);
                    } else {
                        v = (unsigned)((p[3] * 7 + 127) / 255) << 12 | (unsigned)((p[0] * 15 + 127) / 255) << 8 | (unsigned)((p[1] * 15 + 127) / 255) << 4 |
                            (unsigned)((p[2] * 15 + 127) / 255);
                    }
                    put16(o + i * 2, v);
                }
                o += 32;
            }
        }
    }
}

uint8_t* mv_gx_encode(const MvImage* im, int fmt, int levels, size_t* out_size)
{
    size_t total = 0;
    int l, w = im->w, h = im->h;
    uint8_t* out;
    uint8_t* cur;
    uint8_t* lvl = (uint8_t*)malloc((size_t)w * (size_t)h * 4);

    if (levels < 1) {
        levels = 1;
    }
    for (l = 0; l < levels; l++) {
        total += level_size(w >> l > 0 ? w >> l : 1, h >> l > 0 ? h >> l : 1, fmt);
    }
    out = (uint8_t*)calloc(1, total + 32);
    cur = out;
    memcpy(lvl, im->rgba, (size_t)w * (size_t)h * 4);
    for (l = 0; l < levels; l++) {
        encode_level(lvl, w, h, fmt, cur);
        cur += level_size(w, h, fmt);
        if (l + 1 < levels) { /* box filter to the next level */
            int nw = w > 1 ? w / 2 : 1, nh = h > 1 ? h / 2 : 1, x, y, k;
            uint8_t* nx = (uint8_t*)malloc((size_t)nw * (size_t)nh * 4);

            for (y = 0; y < nh; y++) {
                for (x = 0; x < nw; x++) {
                    for (k = 0; k < 4; k++) {
                        int s = px(lvl, w, h, x * 2, y * 2)[k] + px(lvl, w, h, x * 2 + 1, y * 2)[k] + px(lvl, w, h, x * 2, y * 2 + 1)[k] +
                                px(lvl, w, h, x * 2 + 1, y * 2 + 1)[k];

                        nx[((size_t)y * (size_t)nw + (size_t)x) * 4 + (size_t)k] = (uint8_t)((s + 2) / 4);
                    }
                }
            }
            free(lvl);
            lvl = nx;
            w = nw;
            h = nh;
        }
    }
    free(lvl);
    *out_size = total;
    return out;
}

int mv_image_alpha_kind(const MvImage* im)
{
    size_t i, n = (size_t)im->w * (size_t)im->h;
    int kind = 0;

    for (i = 0; i < n; i++) {
        uint8_t a = im->rgba[i * 4 + 3];

        if (a != 255) {
            if (a != 0) {
                return 2;
            }
            kind = 1;
        }
    }
    return kind;
}
