/*
 * Scan-time validation of model and texture records. See port_mods_validate.h.
 */
#include "port_mods_validate.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <dolphin/gx.h>
#include <game/model.h>

#include "dat_convert.h"
#include "dat_types_gen.h"
#include "port_mods_fs.h"
#include "port_texref.h"
#include "tpl_convert.h"

#define HSD_HEADER_SIZE 0x20u
#define HSD_MAX_SIZE 0x4000000u
#define TEXTURE_MAX_DIM 1024u

static uint32_t rd32(const uint8_t* p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static void refuse(PortRecordCheck* out, const char* fmt, ...)
{
    va_list ap;

    if (out->ok || out->text[0] == '\0') {
        va_start(ap, fmt);
        vsnprintf(out->text, sizeof(out->text), fmt, ap);
        va_end(ap);
    }
    out->ok = 0;
    out->warning = 0;
}

static void warn(PortRecordCheck* out, const char* fmt, ...)
{
    va_list ap;

    if (out->warning || !out->ok) {
        return;
    }
    va_start(ap, fmt);
    vsnprintf(out->text, sizeof(out->text), fmt, ap);
    va_end(ap);
    out->warning = 1;
}

/* ---- HSD archives ----------------------------------------------------------------------------------------------------- */

typedef struct HsdJob {
    uint8_t* buf;
    size_t room;
    PortRecordCheck* out;
} HsdJob;

static void hsd_work(void* arg)
{
    HsdJob* j = (HsdJob*)arg;
    uint8_t* buf = j->buf;
    PortRecordCheck* out = j->out;
    uint32_t size = rd32(buf);
    uint32_t data_size = rd32(buf + 4), nb_reloc = rd32(buf + 8), nb_public = rd32(buf + 12), nb_extern = rd32(buf + 16);
    uint64_t tables = (uint64_t)HSD_HEADER_SIZE + data_size + (uint64_t)nb_reloc * 4 + (uint64_t)nb_public * 8 + (uint64_t)nb_extern * 8;
    DatCtx* ctx;
    uint32_t root;
    SceneData* scene;
    const DatStats* st;

    if (size < HSD_HEADER_SIZE) {
        refuse(out, "the archive's size word is 0x%X: smaller than the 0x20-byte header (the game ignores such a record)", size);
        return;
    }
    if (size > j->room) {
        refuse(out, "the archive's own size word, 0x%X, is larger than the record's room (0x%zX bytes)", size, j->room);
        return;
    }
    if (size > HSD_MAX_SIZE || tables > size) {
        refuse(out, "the header is not a big-endian HSD archive (size 0x%X, data 0x%X, %u relocations, %u public, %u extern: the tables need 0x%llX bytes)",
               size, data_size, nb_reloc, nb_public, nb_extern, (unsigned long long)tables);
        return;
    }
    ctx = dat_open(buf, size, 0);
    if (ctx == NULL) {
        refuse(out, "the archive header is rejected by the converter (data size 0x%X, file size 0x%X)", data_size, size);
        return;
    }
    root = dat_public(ctx, "scene_data");
    if (root == 0xFFFFFFFFu) {
        refuse(out, "the archive has no public symbol \"scene_data\" (a model archive of this game has one: the joint trees and animations hang from it)");
        dat_close(ctx);
        return;
    }
    scene = (SceneData*)dat_convert_root(ctx, &T_SceneData, root);
    st = dat_stats(ctx);
    out->objects = st->objects;
    out->max_depth = st->max_depth;
    if (st->too_deep != 0) {
        refuse(out, "the structs are nested deeper than %d levels (a damaged or crafted archive)", DAT_MAX_DEPTH);
    } else if (scene == NULL) {
        refuse(out, "\"scene_data\" does not convert (its offset 0x%X is outside the archive's data or the object runs past it)", root);
    } else if (scene->models == NULL || scene->models[0] == NULL || scene->models[0]->joint == NULL) {
        refuse(out, "the archive has no joint tree: scene_data.models is empty (the game builds the model from models[0].joint)");
    } else if (st->unrelocated_ptr != 0 || st->relocated_scalar != 0 || st->reached_twice_as_different_type != 0) {
        warn(out, "the converter found %u unrelocated pointer field(s), %u relocated scalar(s) and %u object(s) reached as two types: the archive may use a layout the port does not know",
             (unsigned)st->unrelocated_ptr, (unsigned)st->relocated_scalar, (unsigned)st->reached_twice_as_different_type);
    }
    dat_close(ctx);
    if (out->ok) {
        char why[400];

        if (!port_texref_check(buf, size, NULL, why, sizeof(why))) { /* texture references to disc images (port_texref.h) */
            refuse(out, "%s", why);
        }
    }
}

void port_mods_check_hsd(const uint8_t* data, size_t len, size_t room, PortRecordCheck* out)
{
    HsdJob job;
    void* mark;

    memset(out, 0, sizeof(*out));
    out->ok = 1;
    if (len < HSD_HEADER_SIZE || room < HSD_HEADER_SIZE) {
        refuse(out, "%zu bytes: too small for a model archive (0x20-byte header, the game ignores a record under that)", len);
        return;
    }
    if (len > room) {
        len = room;
    }
    job.buf = (uint8_t*)calloc(room + 16, 1); /* the record as the game's read delivers it: the file, then zeros up to the room */
    if (job.buf == NULL) {
        refuse(out, "out of memory");
        return;
    }
    memcpy(job.buf, data, len);
    job.room = room;
    job.out = out;
    mark = dat_live_mark();
    if (!port_fs_guarded_call(hsd_work, &job)) {
        dat_close_since(mark); /* the aborted conversion left its context open */
        refuse(out, "the archive converter crashed on this file (damaged pointer or offset tables)");
    }
    free(job.buf);
}

/* ---- TPL textures ---------------------------------------------------------------------------------------------------- */

typedef struct TplJob {
    uint8_t* buf;
    size_t room;
    void* arena;
    size_t arena_size;
    PortRecordCheck* out;
} TplJob;

static int tex_format_ok(uint32_t f)
{
    return f <= 6 || f == 8 || f == 9 || f == 10 || f == 14; /* I4 I8 IA4 IA8 RGB565 RGB5A3 RGBA8, C4 C8 C14X2, CMPR */
}

static void tpl_work(void* arg)
{
    TplJob* j = (TplJob*)arg;
    PortRecordCheck* out = j->out;
    TplPalette* root = port_tpl_convert(j->buf, j->room, 0, j->arena, j->arena_size);
    uint32_t i;

    if (root == NULL) {
        refuse(out, "the texture header does not convert (an image or palette header is outside the record, or the descriptor table is damaged)");
        return;
    }
    for (i = 0; i < root->count; i++) {
        const TplDescriptor* d = &root->descriptors[i];

        if (d->image != NULL) {
            const TplImage* im = d->image;
            uint32_t need;
            const uint8_t* px = (const uint8_t*)im->data;

            if (im->width == 0 || im->height == 0 || im->width > TEXTURE_MAX_DIM || im->height > TEXTURE_MAX_DIM) {
                refuse(out, "image %u is %ux%u: the width and height must be 1 to %u", i, im->width, im->height, TEXTURE_MAX_DIM);
                return;
            }
            if (!tex_format_ok(im->format)) {
                refuse(out, "image %u has the texture format %u, which the GameCube hardware does not have", i, im->format);
                return;
            }
            need = GXGetTexBufferSize(im->width, im->height, im->format, im->min_lod != im->max_lod, (u8)(im->max_lod + 1));
            if ((size_t)(px - j->buf) + need > j->room) {
                refuse(out, "image %u (%ux%u, format %u) needs %u bytes of texels at offset 0x%zX: that runs past the end of the record (room 0x%zX bytes)", i,
                       im->width, im->height, im->format, need, (size_t)(px - j->buf), j->room);
                return;
            }
        }
        if (d->clut != NULL) {
            const TplClut* c = d->clut;
            const uint8_t* px = (const uint8_t*)c->data;

            if ((size_t)(px - j->buf) + (size_t)c->entries * 2 > j->room) {
                refuse(out, "palette %u (%u entries) runs past the end of the record", i, c->entries);
                return;
            }
        }
        if (d->image == NULL) {
            warn(out, "image %u has no image header", i);
        }
    }
}

void port_mods_check_tpl(const uint8_t* data, size_t len, size_t room, PortRecordCheck* out)
{
    TplJob job;
    size_t need;
    void* arena_raw;
    void* mark;

    memset(out, 0, sizeof(*out));
    out->ok = 1;
    if (len < 4 || rd32(data) != 0x0020AF30u) {
        refuse(out, "does not start with the TPL magic 0x0020AF30 (a Nintendo texture file)");
        return;
    }
    if (len > room) {
        len = room;
    }
    job.buf = (uint8_t*)calloc(room + 16, 1);
    if (job.buf == NULL) {
        refuse(out, "out of memory");
        return;
    }
    memcpy(job.buf, data, len);
    need = port_tpl_struct_bytes(job.buf, room, 0);
    if (need == 0) {
        refuse(out, "the TPL header is not usable (no images, more than 4096 images, or a descriptor table outside the record)");
        free(job.buf);
        return;
    }
    job.arena_size = need;
    arena_raw = malloc(need + 16);
    if (arena_raw == NULL) {
        refuse(out, "out of memory");
        free(job.buf);
        return;
    }
    job.arena = (void*)(((uintptr_t)arena_raw + 15u) & ~(uintptr_t)15u);
    job.room = room;
    job.out = out;
    mark = dat_live_mark();
    if (!port_fs_guarded_call(tpl_work, &job)) {
        dat_close_since(mark);
        refuse(out, "the texture converter crashed on this file (damaged header)");
    }
    free(arena_raw);
    free(job.buf);
}
