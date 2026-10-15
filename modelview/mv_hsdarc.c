/*
 * HSD archive reader and writer on raw bytes. See mv_hsdarc.h and port/docs/model-import.md.
 *
 * The format (src/sysdolphin/baselib/archive.c HSD_ArchiveParse): a 0x20-byte header (file size, data size, relocation count,
 * public count, extern count, version, two pad words), the data section, the relocation table (data offsets of the words that
 * hold data offsets; the loader adds the data's address to each), the public table and the extern table (8 bytes each: data
 * offset, string offset) and the string table. Everything is big-endian.
 */
#include "mv_hsdarc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t rd32(const uint8_t* p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static void wr32(uint8_t* p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static void set_err(char* err, int n, const char* msg)
{
    if (err != NULL && n > 0) {
        snprintf(err, (size_t)n, "%s", msg);
    }
}

static int cmp_u32(const void* a, const void* b)
{
    uint32_t x = *(const uint32_t*)a, y = *(const uint32_t*)b;

    return x < y ? -1 : (x > y ? 1 : 0);
}

static uint32_t align_of(uint32_t off)
{
    uint32_t a = 1;

    if (off == 0) {
        return 32;
    }
    while (a < 32 && (off & a) == 0) {
        a <<= 1;
    }
    return a;
}

static void add_ptr(HaBlock* b, uint32_t at, int tblk, uint32_t toff)
{
    if (b->n_ptr == b->cap_ptr) {
        b->cap_ptr = b->cap_ptr * 2 + 4;
        b->ptr = (HaPtr*)realloc(b->ptr, (size_t)b->cap_ptr * sizeof(HaPtr));
    }
    b->ptr[b->n_ptr].at = at;
    b->ptr[b->n_ptr].tblk = tblk;
    b->ptr[b->n_ptr].toff = toff;
    b->n_ptr++;
}

static int grow_blocks(HaArc* a)
{
    if (a->nb == a->cap) {
        a->cap = a->cap * 2 + 64;
        a->b = (HaBlock*)realloc(a->b, (size_t)a->cap * sizeof(HaBlock));
    }
    memset(&a->b[a->nb], 0, sizeof(HaBlock));
    return a->nb++;
}

int ha_block_of(const HaArc* a, uint32_t off, uint32_t* inner)
{
    int lo = 0, hi = a->nb - 1, best = -1;

    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        const HaBlock* b = &a->b[mid];

        if (b->orig_off == UINT32_MAX || b->orig_off > off) {
            hi = mid - 1;
        } else {
            best = mid;
            lo = mid + 1;
        }
    }
    if (best < 0) {
        return -1;
    }
    /* zero-size blocks share a start with the next one: prefer the block that has the byte */
    while (best + 1 < a->nb && a->b[best + 1].orig_off == off && a->b[best].size == 0 && a->b[best].orig_off == off) {
        best++;
    }
    if (off - a->b[best].orig_off > a->b[best].size) {
        return -1;
    }
    if (inner != NULL) {
        *inner = off - a->b[best].orig_off;
    }
    return best;
}

/* the block that starts exactly at `off` (a pointer target): the first one with that start, even if it is empty */
static int block_starting_at(const HaArc* a, uint32_t off)
{
    int lo = 0, hi = a->nb - 1, best = -1;

    while (lo <= hi) {
        int mid = (lo + hi) / 2;

        if (a->b[mid].orig_off >= off) {
            if (a->b[mid].orig_off == off) {
                best = mid;
            }
            hi = mid - 1;
        } else {
            lo = mid + 1;
        }
    }
    return best;
}

