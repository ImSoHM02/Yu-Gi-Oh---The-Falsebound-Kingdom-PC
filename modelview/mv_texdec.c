/*
 * Model viewer and extractor: GameCube texture decoding (mip level 0) and a small PNG writer.
 *
 * Formats (GXTexFmt): 0 I4, 1 I8, 2 IA4, 3 IA8, 4 RGB565, 5 RGB5A3, 6 RGBA8, 8 C4, 9 C8, 10 C14X2, 14 CMPR. Texels are stored in
 * tiles (8x8 for the 4-bit formats and CMPR, 8x4 for the 8-bit ones, 4x4 for the 16- and 32-bit ones), tiles row by row, the
 * image padded to whole tiles. Intensity formats decode with alpha = intensity as the GPU does.
 */
#include "mv_core.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint16_t be16(const uint8_t* p)
{
    return (uint16_t)(p[0] << 8 | p[1]);
}

static void put(uint8_t* px, int r, int g, int b, int a)
{
    px[0] = (uint8_t)r;
    px[1] = (uint8_t)g;
    px[2] = (uint8_t)b;
    px[3] = (uint8_t)a;
}

static void rgb565(uint16_t v, uint8_t* px)
{
    int r = (v >> 11) & 31, g = (v >> 5) & 63, b = v & 31;

    put(px, (r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2), 255);
}

static void rgb5a3(uint16_t v, uint8_t* px)
{
    if (v & 0x8000) {
        int r = (v >> 10) & 31, g = (v >> 5) & 31, b = v & 31;

        put(px, (r << 3) | (r >> 2), (g << 3) | (g >> 2), (b << 3) | (b >> 2), 255);
    } else {
        int a = (v >> 12) & 7, r = (v >> 8) & 15, g = (v >> 4) & 15, b = v & 15;

        put(px, r * 17, g * 17, b * 17, (a << 5) | (a << 2) | (a >> 1));
    }
}

static void palette_color(const uint8_t* pal, int n_pal, int pal_fmt, int idx, uint8_t* px)
{
    uint16_t v;

    if (pal == NULL || idx < 0 || idx >= n_pal) {
        put(px, 255, 0, 255, 255);
        return;
    }
    v = be16(pal + idx * 2);
    switch (pal_fmt) {
    case 0: /* IA8: alpha, intensity */
        put(px, v & 255, v & 255, v & 255, v >> 8);
        break;
    case 1:
        rgb565(v, px);
        break;
    default:
        rgb5a3(v, px);
        break;
    }
}

static size_t texel_bytes(int w, int h, int fmt)
{
    int bw, bh, bytes;

    switch (fmt) {
    case 0:
    case 8:
        bw = 8; bh = 8; bytes = 32;
        break;
    case 1:
    case 2:
    case 9:
        bw = 8; bh = 4; bytes = 32;
        break;
    case 3:
    case 4:
    case 5:
    case 10:
        bw = 4; bh = 4; bytes = 32;
        break;
    case 6:
        bw = 4; bh = 4; bytes = 64;
        break;
    case 14:
        bw = 8; bh = 8; bytes = 32;
        break;
    default:
        return 0;
    }
    return (size_t)((w + bw - 1) / bw) * (size_t)((h + bh - 1) / bh) * (size_t)bytes;
}

