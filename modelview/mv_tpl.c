/*
 * Model viewer and extractor: TPL texture files (Nintendo TPL as the game's Texture/*.MRG members carry them, big-endian).
 *
 * Layout (include/game/asset_path.h, docs/game-engine.md 5.2): u32 magic 0x0020AF30, u32 count, u32 offset of the descriptor table;
 * a descriptor is two u32 offsets (image header, palette header or 0); an image header is height, width (u16), format (u32), the
 * data offset, wrap modes, filters; a palette header is the entry count (u16), the format (u32 at +4) and the data offset (+8).
 */
#include "mv_core.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct MvTpl {
    uint8_t* d;
    size_t size;
    int count;
    uint32_t table;
};

static uint32_t be32(const uint8_t* p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static uint32_t be16(const uint8_t* p)
{
    return (uint32_t)p[0] << 8 | p[1];
}

MvTpl* mv_tpl_load(MvDisc* disc, const MvEntry* e, char* err, int err_size)
{
    MvTpl* t;
    int64_t got;

    if (e->kind != MV_KIND_TPL) {
        return NULL;
    }
    t = (MvTpl*)calloc(1, sizeof(*t));
    t->d = (uint8_t*)calloc(1, (size_t)e->size + 16);
    got = mv_disc_read(disc, e->path, e->offset, t->d, e->size);
    t->size = got > 0 ? (size_t)got : 0;
    if (t->size < 12 || be32(t->d) != 0x0020AF30u) {
        if (err != NULL) {
            snprintf(err, (size_t)err_size, "not a TPL file");
        }
        goto fail;
    }
    t->count = (int)be32(t->d + 4);
    t->table = be32(t->d + 8);
    if (t->count < 1 || t->count > 4096 || (uint64_t)t->table + (uint64_t)t->count * 8 > t->size) {
        if (err != NULL) {
            snprintf(err, (size_t)err_size, "bad TPL header (%d images, table at 0x%X)", t->count, (unsigned)t->table);
        }
        goto fail;
    }
    return t;
fail:
    mv_tpl_free(t);
    return NULL;
}

void mv_tpl_free(MvTpl* t)
{
    if (t != NULL) {
        free(t->d);
        free(t);
    }
}

int mv_tpl_count(const MvTpl* t)
{
    return t != NULL ? t->count : 0;
}

int mv_tpl_image(const MvTpl* t, int i, MvImage* out)
{
    uint32_t img_off, clut_off, data_off;
    int w, h, fmt;
    const uint8_t* pal = NULL;
    int n_pal = 0, pal_fmt = 0;

    memset(out, 0, sizeof(*out));
    if (t == NULL || i < 0 || i >= t->count) {
        return 0;
    }
    img_off = be32(t->d + t->table + (uint32_t)i * 8);
    clut_off = be32(t->d + t->table + (uint32_t)i * 8 + 4);
    if ((uint64_t)img_off + 0x24 > t->size) {
        return 0;
    }
    h = (int)be16(t->d + img_off);
    w = (int)be16(t->d + img_off + 2);
    fmt = (int)be32(t->d + img_off + 4);
    data_off = be32(t->d + img_off + 8);
    if (data_off >= t->size) {
        return 0;
    }
    if (clut_off != 0 && (uint64_t)clut_off + 12 <= t->size) {
        uint32_t pd = be32(t->d + clut_off + 8);

        n_pal = (int)be16(t->d + clut_off);
        pal_fmt = (int)be32(t->d + clut_off + 4);
        if ((uint64_t)pd + (uint64_t)n_pal * 2 <= t->size) {
            pal = t->d + pd;
        } else {
            n_pal = 0;
        }
    }
    return mv_gx_decode(t->d + data_off, t->size - data_off, w, h, fmt, pal, n_pal, pal_fmt, out);
}