HaArc* ha_parse(const uint8_t* f, size_t size, char* err, int err_size)
{
    HaArc* a;
    uint32_t fsize, dsize, nrel, npub, next, i;
    uint64_t tables;
    const uint8_t* data;
    const uint8_t *rel, *pub, *ext, *str;
    uint32_t str_size;
    uint32_t* starts;
    uint32_t n_starts = 0;
    char msg[200];

    if (size < 0x20) {
        set_err(err, err_size, "too short for an HSD archive");
        return NULL;
    }
    fsize = rd32(f);
    dsize = rd32(f + 4);
    nrel = rd32(f + 8);
    npub = rd32(f + 12);
    next = rd32(f + 16);
    tables = 0x20ull + dsize + (uint64_t)nrel * 4 + (uint64_t)npub * 8 + (uint64_t)next * 8;
    if (fsize > size || tables > fsize || (dsize & 3) != 0) {
        snprintf(msg, sizeof(msg), "not an HSD archive (header: file %u, data %u, %u relocations; %zu bytes given)", (unsigned)fsize, (unsigned)dsize,
                 (unsigned)nrel, size);
        set_err(err, err_size, msg);
        return NULL;
    }
    data = f + 0x20;
    rel = data + dsize;
    pub = rel + (size_t)nrel * 4;
    ext = pub + (size_t)npub * 8;
    str = ext + (size_t)next * 8;
    str_size = (uint32_t)(f + fsize - str);

    starts = (uint32_t*)malloc(((size_t)nrel + npub + 2) * sizeof(uint32_t));
    starts[n_starts++] = 0;
    for (i = 0; i < nrel; i++) {
        uint32_t at = rd32(rel + (size_t)i * 4), t;

        if ((at & 3) != 0 || (uint64_t)at + 4 > dsize) {
            snprintf(msg, sizeof(msg), "relocation %u points outside the data (0x%X)", (unsigned)i, (unsigned)at);
            set_err(err, err_size, msg);
            free(starts);
            return NULL;
        }
        t = rd32(data + at);
        if (t > dsize) {
            snprintf(msg, sizeof(msg), "pointer at 0x%X refers past the data (0x%X)", (unsigned)at, (unsigned)t);
            set_err(err, err_size, msg);
            free(starts);
            return NULL;
        }
        starts[n_starts++] = t;
    }
    for (i = 0; i < npub; i++) {
        uint32_t o = rd32(pub + (size_t)i * 8);

        if (o > dsize) {
            set_err(err, err_size, "public symbol outside the data");
            free(starts);
            return NULL;
        }
        starts[n_starts++] = o;
    }
    qsort(starts, n_starts, sizeof(uint32_t), cmp_u32);

    a = (HaArc*)calloc(1, sizeof(HaArc));
    memcpy(a->version, f + 0x14, 4);
    a->pad[0] = rd32(f + 0x18);
    a->pad[1] = rd32(f + 0x1C);
    a->orig_file_size = fsize;
    for (i = 0; i < n_starts; i++) {
        uint32_t s = starts[i], e;
        int k;

        if (i > 0 && s == starts[i - 1]) {
            continue;
        }
        e = dsize;
        {
            uint32_t j;

            for (j = i + 1; j < n_starts; j++) {
                if (starts[j] != s) {
                    e = starts[j];
                    break;
                }
            }
        }
        k = grow_blocks(a);
        a->b[k].orig_off = s;
        a->b[k].size = e - s;
        a->b[k].align = align_of(s);
        a->b[k].data = (uint8_t*)malloc(e - s + 1);
        memcpy(a->b[k].data, data + s, e - s);
    }
    free(starts);
    for (i = 0; i < nrel; i++) {
        uint32_t at = rd32(rel + (size_t)i * 4), inner;
        int sb = ha_block_of(a, at, &inner), tb = block_starting_at(a, rd32(data + at));

        if (sb < 0 || tb < 0 || inner + 4 > a->b[sb].size) {
            set_err(err, err_size, "a pointer word straddles two blocks");
            ha_free(a);
            return NULL;
        }
        add_ptr(&a->b[sb], inner, tb, 0);
    }
    a->pub = (HaSym*)calloc((size_t)npub + 1, sizeof(HaSym));
    a->ext = (HaSym*)calloc((size_t)next + 1, sizeof(HaSym));
    for (i = 0; i < npub + next; i++) {
        const uint8_t* e = i < npub ? pub + (size_t)i * 8 : ext + (size_t)(i - npub) * 8;
        HaSym* s = i < npub ? &a->pub[a->n_pub++] : &a->ext[a->n_ext++];
        uint32_t o = rd32(e), so = rd32(e + 4), inner = 0;

        if (so >= str_size) {
            set_err(err, err_size, "symbol name outside the string table");
            ha_free(a);
            return NULL;
        }
        snprintf(s->name, sizeof(s->name), "%.*s", (int)(str_size - so), (const char*)str + so);
        s->blk = i < npub ? block_starting_at(a, o) : ha_block_of(a, o, &inner);
        s->off = inner;
        if (s->blk < 0) {
            set_err(err, err_size, "symbol address not found");
            ha_free(a);
            return NULL;
        }
    }
    return a;
}