int mv_gx_decode(const uint8_t* data, size_t avail, int w, int h, int fmt, const uint8_t* pal, int n_pal, int pal_fmt, MvImage* out)
{
    size_t need = texel_bytes(w, h, fmt);
    const uint8_t* p = data;
    int tx, ty, x, y;
    int bw, bh;

    memset(out, 0, sizeof(*out));
    if (w <= 0 || h <= 0 || w > 4096 || h > 4096 || need == 0 || need > avail) {
        return 0;
    }
    out->rgba = (uint8_t*)calloc((size_t)w * (size_t)h, 4);
    if (out->rgba == NULL) {
        return 0;
    }
    out->w = w;
    out->h = h;
    out->format = fmt;
    switch (fmt) {
    case 0: case 8: case 14: bw = 8; bh = 8; break;
    case 1: case 2: case 9: bw = 8; bh = 4; break;
    default: bw = 4; bh = 4; break;
    }
    for (ty = 0; ty < (h + bh - 1) / bh; ty++) {
        for (tx = 0; tx < (w + bw - 1) / bw; tx++) {
            if (fmt == 14) {
                int sb;

                for (sb = 0; sb < 4; sb++) { /* four 4x4 DXT1 blocks per 8x8 tile */
                    uint16_t c0 = be16(p), c1 = be16(p + 2);
                    uint8_t col[4][4];
                    int row, col_i;

                    rgb565(c0, col[0]);
                    rgb565(c1, col[1]);
                    if (c0 > c1) {
                        for (col_i = 0; col_i < 3; col_i++) {
                            col[2][col_i] = (uint8_t)((2 * col[0][col_i] + col[1][col_i]) / 3);
                            col[3][col_i] = (uint8_t)((col[0][col_i] + 2 * col[1][col_i]) / 3);
                        }
                        col[2][3] = col[3][3] = 255;
                    } else {
                        for (col_i = 0; col_i < 3; col_i++) {
                            col[2][col_i] = (uint8_t)((col[0][col_i] + col[1][col_i]) / 2);
                        }
                        col[2][3] = 255;
                        put(col[3], 0, 0, 0, 0);
                    }
                    for (row = 0; row < 4; row++) {
                        uint8_t bits = p[4 + row];

                        for (col_i = 0; col_i < 4; col_i++) {
                            int px = tx * 8 + (sb & 1) * 4 + col_i, py = ty * 8 + (sb >> 1) * 4 + row;

                            if (px < w && py < h) {
                                memcpy(out->rgba + ((size_t)py * (size_t)w + (size_t)px) * 4, col[(bits >> (6 - 2 * col_i)) & 3], 4);
                            }
                        }
                    }
                    p += 8;
                }
                continue;
            }
            if (fmt == 6) { /* RGBA8: 16 AR pairs, then 16 GB pairs */
                for (y = 0; y < 4; y++) {
                    for (x = 0; x < 4; x++) {
                        int i = y * 4 + x, px = tx * 4 + x, py = ty * 4 + y;

                        if (px < w && py < h) {
                            put(out->rgba + ((size_t)py * (size_t)w + (size_t)px) * 4, p[i * 2 + 1], p[32 + i * 2], p[32 + i * 2 + 1], p[i * 2]);
                        }
                    }
                }
                p += 64;
                continue;
            }
            for (y = 0; y < bh; y++) {
                for (x = 0; x < bw; x++) {
                    int px = tx * bw + x, py = ty * bh + y;
                    uint8_t tmp[4];
                    int v;

                    switch (fmt) {
                    case 0: /* I4 */
                        v = p[(y * bw + x) / 2];
                        v = (x & 1) ? (v & 15) : (v >> 4);
                        v *= 17;
                        put(tmp, v, v, v, v);
                        break;
                    case 8: /* C4 */
                        v = p[(y * bw + x) / 2];
                        v = (x & 1) ? (v & 15) : (v >> 4);
                        palette_color(pal, n_pal, pal_fmt, v, tmp);
                        break;
                    case 1: /* I8 */
                        v = p[y * bw + x];
                        put(tmp, v, v, v, v);
                        break;
                    case 2: /* IA4 */
                        v = p[y * bw + x];
                        put(tmp, (v & 15) * 17, (v & 15) * 17, (v & 15) * 17, (v >> 4) * 17);
                        break;
                    case 9: /* C8 */
                        palette_color(pal, n_pal, pal_fmt, p[y * bw + x], tmp);
                        break;
                    case 3: /* IA8 */
                        put(tmp, p[(y * bw + x) * 2 + 1], p[(y * bw + x) * 2 + 1], p[(y * bw + x) * 2 + 1], p[(y * bw + x) * 2]);
                        break;
                    case 4:
                        rgb565(be16(p + (y * bw + x) * 2), tmp);
                        break;
                    case 5:
                        rgb5a3(be16(p + (y * bw + x) * 2), tmp);
                        break;
                    default: /* 10 C14X2 */
                        palette_color(pal, n_pal, pal_fmt, be16(p + (y * bw + x) * 2) & 0x3FFF, tmp);
                        break;
                    }
                    if (px < w && py < h) {
                        memcpy(out->rgba + ((size_t)py * (size_t)w + (size_t)px) * 4, tmp, 4);
                    }
                }
            }
            p += 32;
        }
    }
    return 1;
}

void mv_image_free(MvImage* im)
{
    if (im != NULL) {
        free(im->rgba);
        im->rgba = NULL;
    }
}

