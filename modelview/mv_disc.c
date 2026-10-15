/*
 * Model viewer and extractor: disc and DOL access (see mv_disc.h).
 */
#include "mv_disc.h"

#include <nod.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RETAIL_DOL_SHA1 "1fad2150196a99221f9f52bf748eb25b17076825"

struct MvDisc {
    NodHandle* disc;
    NodHandle* part;
    const uint8_t* dol; /* borrowed from the partition handle */
    size_t dol_size;
    uint32_t sec_off[18], sec_addr[18], sec_size[18];
    /* an open file is kept between calls: the viewer reads many members of one archive */
    char cur_path[160];
    NodHandle* cur_file;
    uint32_t cur_len;
};

static void set_err(char* err, int size, const char* fmt, const char* a, const char* b)
{
    if (err != NULL && size > 0) {
        snprintf(err, (size_t)size, fmt, a != NULL ? a : "", b != NULL ? b : "");
    }
}

static uint32_t be32(const uint8_t* p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

void mv_disc_close(MvDisc* d)
{
    if (d == NULL) {
        return;
    }
    nod_free(d->cur_file);
    nod_free(d->part);
    nod_free(d->disc);
    free(d);
}

MvDisc* mv_disc_open(const char* path, int verify, char* err, int err_size)
{
    MvDisc* d = (MvDisc*)calloc(1, sizeof(*d));
    NodDiscHeader hdr;
    NodPartitionMeta meta;
    uint8_t sha[20];
    char hex[48];
    int i;

    if (d == NULL) {
        return NULL;
    }
    if (nod_disc_open(path, NULL, &d->disc) != NOD_RESULT_OK) {
        set_err(err, err_size, "cannot open the disc image: %s", nod_error_message(), NULL);
        goto fail;
    }
    if (nod_disc_open_partition_kind(d->disc, NOD_PARTITION_KIND_DATA, NULL, &d->part) != NOD_RESULT_OK) {
        set_err(err, err_size, "the disc has no data partition: %s", nod_error_message(), NULL);
        goto fail;
    }
    if (nod_disc_header(d->disc, &hdr) == NOD_RESULT_OK && memcmp(hdr.game_id, "GYFEA4", 6) != 0) {
        char id[8];

        memcpy(id, hdr.game_id, 6);
        id[6] = '\0';
        if (verify) {
            set_err(err, err_size, "this is disc %s, not the USA version GYFEA4", id, NULL);
            goto fail;
        }
        set_err(err, err_size, "warning: this is disc %s, not the USA version GYFEA4", id, NULL);
    }
    if (nod_partition_meta(d->part, &meta) != NOD_RESULT_OK || meta.raw_dol.data == NULL || meta.raw_dol.size < 0x100) {
        set_err(err, err_size, "the disc has no main.dol%s", "", NULL);
        goto fail;
    }
    d->dol = meta.raw_dol.data;
    d->dol_size = meta.raw_dol.size;
    mv_sha1(d->dol, d->dol_size, sha);
    for (i = 0; i < 20; i++) {
        snprintf(hex + i * 2, 3, "%02x", sha[i]);
    }
    if (strcmp(hex, RETAIL_DOL_SHA1) != 0) {
        if (verify) {
            set_err(err, err_size, "main.dol is not the retail GYFEA4 one (SHA-1 %s)", hex, NULL);
            goto fail;
        }
        set_err(err, err_size, "warning: main.dol is not the retail GYFEA4 one (SHA-1 %s)", hex, NULL);
    }
    for (i = 0; i < 18; i++) {
        d->sec_off[i] = be32(d->dol + i * 4);
        d->sec_addr[i] = be32(d->dol + 0x48 + i * 4);
        d->sec_size[i] = be32(d->dol + 0x90 + i * 4);
    }
    return d;
fail:
    mv_disc_close(d);
    return NULL;
}

static NodHandle* open_file(MvDisc* d, const char* path, uint32_t* len)
{
    enum NodNodeKind kind;
    uint32_t n = 0;
    uint32_t idx;
    NodHandle* f = NULL;

    if (d->cur_file != NULL && strcmp(d->cur_path, path) == 0) {
        *len = d->cur_len;
        return d->cur_file;
    }
    idx = nod_partition_find_file(d->part, path, &kind, &n);
    if (idx == NOD_FST_STOP || kind != NOD_NODE_KIND_FILE) {
        return NULL;
    }
    if (nod_partition_open_file(d->part, idx, &f) != NOD_RESULT_OK) {
        return NULL;
    }
    nod_free(d->cur_file);
    d->cur_file = f;
    d->cur_len = n;
    snprintf(d->cur_path, sizeof(d->cur_path), "%s", path);
    *len = n;
    return f;
}

int64_t mv_disc_file_size(MvDisc* d, const char* path)
{
    enum NodNodeKind kind;
    uint32_t n = 0;
    uint32_t idx = nod_partition_find_file(d->part, path, &kind, &n);

    return idx == NOD_FST_STOP || kind != NOD_NODE_KIND_FILE ? -1 : (int64_t)n;
}

int64_t mv_disc_read(MvDisc* d, const char* path, uint64_t off, void* dst, size_t len)
{
    uint32_t flen;
    NodHandle* f = open_file(d, path, &flen);
    size_t got = 0;

    if (f == NULL || off > flen) {
        return -1;
    }
    if (off + len > flen) {
        len = (size_t)(flen - off);
    }
    if (nod_seek(f, (int64_t)off, 0) < 0) {
        return -1;
    }
    while (got < len) {
        int64_t n = nod_read(f, (uint8_t*)dst + got, len - got);

        if (n <= 0) {
            break;
        }
        got += (size_t)n;
    }
    return (int64_t)got;
}

/* ---- DOL ---------------------------------------------------------------------------------------------------------- */

const uint8_t* mv_dol_at(const MvDisc* d, uint32_t addr, size_t len)
{
    int i;

    for (i = 0; i < 18; i++) {
        if (d->sec_size[i] != 0 && d->sec_off[i] != 0 && addr >= d->sec_addr[i] && (uint64_t)addr + len <= (uint64_t)d->sec_addr[i] + d->sec_size[i]) {
            uint64_t o = (uint64_t)d->sec_off[i] + (addr - d->sec_addr[i]);

            return o + len <= d->dol_size ? d->dol + o : NULL;
        }
    }
    return NULL;
}

uint32_t mv_dol_u32(const MvDisc* d, uint32_t addr)
{
    const uint8_t* p = mv_dol_at(d, addr, 4);

    return p != NULL ? be32(p) : 0;
}

uint16_t mv_dol_u16(const MvDisc* d, uint32_t addr)
{
    const uint8_t* p = mv_dol_at(d, addr, 2);

    return p != NULL ? (uint16_t)(p[0] << 8 | p[1]) : 0;
}

/* ---- text bank ----------------------------------------------------------------------------------------------------- */

#define TEXT_TABLE 0x800ECAA0u /* u32[4791]: where each message starts, in u16 units of the blob */
#define TEXT_BLOB 0x800F157Cu  /* u16 glyph codes */

typedef struct TextOut {
    uint16_t codes[512];
    int n;
} TextOut;

static uint32_t text_idx(const MvDisc* d, uint32_t i)
{
    return i < MV_TEXT_MESSAGES ? mv_dol_u32(d, TEXT_TABLE + 4 * i) : 0;
}

static uint16_t text_u16(const MvDisc* d, uint32_t i)
{
    return mv_dol_u16(d, TEXT_BLOB + 2 * i);
}

/* One node at blob position pos (a glyph, or a reference to a run of another message); returns the nodes it took. */
static uint32_t text_expand(const MvDisc* d, uint32_t pos, TextOut* out, int depth)
{
    uint16_t head = text_u16(d, pos);

    if (head & 0x4000) {
        uint32_t left = head & 0x3Fu;
        uint32_t sub = text_idx(d, text_u16(d, pos + 1) & 0x3FFFu) + ((head >> 6) & 0x7Fu);

        while (left != 0 && depth < 8 && out->n < 500) {
            uint32_t n = text_expand(d, sub, out, depth + 1);

            if (text_u16(d, sub + n - 1) & 0x8000) {
                break;
            }
            sub += n;
            left = left > n ? left - n : 0;
        }
        return 2;
    }
    if (out->n < 512) {
        out->codes[out->n++] = (uint16_t)(head & 0x3FFF);
    }
    return 1;
}

int mv_text_message(const MvDisc* d, int id, char* out, size_t out_size)
{
    TextOut t;
    uint32_t p;
    int base_a, base_b, i, guard = 0;
    size_t o = 0;

    if (out_size == 0) {
        return 0;
    }
    out[0] = '\0';
    if (id < 0 || id >= MV_TEXT_MESSAGES) {
        return 0;
    }
    t.n = 0;
    p = text_idx(d, (uint32_t)id);
    for (;;) {
        uint32_t n = text_expand(d, p, &t, 0);

        if ((text_u16(d, p + n - 1) & 0x8000) || ++guard > 600) {
            break;
        }
        p += n;
    }
    base_a = text_u16(d, text_idx(d, 2)) & 0x1FFF;
    base_b = text_u16(d, text_idx(d, 3)) & 0x1FFF;
    for (i = 0; i < t.n && o + 8 < out_size; i++) {
        int c = t.codes[i] & 0x1FFF;

        if (c >= base_a && c < base_a + 95) {
            out[o++] = (char)(0x20 + c - base_a);
        } else if (c >= base_b && c < base_b + 95) {
            out[o++] = (char)(0x20 + c - base_b);
        } else {
            o += (size_t)snprintf(out + o, out_size - o, "[%d]", c);
        }
    }
    out[o] = '\0';
    return 1;
}

/* ---- SHA-1 --------------------------------------------------------------------------------------------------------- */

static uint32_t rol(uint32_t v, int s)
{
    return (v << s) | (v >> (32 - s));
}

static void sha1_block(uint32_t h[5], const uint8_t* p)
{
    uint32_t w[80], a, b, c, d, e;
    int i;

    for (i = 0; i < 16; i++) {
        w[i] = be32(p + i * 4);
    }
    for (i = 16; i < 80; i++) {
        w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    }
    a = h[0];
    b = h[1];
    c = h[2];
    d = h[3];
    e = h[4];
    for (i = 0; i < 80; i++) {
        uint32_t f, k, t;

        if (i < 20) {
            f = (b & c) | (~b & d);
            k = 0x5A827999u;
        } else if (i < 40) {
            f = b ^ c ^ d;
            k = 0x6ED9EBA1u;
        } else if (i < 60) {
            f = (b & c) | (b & d) | (c & d);
            k = 0x8F1BBCDCu;
        } else {
            f = b ^ c ^ d;
            k = 0xCA62C1D6u;
        }
        t = rol(a, 5) + f + e + k + w[i];
        e = d;
        d = c;
        c = rol(b, 30);
        b = a;
        a = t;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
}

void mv_sha1(const void* data, size_t len, uint8_t out[20])
{
    uint32_t h[5] = { 0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u };
    const uint8_t* p = (const uint8_t*)data;
    uint8_t tail[128];
    size_t full = len / 64, rem = len % 64, i, tl;
    uint64_t bits = (uint64_t)len * 8;

    for (i = 0; i < full; i++) {
        sha1_block(h, p + i * 64);
    }
    memset(tail, 0, sizeof(tail));
    memcpy(tail, p + full * 64, rem);
    tail[rem] = 0x80;
    tl = rem < 56 ? 64 : 128;
    for (i = 0; i < 8; i++) {
        tail[tl - 1 - i] = (uint8_t)(bits >> (8 * i));
    }
    sha1_block(h, tail);
    if (tl == 128) {
        sha1_block(h, tail + 64);
    }
    for (i = 0; i < 5; i++) {
        out[i * 4] = (uint8_t)(h[i] >> 24);
        out[i * 4 + 1] = (uint8_t)(h[i] >> 16);
        out[i * 4 + 2] = (uint8_t)(h[i] >> 8);
        out[i * 4 + 3] = (uint8_t)h[i];
    }
}