void ha_free(HaArc* a)
{
    int i;

    if (a == NULL) {
        return;
    }
    for (i = 0; i < a->nb; i++) {
        free(a->b[i].data);
        free(a->b[i].ptr);
    }
    free(a->b);
    free(a->pub);
    free(a->ext);
    free(a);
}

int ha_ptr_index(const HaArc* a, int blk, uint32_t at)
{
    const HaBlock* b = &a->b[blk];
    int i;

    for (i = 0; i < b->n_ptr; i++) {
        if (b->ptr[i].at == at) {
            return i;
        }
    }
    return -1;
}

int ha_get_ptr(const HaArc* a, int blk, uint32_t at, int* tblk, uint32_t* toff)
{
    int i;

    if (blk < 0) {
        return 0;
    }
    i = ha_ptr_index(a, blk, at);
    if (i < 0) {
        return 0;
    }
    if (tblk != NULL) {
        *tblk = a->b[blk].ptr[i].tblk;
    }
    if (toff != NULL) {
        *toff = a->b[blk].ptr[i].toff;
    }
    return 1;
}

void ha_set_ptr(HaArc* a, int blk, uint32_t at, int tblk, uint32_t toff)
{
    HaBlock* b = &a->b[blk];
    int i = ha_ptr_index(a, blk, at);

    if (tblk < 0) {
        if (i >= 0) {
            b->ptr[i] = b->ptr[--b->n_ptr];
        }
        if (at + 4 <= b->size) {
            wr32(b->data + at, 0);
        }
        return;
    }
    if (i >= 0) {
        b->ptr[i].tblk = tblk;
        b->ptr[i].toff = toff;
    } else {
        add_ptr(b, at, tblk, toff);
    }
}

int ha_new_block(HaArc* a, const void* data, uint32_t size, uint32_t align)
{
    int k = grow_blocks(a);
    HaBlock* b = &a->b[k];

    b->orig_off = UINT32_MAX;
    b->size = size;
    b->align = align == 0 ? 4 : align;
    b->data = (uint8_t*)calloc(1, (size_t)size + 1);
    if (data != NULL) {
        memcpy(b->data, data, size);
    }
    return k;
}

int ha_clone_block(HaArc* a, int blk)
{
    int k = ha_new_block(a, NULL, a->b[blk].size, a->b[blk].align < 4 ? 4 : a->b[blk].align);
    HaBlock* src = &a->b[blk];
    HaBlock* b = &a->b[k];

    memcpy(b->data, src->data, src->size);
    if (src->n_ptr > 0) {
        b->ptr = (HaPtr*)malloc((size_t)src->n_ptr * sizeof(HaPtr));
        memcpy(b->ptr, src->ptr, (size_t)src->n_ptr * sizeof(HaPtr));
        b->n_ptr = b->cap_ptr = src->n_ptr;
    }
    return k;
}

uint32_t ha_u32(const HaArc* a, int blk, uint32_t at)
{
    return at + 4 <= a->b[blk].size ? rd32(a->b[blk].data + at) : 0;
}

uint16_t ha_u16(const HaArc* a, int blk, uint32_t at)
{
    const uint8_t* p = a->b[blk].data + at;

    return at + 2 <= a->b[blk].size ? (uint16_t)(p[0] << 8 | p[1]) : 0;
}

float ha_f32(const HaArc* a, int blk, uint32_t at)
{
    uint32_t v = ha_u32(a, blk, at);
    float f;

    memcpy(&f, &v, 4);
    return f;
}

void ha_put_u32(HaArc* a, int blk, uint32_t at, uint32_t v)
{
    if (at + 4 <= a->b[blk].size) {
        wr32(a->b[blk].data + at, v);
    }
}

void ha_put_u16(HaArc* a, int blk, uint32_t at, uint16_t v)
{
    if (at + 2 <= a->b[blk].size) {
        a->b[blk].data[at] = (uint8_t)(v >> 8);
        a->b[blk].data[at + 1] = (uint8_t)v;
    }
}

void ha_put_f32(HaArc* a, int blk, uint32_t at, float v)
{
    uint32_t u;

    memcpy(&u, &v, 4);
    ha_put_u32(a, blk, at, u);
}