/* ---- PNG ------------------------------------------------------------------------------------------------------------ */

typedef struct Buf {
    uint8_t* d;
    size_t n, cap;
} Buf;

static void buf_put(Buf* b, const void* src, size_t n)
{
    if (b->n + n > b->cap) {
        b->cap = (b->n + n) * 2 + 1024;
        b->d = (uint8_t*)realloc(b->d, b->cap);
    }
    memcpy(b->d + b->n, src, n);
    b->n += n;
}

static void buf_u8(Buf* b, int v)
{
    uint8_t c = (uint8_t)v;

    buf_put(b, &c, 1);
}

static uint32_t g_crc[256];

static uint32_t crc32_update(uint32_t crc, const uint8_t* p, size_t n)
{
    size_t i;

    if (g_crc[1] == 0) {
        uint32_t k, c, j;

        for (k = 0; k < 256; k++) {
            c = k;
            for (j = 0; j < 8; j++) {
                c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            }
            g_crc[k] = c;
        }
    }
    for (i = 0; i < n; i++) {
        crc = g_crc[(crc ^ p[i]) & 255] ^ (crc >> 8);
    }
    return crc;
}

/* Bit writer for the deflate stream (LSB first). */
typedef struct Bits {
    Buf* out;
    uint32_t acc;
    int n;
} Bits;

static void bits_put(Bits* b, uint32_t v, int n)
{
    b->acc |= v << b->n;
    b->n += n;
    while (b->n >= 8) {
        buf_u8(b->out, (int)(b->acc & 255));
        b->acc >>= 8;
        b->n -= 8;
    }
}

static uint32_t rev(uint32_t v, int n)
{
    uint32_t r = 0;
    int i;

    for (i = 0; i < n; i++) {
        r = (r << 1) | ((v >> i) & 1);
    }
    return r;
}

/* Fixed Huffman code of a literal/length symbol. */
static void put_sym(Bits* b, int sym)
{
    if (sym < 144) {
        bits_put(b, rev(0x30u + (uint32_t)sym, 8), 8);
    } else if (sym < 256) {
        bits_put(b, rev(0x190u + (uint32_t)(sym - 144), 9), 9);
    } else if (sym < 280) {
        bits_put(b, rev((uint32_t)(sym - 256), 7), 7);
    } else {
        bits_put(b, rev(0xC0u + (uint32_t)(sym - 280), 8), 8);
    }
}

