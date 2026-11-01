/*
 * Texture references: a mod's scene archive takes a texture slot's pixels from a disc image (port_texref.h, port/docs/vanilla-ground.md).
 * Byte work on the big-endian archive before the converter sees it, plus the disc reads of the source pieces (main thread, like the
 * props' and the stages' references).
 */
#include "port_texref.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <dolphin/dvd.h>
#include <dolphin/gx.h>

#include "port_stages.h"

#define NONE 0xFFFFFFFFu
#define MAX_DEPTH 96
#define MAX_NODES 200000
#define MAX_IMAGES 4096
#define IMAGE_DESC_SIZE 0x18

/* HSD joint flags (src/sysdolphin/baselib/jobj.h) */
#define J_PTCL (1u << 5)
#define J_INSTANCE (1u << 12)
#define J_SPLINE (1u << 14)

typedef struct Arc {
    const uint8_t* b;
    uint32_t size;
    const uint8_t* data;
    uint32_t data_size;
    uint32_t* rel; /* sorted */
    uint32_t nrel;
    uint32_t scene;
    uint32_t refs;
    uint32_t strings; /* file offset of the symbol strings */
} Arc;

static uint32_t be32(const uint8_t* p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static int cmp_u32(const void* a, const void* b)
{
    uint32_t x = *(const uint32_t*)a, y = *(const uint32_t*)b;

    return x < y ? -1 : x > y;
}

static uint32_t rd(const Arc* a, uint32_t off)
{
    return a->data_size >= 4 && off <= a->data_size - 4 ? be32(a->data + off) : 0;
}

static int is_ptr(const Arc* a, uint32_t off)
{
    return a->nrel != 0 && bsearch(&off, a->rel, a->nrel, 4, cmp_u32) != NULL;
}

static uint32_t ptr(const Arc* a, uint32_t off)
{
    uint32_t v;

    if (off == NONE || !is_ptr(a, off)) {
        return NONE;
    }
    v = rd(a, off);
    return v < a->data_size ? v : NONE;
}

/* Is any relocated word inside [lo, hi)? */
static int any_ptr_in(const Arc* a, uint32_t lo, uint32_t hi)
{
    uint32_t l = 0, h = a->nrel;

    while (l < h) {
        uint32_t m = (l + h) / 2;

        if (a->rel[m] + 4 <= lo) {
            l = m + 1;
        } else {
            h = m;
        }
    }
    return l < a->nrel && a->rel[l] < hi;
}

static void arc_close(Arc* a)
{
    free(a->rel);
    a->rel = NULL;
}

static int arc_open(Arc* a, const uint8_t* b, uint32_t size, char* why, size_t why_size)
{
    uint32_t file_size, data_size, nrel, npub, next, i;
    uint64_t tables;

    memset(a, 0, sizeof(*a));
    a->scene = a->refs = NONE;
    if (b == NULL || size < 0x20) {
        snprintf(why, why_size, "not an HSD archive (%u bytes)", (unsigned)size);
        return 0;
    }
    file_size = be32(b);
    data_size = be32(b + 4);
    nrel = be32(b + 8);
    npub = be32(b + 12);
    next = be32(b + 16);
    tables = 0x20ull + data_size + (uint64_t)nrel * 4 + (uint64_t)npub * 8 + (uint64_t)next * 8;
    if (file_size > size || file_size < 0x20 || data_size > file_size || nrel > file_size / 4 || npub > 4096 || next > 4096 ||
        tables > file_size) {
        snprintf(why, why_size, "not a big-endian HSD archive (file size 0x%X, data 0x%X)", (unsigned)file_size, (unsigned)data_size);
        return 0;
    }
    a->b = b;
    a->size = file_size;
    a->data = b + 0x20;
    a->data_size = data_size;
    a->nrel = nrel;
    a->rel = (uint32_t*)malloc((size_t)(nrel ? nrel : 1) * 4);
    if (a->rel == NULL) {
        snprintf(why, why_size, "out of memory");
        return 0;
    }
    for (i = 0; i < nrel; i++) {
        a->rel[i] = be32(b + 0x20 + data_size + 4 * i);
    }
    qsort(a->rel, nrel, 4, cmp_u32);
    a->strings = (uint32_t)tables;
    for (i = 0; i < npub; i++) {
        const uint8_t* e = b + 0x20 + data_size + nrel * 4u + i * 8u;
        uint32_t off = be32(e), name = be32(e + 4);
        uint64_t s = (uint64_t)a->strings + name;

        if (s < file_size && off < data_size) {
            const char* str = (const char*)b + s;
            size_t room = file_size - (size_t)s;

            if (room >= sizeof("scene_data") && memcmp(str, "scene_data", sizeof("scene_data")) == 0) {
                a->scene = off;
            } else if (room >= sizeof(PORT_TEXREF_SYMBOL) && memcmp(str, PORT_TEXREF_SYMBOL, sizeof(PORT_TEXREF_SYMBOL)) == 0) {
                a->refs = off;
            }
        }
    }
    return 1;
}

/* ---- images in draw-tree order ------------------------------------------------------------------------------------------------ */

typedef struct Walk {
    const Arc* a;
    uint32_t want;     /* the index looked for, NONE = count only */
    uint32_t found;    /* its HSD_ImageDesc */
    uint32_t seen[MAX_IMAGES];
    uint32_t n;
    uint32_t nodes;
    int bad;
} Walk;

static void see_image(Walk* w, uint32_t img)
{
    uint32_t i;

    for (i = 0; i < w->n; i++) {
        if (w->seen[i] == img) {
            return;
        }
    }
    if (w->n >= MAX_IMAGES) {
        w->bad = 1;
        return;
    }
    if (w->n == w->want) {
        w->found = img;
    }
    w->seen[w->n++] = img;
}

static void walk_joint(Walk* w, uint32_t j, int depth)
{
    const Arc* a = w->a;

    while (j != NONE && !w->bad) {
        uint32_t flags, dobj;
        int guard = 0;

        if (depth > MAX_DEPTH || ++w->nodes > MAX_NODES || j > a->data_size - 0x40) {
            w->bad = 1;
            return;
        }
        flags = rd(a, j + 4);
        if (!(flags & (J_PTCL | J_SPLINE))) {
            for (dobj = ptr(a, j + 0x10); dobj != NONE && guard < 4096; dobj = ptr(a, dobj + 4), guard++) {
                uint32_t mobj = ptr(a, dobj + 8);
                uint32_t t;
                int tg = 0;

                if (mobj == NONE) {
                    continue;
                }
                for (t = ptr(a, mobj + 8); t != NONE && tg < 64; t = ptr(a, t + 4), tg++) {
                    uint32_t img = ptr(a, t + 0x4C);

                    if (img != NONE) {
                        see_image(w, img);
                    }
                }
            }
        }
        if (!(flags & J_INSTANCE)) {
            walk_joint(w, ptr(a, j + 8), depth + 1);
        }
        j = ptr(a, j + 0xC);
    }
}

static int walk_images(const Arc* a, uint32_t want, Walk* w)
{
    uint32_t list, i;

    memset(w, 0, sizeof(*w));
    w->a = a;
    w->want = want;
    w->found = NONE;
    if (a->scene == NONE) {
        return 0;
    }
    list = ptr(a, a->scene);
    for (i = 0; list != NONE && i < 64 && !w->bad; i++) {
        uint32_t ms = ptr(a, list + 4 * i);

        if (ms == NONE) {
            break;
        }
        walk_joint(w, ptr(a, ms), 0);
    }
    return !w->bad;
}

static int image_fields(const Arc* a, uint32_t img, PortTexImage* out, char* why, size_t why_size)
{
    uint32_t lod_bits;
    uint64_t end;

    memset(out, 0, sizeof(*out));
    if (a->data_size < IMAGE_DESC_SIZE || img > a->data_size - IMAGE_DESC_SIZE) {
        snprintf(why, why_size, "the image description at 0x%X runs past the archive's data", (unsigned)img);
        return 0;
    }
    out->desc = img;
    out->pixels = ptr(a, img);
    out->width = be32(a->data + img + 4) >> 16;
    out->height = be32(a->data + img + 4) & 0xFFFF;
    out->format = rd(a, img + 8);
    out->mipmap = rd(a, img + 0xC);
    lod_bits = rd(a, img + 0x14);
    memcpy(&out->max_lod, &lod_bits, 4);
    if (out->pixels == NONE) {
        snprintf(why, why_size, "the image description at 0x%X has no pixel pointer", (unsigned)img);
        return 0;
    }
    if (out->width == 0 || out->height == 0 || out->width > 1024 || out->height > 1024 || out->format > 14 ||
        (out->format > 6 && out->format != 8 && out->format != 9 && out->format != 10 && out->format != 14)) {
        snprintf(why, why_size, "the image description at 0x%X declares %u x %u in format %u, which the hardware does not have", (unsigned)img,
                 (unsigned)out->width, (unsigned)out->height, (unsigned)out->format);
        return 0;
    }
    if (!(out->max_lod >= 0.0f && out->max_lod <= 10.0f)) {
        snprintf(why, why_size, "the image description at 0x%X has a maxLOD of %g", (unsigned)img, (double)out->max_lod);
        return 0;
    }
    out->bytes = GXGetTexBufferSize((u16)out->width, (u16)out->height, out->format, out->mipmap ? GX_TRUE : GX_FALSE,
                                    (u8)(out->max_lod + 1.0f));
    end = (uint64_t)out->pixels + out->bytes;
    if (end > a->data_size) {
        snprintf(why, why_size, "the pixels of the image at 0x%X (%u bytes) run past the archive's data", (unsigned)img, (unsigned)out->bytes);
        return 0;
    }
    return 1;
}

static const char* fmt_name(uint32_t f)
{
    static const char* k[] = { "I4", "I8", "IA4", "IA8", "RGB565", "RGB5A3", "RGBA8", "7", "C4", "C8", "C14X2", "11", "12", "13", "CMPR" };

    return f < 15 ? k[f] : "?";
}

int port_texref_count_images(const uint8_t* arc, uint32_t size)
{
    Arc a;
    char why[160];
    Walk* w;
    int n;

    if (!arc_open(&a, arc, size, why, sizeof(why))) {
        return -1;
    }
    w = (Walk*)malloc(sizeof(Walk));
    if (w == NULL) {
        arc_close(&a);
        return -1;
    }
    n = walk_images(&a, NONE, w) ? (int)w->n : -1;
    free(w);
    arc_close(&a);
    return n;
}

int port_texref_find_image(const uint8_t* arc, uint32_t size, uint32_t index, PortTexImage* out, char* why, size_t why_size)
{
    Arc a;
    Walk* w;
    int ok = 0;

    if (!arc_open(&a, arc, size, why, why_size)) {
        return 0;
    }
    if (a.scene == NONE) {
        snprintf(why, why_size, "the archive has no scene_data");
        arc_close(&a);
        return 0;
    }
    w = (Walk*)malloc(sizeof(Walk));
    if (w == NULL) {
        snprintf(why, why_size, "out of memory");
        arc_close(&a);
        return 0;
    }
    if (!walk_images(&a, index, w)) {
        snprintf(why, why_size, "its joint tree is damaged (too deep or a loop)");
    } else if (w->found == NONE) {
        snprintf(why, why_size, "it has %u image(s), numbered 0 to %d; there is no image %u", (unsigned)w->n, (int)w->n - 1, (unsigned)index);
    } else {
        ok = image_fields(&a, w->found, out, why, why_size);
    }
    free(w);
    arc_close(&a);
    return ok;
}

/* ---- the table ------------------------------------------------------------------------------------------------------------------ */

static int overlaps(uint32_t a0, uint32_t a1, uint32_t b0, uint32_t b1)
{
    return a0 < b1 && b0 < a1;
}

static int parse_open(const Arc* a, PortTexRef* out, int max, char* why, size_t why_size)
{
    uint32_t count, i, k, table_end;

    if (a->refs == NONE) {
        return 0;
    }
    count = rd(a, a->refs);
    if (count == 0 || count > PORT_TEXREF_MAX || (int)count > max) {
        snprintf(why, why_size, "the texture_refs table names %u reference(s); 1 to %d are allowed", (unsigned)count, PORT_TEXREF_MAX);
        return -1;
    }
    table_end = a->refs + 4 + 16 * count;
    if (table_end > a->data_size) {
        snprintf(why, why_size, "the texture_refs table (%u entries) runs past the archive's data", (unsigned)count);
        return -1;
    }
    for (i = 0; i < count; i++) {
        uint32_t e = a->refs + 4 + 16 * i;
        uint32_t img = ptr(a, e), src = ptr(a, e + 4);
        PortTexRef* r = &out[i];
        size_t n;

        memset(r, 0, sizeof(*r));
        r->index = rd(a, e + 8);
        if (img == NONE || src == NONE) {
            snprintf(why, why_size, "texture reference %u: its image or source field is not a pointer of the archive", (unsigned)i);
            return -1;
        }
        if (rd(a, e + 12) != 0) {
            snprintf(why, why_size, "texture reference %u: the reserved word is not 0", (unsigned)i);
            return -1;
        }
        for (n = 0; src + n < a->data_size && n < sizeof(r->source) && a->data[src + n] != 0; n++) {
            unsigned char ch = a->data[src + n];

            if (ch < 0x20 || ch > 0x7E) {
                snprintf(why, why_size, "texture reference %u: its source is not a text", (unsigned)i);
                return -1;
            }
            r->source[n] = (char)ch;
        }
        if (n >= sizeof(r->source) || src + n >= a->data_size) {
            snprintf(why, why_size, "texture reference %u: its source text is not ended within %u characters", (unsigned)i, (unsigned)sizeof(r->source) - 1);
            return -1;
        }
        r->source[n] = 0;
        if (!image_fields(a, img, &r->slot, why, why_size)) {
            char sub[200];

            snprintf(sub, sizeof(sub), "%s", why);
            snprintf(why, why_size, "texture reference %u (%s): %s", (unsigned)i, r->source, sub);
            return -1;
        }
        if (r->slot.format == 8 || r->slot.format == 9 || r->slot.format == 10) {
            snprintf(why, why_size, "texture reference %u (%s): the slot is in the palette format %s; palette formats are refused (their colours are "
                     "a separate object, the TObj's TLUT description, which a reference does not carry)", (unsigned)i, r->source, fmt_name(r->slot.format));
            return -1;
        }
        if (any_ptr_in(a, r->slot.pixels, r->slot.pixels + r->slot.bytes) ||
            overlaps(r->slot.pixels, r->slot.pixels + r->slot.bytes, a->refs, table_end) ||
            overlaps(r->slot.pixels, r->slot.pixels + r->slot.bytes, img, img + IMAGE_DESC_SIZE) ||
            overlaps(r->slot.pixels, r->slot.pixels + r->slot.bytes, src, src + (uint32_t)n + 1)) {
            snprintf(why, why_size, "texture reference %u (%s): the slot's pixel area (0x%X, %u bytes) holds pointers or other objects of the archive; "
                     "it must be an area of its own (zeros)", (unsigned)i, r->source, (unsigned)r->slot.pixels, (unsigned)r->slot.bytes);
            return -1;
        }
        for (k = 0; k < i; k++) {
            if (overlaps(r->slot.pixels, r->slot.pixels + r->slot.bytes, out[k].slot.pixels, out[k].slot.pixels + out[k].slot.bytes)) {
                snprintf(why, why_size, "texture references %u and %u fill the same pixels", (unsigned)k, (unsigned)i);
                return -1;
            }
        }
    }
    return (int)count;
}

/* Does the archive name the public symbol texture_refs? (a look at the symbol table only: every archive the game loads passes here) */
static int names_refs(const uint8_t* b, uint32_t size)
{
    uint32_t file_size, data_size, nrel, npub, i;
    uint64_t pub, strings;

    if (b == NULL || size < 0x20) {
        return 0;
    }
    file_size = be32(b);
    data_size = be32(b + 4);
    nrel = be32(b + 8);
    npub = be32(b + 12);
    pub = 0x20ull + data_size + (uint64_t)nrel * 4;
    strings = pub + (uint64_t)npub * 8 + (uint64_t)be32(b + 16) * 8;
    if (file_size > size || npub > 4096 || strings > file_size) {
        return 0; /* a damaged header: the archive's own checks refuse it, it names nothing here */
    }
    for (i = 0; i < npub; i++) {
        uint64_t s = strings + be32(b + pub + 8ull * i + 4);

        if (s + sizeof(PORT_TEXREF_SYMBOL) <= file_size && memcmp(b + s, PORT_TEXREF_SYMBOL, sizeof(PORT_TEXREF_SYMBOL)) == 0) {
            return 1;
        }
    }
    return 0;
}

int port_texref_parse(const uint8_t* arc, uint32_t size, PortTexRef* out, int max, char* why, size_t why_size)
{
    Arc a;
    int n;

    if (!names_refs(arc, size)) {
        return 0;
    }
    if (!arc_open(&a, arc, size, why, why_size)) {
        return -1;
    }
    n = parse_open(&a, out, max, why, why_size);
    arc_close(&a);
    return n;
}

/* ---- the sources ----------------------------------------------------------------------------------------------------------------- */

typedef struct Source {
    char text[48];
    uint8_t* bytes;
    uint32_t size;
} Source;

static Source g_src[6];
static int g_src_next;

void port_texref_cache_clear(void)
{
    int i;

    for (i = 0; i < 6; i++) {
        free(g_src[i].bytes);
        memset(&g_src[i], 0, sizeof(g_src[i]));
    }
}

static const Source* source(const char* text, char* why, size_t why_size)
{
    char path[32];
    uint32_t off = 0, size = 0;
    DVDFileInfo fi;
    Source* s;
    uint8_t* b;
    s32 r;
    int i;

    for (i = 0; i < 6; i++) {
        if (g_src[i].bytes != NULL && strcmp(g_src[i].text, text) == 0) {
            return &g_src[i];
        }
    }
    if (strncmp(text, "local:", 6) != 0 && strncmp(text, "battle:", 7) != 0) {
        snprintf(why, why_size, "the source \"%s\" is not a reference to a scenery piece (local:<stage>:<piece> or battle:<arena>:<piece>)", text);
        return NULL;
    }
    if (!port_stages_parse_ref(text, path, sizeof(path), &off, &size, why, why_size)) {
        return NULL;
    }
    if (!DVDOpen(path, &fi)) {
        snprintf(why, why_size, "cannot open %s on the disc for \"%s\"", path, text);
        return NULL;
    }
    b = (uint8_t*)malloc(size + 32u);
    r = (b != NULL && off < fi.length && size <= fi.length - off) ? DVDReadPrio(&fi, b, (s32)size, (s32)off, 2) : -1;
    DVDClose(&fi);
    if (r != (s32)size) {
        free(b);
        snprintf(why, why_size, "cannot read \"%s\" (%u bytes at 0x%X of %s)", text, (unsigned)size, (unsigned)off, path);
        return NULL;
    }
    s = &g_src[g_src_next++ % 6];
    free(s->bytes);
    snprintf(s->text, sizeof(s->text), "%s", text);
    s->bytes = b;
    s->size = size;
    return s;
}

/* Resolves reference r: the source image, checked against the slot. */
static int resolve(const PortTexRef* r, int i, const Source** src_out, PortTexImage* img, char* why, size_t why_size)
{
    char sub[220];
    const Source* s = source(r->source, sub, sizeof(sub));

    if (s == NULL) {
        snprintf(why, why_size, "texture reference %d: %s", i, sub);
        return 0;
    }
    if (!port_texref_find_image(s->bytes, s->size, r->index, img, sub, sizeof(sub))) {
        snprintf(why, why_size, "texture reference %d: %s: %s", i, r->source, sub);
        return 0;
    }
    if (img->format == 8 || img->format == 9 || img->format == 10) {
        snprintf(why, why_size, "texture reference %d: image %u of %s is in the palette format %s; palette formats are refused (their colours are a "
                 "separate object of the source's TObj)", i, (unsigned)r->index, r->source, fmt_name(img->format));
        return 0;
    }
    if (img->width != r->slot.width || img->height != r->slot.height || img->format != r->slot.format ||
        (img->mipmap != 0) != (r->slot.mipmap != 0) || (img->mipmap && img->max_lod != r->slot.max_lod)) {
        snprintf(why, why_size, "texture reference %d: the slot declares %u x %u %s%s, but image %u of %s is %u x %u %s%s", i, (unsigned)r->slot.width,
                 (unsigned)r->slot.height, fmt_name(r->slot.format), r->slot.mipmap ? " with mipmaps" : "", (unsigned)r->index, r->source,
                 (unsigned)img->width, (unsigned)img->height, fmt_name(img->format), img->mipmap ? " with mipmaps" : "");
        return 0;
    }
    if (img->bytes != r->slot.bytes) {
        snprintf(why, why_size, "texture reference %d: the slot holds %u bytes, image %u of %s %u", i, (unsigned)r->slot.bytes, (unsigned)r->index,
                 r->source, (unsigned)img->bytes);
        return 0;
    }
    *src_out = s;
    return 1;
}

int port_texref_check(const uint8_t* arc, uint32_t size, int* n_refs, char* why, size_t why_size)
{
    PortTexRef refs[PORT_TEXREF_MAX];
    int n = port_texref_parse(arc, size, refs, PORT_TEXREF_MAX, why, why_size);
    int i;

    if (n_refs != NULL) {
        *n_refs = n > 0 ? n : 0;
    }
    if (n < 0) {
        return 0;
    }
    for (i = 0; i < n; i++) {
        const Source* s;
        PortTexImage img;

        if (!resolve(&refs[i], i, &s, &img, why, why_size)) {
            return 0;
        }
    }
    return 1;
}

int port_texref_fill(uint8_t* arc, uint32_t size, const char* what, char* why, size_t why_size)
{
    PortTexRef refs[PORT_TEXREF_MAX];
    int n = port_texref_parse(arc, size, refs, PORT_TEXREF_MAX, why, why_size);
    int i;

    if (n <= 0) {
        return n;
    }
    for (i = 0; i < n; i++) {
        const Source* s;
        PortTexImage img;

        if (!resolve(&refs[i], i, &s, &img, why, why_size)) {
            return -1;
        }
        memcpy(arc + 0x20 + refs[i].slot.pixels, s->bytes + 0x20 + img.pixels, img.bytes);
        printf("[texref] %s: texture %d filled from image %u of %s (%u x %u %s%s, %u bytes)\n", what != NULL ? what : "scene archive", i,
               (unsigned)refs[i].index, refs[i].source, (unsigned)img.width, (unsigned)img.height, fmt_name(img.format),
               img.mipmap ? ", mipmapped" : "", (unsigned)img.bytes);
    }
    return n;
}