void ha_reach(const HaArc* a, uint8_t* reach)
{
    int* stack = (int*)malloc((size_t)(a->nb + 1) * sizeof(int));
    int sp = 0, i;

    memset(reach, 0, (size_t)a->nb);
    for (i = 0; i < a->n_pub; i++) {
        if (!reach[a->pub[i].blk]) {
            reach[a->pub[i].blk] = 1;
            stack[sp++] = a->pub[i].blk;
        }
    }
    for (i = 0; i < a->n_ext; i++) {
        if (!reach[a->ext[i].blk]) {
            reach[a->ext[i].blk] = 1;
            stack[sp++] = a->ext[i].blk;
        }
    }
    while (sp > 0) {
        const HaBlock* b = &a->b[stack[--sp]];

        if (b->dead) {
            continue;
        }
        for (i = 0; i < b->n_ptr; i++) {
            int t = b->ptr[i].tblk;

            if (!reach[t]) {
                reach[t] = 1;
                stack[sp++] = t;
            }
        }
    }
    free(stack);
}

void ha_glue_range(HaArc* a, uint32_t off, uint32_t len)
{
    uint32_t inner;
    int k = ha_block_of(a, off, &inner);

    if (k < 0 || len == 0) {
        return;
    }
    while (k + 1 < a->nb && a->b[k + 1].orig_off != UINT32_MAX && a->b[k + 1].orig_off < off + len) {
        a->b[k].glue_next = 1;
        k++;
    }
}

/* first block of the glued chain holding k */
static int chain_head(const HaArc* a, int k)
{
    while (k > 0 && a->b[k - 1].glue_next) {
        k--;
    }
    return k;
}

int ha_drop_unreached(HaArc* a, const uint8_t* before, int nb_before)
{
    uint8_t* now = (uint8_t*)malloc((size_t)a->nb + 1);
    int i, n = 0;

    ha_reach(a, now);
    for (i = 0; i < a->nb; i++) { /* a glued chain lives when any part of it does */
        if (now[i]) {
            int h = chain_head(a, i), j;

            for (j = h; j < a->nb; j++) {
                now[j] = 1;
                if (!a->b[j].glue_next) {
                    break;
                }
            }
        }
    }
    for (i = 0; i < a->nb; i++) {
        int was = i < nb_before ? before[i] : 1; /* blocks added by the editor count as reached before */

        if (was && !now[i] && !a->b[i].dead) {
            a->b[i].dead = 1;
            n++;
        }
    }
    free(now);
    return n;
}

typedef struct RelEnt {
    uint32_t at;
} RelEnt;

uint8_t* ha_write(HaArc* a, int layout, size_t* out_size)
{
    int* order = (int*)malloc((size_t)(a->nb + 1) * sizeof(int));
    int n = 0, i, k;
    uint32_t off = 0, dsize, nrel = 0, str_size = 0, fsize, p;
    uint32_t* rel;
    uint8_t* img;

    if (layout == HA_LAYOUT_REVERSED) { /* chains in reverse order, each glued chain in its own order */
        for (i = a->nb - 1; i >= 0;) {
            int h = chain_head(a, i), j;

            for (j = h; j <= i; j++) {
                if (!a->b[j].dead) {
                    order[n++] = j;
                }
            }
            i = h - 1;
        }
    } else {
        for (i = 0; i < a->nb; i++) { /* read blocks are in offset order; new ones come after */
            if (!a->b[i].dead) {
                order[n++] = i;
            }
        }
    }
    for (k = 0; k < n; k++) {
        HaBlock* b = &a->b[order[k]];
        uint32_t al = b->align == 0 ? 4 : b->align;

        off = (off + al - 1) & ~(al - 1);
        b->new_off = off;
        off += b->size;
        nrel += (uint32_t)b->n_ptr;
    }
    dsize = (off + 3) & ~3u;
    for (i = 0; i < a->n_pub; i++) {
        str_size += (uint32_t)strlen(a->pub[i].name) + 1;
    }
    for (i = 0; i < a->n_ext; i++) {
        str_size += (uint32_t)strlen(a->ext[i].name) + 1;
    }
    fsize = 0x20 + dsize + nrel * 4 + (uint32_t)(a->n_pub + a->n_ext) * 8 + str_size;
    img = (uint8_t*)calloc(1, fsize + 32);
    rel = (uint32_t*)malloc(((size_t)nrel + 1) * sizeof(uint32_t));
    nrel = 0;
    for (k = 0; k < n; k++) {
        HaBlock* b = &a->b[order[k]];

        memcpy(img + 0x20 + b->new_off, b->data, b->size);
        for (i = 0; i < b->n_ptr; i++) {
            const HaBlock* t = &a->b[b->ptr[i].tblk];

            if (t->dead) {
                fprintf(stderr, "ha_write: pointer to a dropped block\n");
            }
            wr32(img + 0x20 + b->new_off + b->ptr[i].at, t->new_off + b->ptr[i].toff);
            rel[nrel++] = b->new_off + b->ptr[i].at;
        }
    }
    qsort(rel, nrel, sizeof(uint32_t), cmp_u32);
    p = 0x20 + dsize;
    for (i = 0; i < (int)nrel; i++, p += 4) {
        wr32(img + p, rel[i]);
    }
    {
        uint32_t so = 0, sp = p + (uint32_t)(a->n_pub + a->n_ext) * 8;

        for (i = 0; i < a->n_pub + a->n_ext; i++) {
            const HaSym* s = i < a->n_pub ? &a->pub[i] : &a->ext[i - a->n_pub];
            uint32_t addr = a->b[s->blk].new_off + s->off;

            wr32(img + p, addr);
            wr32(img + p + 4, so);
            p += 8;
            memcpy(img + sp + so, s->name, strlen(s->name) + 1);
            so += (uint32_t)strlen(s->name) + 1;
        }
    }
    wr32(img, fsize);
    wr32(img + 4, dsize);
    wr32(img + 8, nrel);
    wr32(img + 12, (uint32_t)a->n_pub);
    wr32(img + 16, (uint32_t)a->n_ext);
    memcpy(img + 0x14, a->version, 4);
    wr32(img + 0x18, a->pad[0]);
    wr32(img + 0x1C, a->pad[1]);
    free(rel);
    free(order);
    *out_size = fsize;
    return img;
}