static const int len_base[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
static const int len_extra[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
static const int dist_base[30] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
static const int dist_extra[30] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };

/* A single fixed-Huffman deflate block with LZ77 over a 32 KiB window (hash chains of depth 16). */
static void deflate_fixed(Buf* out, const uint8_t* src, size_t n)
{
    enum { HBITS = 15, HSIZE = 1 << HBITS, WIN = 32768, MAXCH = 16 };
    int32_t* head = (int32_t*)malloc(sizeof(int32_t) * HSIZE);
    int32_t* prev = (int32_t*)malloc(sizeof(int32_t) * (n > 0 ? n : 1));
    Bits b = { out, 0, 0 };
    size_t i = 0;

    memset(head, 0xFF, sizeof(int32_t) * HSIZE);
    bits_put(&b, 1, 1); /* final */
    bits_put(&b, 1, 2); /* fixed Huffman */
    while (i < n) {
        int best_len = 0, best_dist = 0;

        if (i + 3 <= n) {
            uint32_t h = (((uint32_t)src[i] << 10) ^ ((uint32_t)src[i + 1] << 5) ^ src[i + 2]) & (HSIZE - 1);
            int32_t cand = head[h];
            int chain = 0;

            while (cand >= 0 && i - (size_t)cand <= WIN && chain++ < MAXCH) {
                int l = 0;
                size_t maxl = n - i < 258 ? n - i : 258;

                while ((size_t)l < maxl && src[(size_t)cand + (size_t)l] == src[i + (size_t)l]) {
                    l++;
                }
                if (l > best_len) {
                    best_len = l;
                    best_dist = (int)(i - (size_t)cand);
                    if (l == 258) {
                        break;
                    }
                }
                cand = prev[cand];
            }
        }
        if (best_len >= 3) {
            int lc = 28, dc = 29, k, step;

            for (k = 0; k < 29; k++) {
                if (len_base[k] > best_len) {
                    lc = k - 1;
                    break;
                }
            }
            put_sym(&b, 257 + lc);
            if (len_extra[lc] != 0) {
                bits_put(&b, (uint32_t)(best_len - len_base[lc]), len_extra[lc]);
            }
            for (k = 0; k < 30; k++) {
                if (dist_base[k] > best_dist) {
                    dc = k - 1;
                    break;
                }
            }
            bits_put(&b, rev((uint32_t)dc, 5), 5);
            if (dist_extra[dc] != 0) {
                bits_put(&b, (uint32_t)(best_dist - dist_base[dc]), dist_extra[dc]);
            }
            for (step = 0; step < best_len; step++, i++) {
                if (i + 3 <= n) {
                    uint32_t h = (((uint32_t)src[i] << 10) ^ ((uint32_t)src[i + 1] << 5) ^ src[i + 2]) & (HSIZE - 1);

                    prev[i] = head[h];
                    head[h] = (int32_t)i;
                }
            }
        } else {
            if (i + 3 <= n) {
                uint32_t h = (((uint32_t)src[i] << 10) ^ ((uint32_t)src[i + 1] << 5) ^ src[i + 2]) & (HSIZE - 1);

                prev[i] = head[h];
                head[h] = (int32_t)i;
            }
            put_sym(&b, src[i]);
            i++;
        }
    }
    put_sym(&b, 256);
    if (b.n > 0) {
        buf_u8(out, (int)(b.acc & 255));
    }
    free(head);
    free(prev);
}

static void be32put(Buf* b, uint32_t v)
{
    buf_u8(b, (int)(v >> 24));
    buf_u8(b, (int)(v >> 16));
    buf_u8(b, (int)(v >> 8));
    buf_u8(b, (int)v);
}

static void chunk(Buf* f, const char* type, const uint8_t* data, size_t n)
{
    uint32_t crc = 0xFFFFFFFFu;

    be32put(f, (uint32_t)n);
    buf_put(f, type, 4);
    crc = crc32_update(crc, (const uint8_t*)type, 4);
    if (n != 0) {
        buf_put(f, data, n);
        crc = crc32_update(crc, data, n);
    }
    be32put(f, ~crc);
}

int mv_png_write(const char* path, const uint8_t* rgba, int w, int h)
{
    Buf raw = { 0 }, z = { 0 }, f = { 0 };
    uint8_t ihdr[13];
    uint32_t a = 1, b = 0;
    size_t i;
    int y;
    FILE* fp;
    static const uint8_t sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };

    if (w <= 0 || h <= 0) {
        return 0;
    }
    raw.cap = (size_t)h * ((size_t)w * 4 + 1);
    raw.d = (uint8_t*)malloc(raw.cap);
    for (y = 0; y < h; y++) {
        raw.d[raw.n++] = 0; /* filter: none */
        memcpy(raw.d + raw.n, rgba + (size_t)y * (size_t)w * 4, (size_t)w * 4);
        raw.n += (size_t)w * 4;
    }
    buf_u8(&z, 0x78);
    buf_u8(&z, 0x01);
    deflate_fixed(&z, raw.d, raw.n);
    for (i = 0; i < raw.n; i++) {
        a = (a + raw.d[i]) % 65521u;
        b = (b + a) % 65521u;
    }
    be32put(&z, (b << 16) | a);
    buf_put(&f, sig, 8);
    ihdr[0] = (uint8_t)(w >> 24); ihdr[1] = (uint8_t)(w >> 16); ihdr[2] = (uint8_t)(w >> 8); ihdr[3] = (uint8_t)w;
    ihdr[4] = (uint8_t)(h >> 24); ihdr[5] = (uint8_t)(h >> 16); ihdr[6] = (uint8_t)(h >> 8); ihdr[7] = (uint8_t)h;
    ihdr[8] = 8; ihdr[9] = 6; ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
    chunk(&f, "IHDR", ihdr, 13);
    chunk(&f, "IDAT", z.d, z.n);
    chunk(&f, "IEND", NULL, 0);
    fp = fopen(path, "wb");
    if (fp == NULL) {
        free(raw.d);
        free(z.d);
        free(f.d);
        return 0;
    }
    fwrite(f.d, 1, f.n, fp);
    fclose(fp);
    free(raw.d);
    free(z.d);
    free(f.d);
    return 1;
}