int ha_check_written(const HaArc* a, const uint8_t* img, size_t size, char* err, int err_size)
{
    uint32_t dsize, nrel, i, total = 0;
    uint8_t* is_rel;
    char msg[200];
    int k;

    if (size < 0x20 || rd32(img) != size) {
        set_err(err, err_size, "header size word differs from the image size");
        return 0;
    }
    dsize = rd32(img + 4);
    nrel = rd32(img + 8);
    is_rel = (uint8_t*)calloc(1, (size_t)dsize / 4 + 1);
    for (i = 0; i < nrel; i++) {
        uint32_t at = rd32(img + 0x20 + dsize + i * 4);

        if (at >= dsize || (at & 3)) {
            set_err(err, err_size, "relocation outside the data");
            free(is_rel);
            return 0;
        }
        is_rel[at / 4] = 1;
    }
    for (k = 0; k < a->nb; k++) {
        const HaBlock* b = &a->b[k];
        uint32_t j;

        if (b->dead) {
            continue;
        }
        if (b->new_off + b->size > dsize) {
            set_err(err, err_size, "block outside the data");
            free(is_rel);
            return 0;
        }
        for (j = 0; j < b->size; j++) {
            int in_ptr = 0, q;

            for (q = 0; q < b->n_ptr; q++) {
                if (j >= b->ptr[q].at && j < b->ptr[q].at + 4) {
                    in_ptr = 1;
                    break;
                }
            }
            if (!in_ptr && img[0x20 + b->new_off + j] != b->data[j]) {
                snprintf(msg, sizeof(msg), "block %d byte 0x%X differs", k, (unsigned)j);
                set_err(err, err_size, msg);
                free(is_rel);
                return 0;
            }
        }
        for (j = 0; j < (uint32_t)b->n_ptr; j++) {
            uint32_t at = b->new_off + b->ptr[j].at;

            if (!is_rel[at / 4] || rd32(img + 0x20 + at) != a->b[b->ptr[j].tblk].new_off + b->ptr[j].toff) {
                snprintf(msg, sizeof(msg), "block %d pointer at +0x%X not relocated to its target", k, (unsigned)b->ptr[j].at);
                set_err(err, err_size, msg);
                free(is_rel);
                return 0;
            }
            total++;
        }
    }
    free(is_rel);
    if (total != nrel) {
        snprintf(msg, sizeof(msg), "%u relocations in the image, %u pointers in the graph", (unsigned)nrel, (unsigned)total);
        set_err(err, err_size, msg);
        return 0;
    }
    return 1;
}
