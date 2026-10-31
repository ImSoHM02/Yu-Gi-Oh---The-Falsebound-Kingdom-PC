/*
 * Host version of the model slot loader's archive step (src/game/model.c): HSD model archives are converted to host
 * layout when they arrive.
 *
 * model_parse_archive hands the archive buffer the DVD loader filled to HSD_ArchiveParse, which relocates the file's 32-bit
 * pointer slots in place by adding the buffer's address, and then asks for the public symbol "scene_data". On the host
 * the structs are wider (8-byte pointers) and the file is big-endian, so that relocation cannot run (the stock parse
 * fails on the first word: "byte-order mismatch"). Per the user's decisions of 2026-10-07 the structs are rebuilt in
 * host layout at load from the type descriptors (port/src/dat_convert.c, descriptors generated from the DAT_*
 * annotations of include/game/model.h and the HSD headers, port/docs/dat-generator.md), typed fields are swapped once,
 * and display lists, vertex arrays, texels, palettes and keyframe streams stay big-endian inside the buffer for
 * Aurora. Nothing in the game's code changes: the decomp file is compiled as part of this unit (included below, not
 * copied; the same idea as dvd_host.c and asset_host.c) with these calls redirected:
 *
 *   - HSD_ArchiveParse               -> port_HSD_ArchiveParse: validates the header, converts the object graph that
 *                                       hangs off the public symbol "scene_data" (SceneData: models, camera, lights,
 *                                       fog) and records it. The record is keyed by the slot's HSD_Archive.
 *   - HSD_ArchiveGetPublicAddress    -> port_HSD_ArchiveGetPublicAddress: "scene_data" is the converted root.
 *   - game_free                      -> port_model_game_free: model.c frees the loader-allocated archive buffer there
 *                                       (model_release_resources); the converted structs of that buffer are released with it.
 *
 * (The registration of the game's two MObj subclasses, model_mobj0_init and model_mobj1_init, used to be redirected here to
 * replace the console's literal class sizes by sizeof(); model.c passes sizeof() itself now, so the call is not
 * redirected any more.)
 *
 * Where the converted structs live: host malloc (the DatCtx's chunks), not the game's heap. They are about a fifth of
 * the archive's size (20.0% over the 187 MONSTER.MRG archives), two to three times what the 24 MB MEM1 arena
 * could spare when ten models and a scene are loaded, and nothing in the game addresses them by offset (every pointer
 * into them is a host pointer made by the converter). The big-endian raw buffer stays where the DVD loader read it
 * (the arena); the structs refer to it for the blobs. The conversion's bookkeeping is freed right after the
 * conversion (dat_trim), so a loaded archive costs its structs and its table of vertex array extents only.
 *
 * Lifetime: a set lives as long as the raw buffer it was made from. Three events end it:
 *   (a) the game frees the buffer (model.c's release calls game_free for loader-allocated buffers): the set is marked
 *       dead there (not freed at once: model_release_resources unrefs the joint tree right after, and nothing may read freed
 *       data on the way);
 *   (b) a new archive is parsed into the same slot (same HSD_Archive record) or into memory that overlaps the old
 *       buffer (the bundled loads reuse one arena block per slot, the scenery loads cut 20 archives out of one
 *       block): the old set is dead by definition;
 *   (c) dead sets are freed at the start of the next parse; nothing is freed in between.
 * So at most one set per slot plus the dead ones of the last release are alive. A slot that is released and never
 * reloaded keeps its set until the next parse anywhere (bounded: about 80 KB for a model).
 *
 * The size check: the original parse succeeded when the header's file_size equalled the size model_parse_archive passed,
 * which was min(bytes read, *(u32*)file) (the archive's first word is its file_size). On the host that word reads
 * byte-swapped, so the clamp inside model_parse_archive may cut the size to garbage. The parse therefore uses the header's
 * (swapped) size and compares it with the size it was given only when that is not the clamped value, i.e. when
 * the size really is the number of bytes that were read.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dat_convert.h"
#include "dat_types_gen.h"
#include "port_debug.h"
#include "port_props_build.h"
#include "port_texref.h"

/* The calls that leave the game's loader redirected (declarations come from the headers model.c includes). */
#define HSD_ArchiveParse port_HSD_ArchiveParse
#define HSD_ArchiveGetPublicAddress port_HSD_ArchiveGetPublicAddress
#define game_free port_model_game_free
/* model_is_in_view (the visibility test of a model's bounding sphere) projects with math_world_to_view, its only use in this unit; the
 * redirected version widens the accepted x range on a widescreen display (port_widescreen_game.c). */
#define math_world_to_view port_cull_project
#include "src/game/model.c" /* the copy port/tools/gen_pc_sources.py writes (the new arenas' offset tables, port_arenas.c) */
#undef HSD_ArchiveParse
#undef HSD_ArchiveGetPublicAddress
#undef game_free
#undef math_world_to_view

void game_free(void* ptr);

/* ---- converted archives ----------------------------------------------------------------------------------------- */

typedef struct PortArchive {
    struct PortArchive* next;
    const HSD_Archive* key;  /* the slot's archive record */
    const uint8_t* raw;      /* the big-endian file image (the loader's buffer, not owned) */
    size_t raw_size;
    DatCtx* ctx;             /* owns the converted structs */
    void* scene_data;        /* the converted root (a SceneData) */
    uint64_t host_bytes;
    int dead;                /* the game released the buffer; freed at the next parse */
    int props;               /* a prop group's combined model (public symbol "props_group", port_props_build.h) */
} PortArchive;

static PortArchive* g_archives;
static int g_loaded;         /* archives converted so far */

static void count_shape_sets(const char* name, uint32_t count, uint32_t bytes, void* user)
{
    (void)bytes;
    if (strcmp(name, "HSD_ShapeSetDesc") == 0) {
        *(unsigned*)user += count;
    }
}

static int model_trace(void)
{
    return port_debug(PORT_DBG_TRACE_MODEL);
}

static uint32_t be32(const uint8_t* p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static void archive_free(PortArchive* a)
{
    dat_close(a->ctx);
    free(a);
}

/* Frees every set that is dead, belongs to `key` or overlaps [raw, raw + size). */
static void archives_collect(const HSD_Archive* key, const uint8_t* raw, size_t size)
{
    PortArchive** pp = &g_archives;

    while (*pp != NULL) {
        PortArchive* a = *pp;
        int overlaps = a->raw < raw + size && raw < a->raw + a->raw_size;

        if (a->dead || a->key == key || overlaps) {
            *pp = a->next;
            archive_free(a);
        } else {
            pp = &a->next;
        }
    }
}

static PortArchive* archive_of(const HSD_Archive* key)
{
    PortArchive* a;

    for (a = g_archives; a != NULL; a = a->next) {
        if (a->key == key && !a->dead) {
            return a;
        }
    }
    return NULL;
}

s32 port_HSD_ArchiveParse(HSD_Archive* archive, u8* src, size_t file_size)
{
    uint32_t raw_word;
    uint32_t size;
    uint32_t data_size, nb_reloc, nb_public, nb_extern;
    uint64_t tables;
    uint32_t root;
    DatCtx* ctx;
    void* scene;
    PortArchive* a;
    const DatStats* st;

    if (archive == NULL) {
        return -1;
    }
    memset(archive, 0, sizeof(HSD_Archive));
    archive->flags |= 1;
    archives_collect(archive, src, 0);   /* this slot's old set, and every dead one */

    if (file_size < sizeof(HSD_ArchiveHeader)) {
        printf("[model] archive of %zu bytes is too small\n", file_size);
        return -1;
    }
    memcpy(&raw_word, src, 4);
    size = be32(src);
    data_size = be32(src + 4);
    nb_reloc = be32(src + 8);
    nb_public = be32(src + 12);
    nb_extern = be32(src + 16);
    tables = (uint64_t)sizeof(HSD_ArchiveHeader) + data_size + (uint64_t)nb_reloc * 4 + (uint64_t)nb_public * 8 +
             (uint64_t)nb_extern * 8;
    if (size < sizeof(HSD_ArchiveHeader) || size > 0x4000000u || tables > size) {
        printf("[model] archive header is not a big-endian HSD archive (file_size 0x%X, data 0x%X, tables up to 0x%llX)\n",
               (unsigned)size, (unsigned)data_size, (unsigned long long)tables);
        return -1;
    }
    /* file_size is the bytes read, unless model_parse_archive clamped it to the (byte-swapped, so meaningless) first word */
    if (file_size != raw_word && size > file_size) {
        printf("[model] archive says %u bytes but only %zu were read\n", (unsigned)size, file_size);
        return -1;
    }
    archives_collect(archive, src, size);   /* whatever lived in this memory is gone */
    {
        /* a mod's texture references take the disc's pixels before the conversion (port_texref.h); the mod's scan checked them */
        char what[48], why[300];

        snprintf(what, sizeof(what), "scene archive of %u bytes", (unsigned)size);
        if (port_texref_fill((uint8_t*)src, size, what, why, sizeof(why)) < 0) {
            printf("[texref] %s: %s (the slots keep the archive's own pixels)\n", what, why);
        }
    }

    ctx = dat_open(src, size, 0);
    if (ctx == NULL) {
        printf("[model] archive header rejected by the converter (file_size 0x%X)\n", (unsigned)size);
        return -1;
    }
    root = dat_public(ctx, "scene_data");
    scene = root != 0xFFFFFFFFu ? dat_convert_root(ctx, &T_SceneData, root) : NULL;
    if (scene == NULL) {
        printf("[model] archive has no usable scene_data\n");
        dat_close(ctx);
        return -1;
    }
    st = dat_stats(ctx);
    if (st->unrelocated_ptr != 0 || st->relocated_scalar != 0 || st->reached_twice_as_different_type != 0) {
        /* The descriptors disagree with the data (the survey of all 601 archives on the disc finds none): say so. */
        printf("[model] conversion inconsistencies: %u unrelocated pointer fields, %u relocated scalars, %u objects reached as two types\n",
               (unsigned)st->unrelocated_ptr, (unsigned)st->relocated_scalar, (unsigned)st->reached_twice_as_different_type);
    }
    a = (PortArchive*)calloc(1, sizeof(PortArchive));
    if (a == NULL) {
        dat_close(ctx);
        return -1;
    }
    a->key = archive;
    a->raw = src;
    a->raw_size = size;
    a->ctx = ctx;
    a->scene_data = scene;
    a->host_bytes = st->host_bytes;
    a->props = dat_public(ctx, PORT_PROPS_MARKER) != 0xFFFFFFFFu;
    a->next = g_archives;
    g_archives = a;
    g_loaded++;
    if (model_trace()) {
        printf("[model] converted %p: %u bytes, %u structs, %llu host bytes, %u of %u relocations explained\n", (void*)src,
               (unsigned)size, (unsigned)st->objects, (unsigned long long)st->host_bytes, (unsigned)st->reloc_explained,
               (unsigned)st->reloc_total);
        {
            unsigned shapes = 0;

            dat_type_tally(ctx, count_shape_sets, &shapes); /* a shape animation is drawn by pobj.c's immediate-mode path */
            if (shapes != 0) {
                printf("[model]   %u shape sets (CPU-blended vertex arrays: pobj.c get_shape_*_xyz)\n", shapes);
            }
        }
    }
    dat_trim(ctx);

    /* the header as the stock parse leaves it (host order); the tables stay in the file image, the converter has read them */
    archive->header.file_size = size;
    archive->header.data_size = data_size;
    archive->header.nb_reloc = nb_reloc;
    archive->header.nb_public = nb_public;
    archive->header.nb_extern = nb_extern;
    memcpy(archive->header.version, src + 0x14, 4);
    archive->data = src + sizeof(HSD_ArchiveHeader);
    archive->top_ptr = src;
    return 0;
}

/* Is this converted scene_data a prop group's combined model? (the generated model_attach_anim steps between its model sets with `next`) */
int port_model_scene_is_props(const void* scene_data)
{
    const PortArchive* a;

    for (a = g_archives; a != NULL; a = a->next) {
        if (a->scene_data == scene_data) {
            return a->props;
        }
    }
    return 0;
}

void* port_HSD_ArchiveGetPublicAddress(HSD_Archive* archive, const char* symbols)
{
    PortArchive* a = archive_of(archive);

    if (a != NULL && strcmp(symbols, "scene_data") == 0) {
        return a->scene_data;
    }
    if (a != NULL) {
        printf("[model] public symbol \"%s\" is not described (only scene_data is)\n", symbols);
    }
    return NULL;
}

void port_model_game_free(void* ptr)
{
    PortArchive* a;

    for (a = g_archives; a != NULL; a = a->next) {
        if ((const void*)a->raw == ptr) {
            a->dead = 1;
        }
    }
    game_free(ptr);
}

/* ---- for the self test and the status line ---------------------------------------------------------------------- */

/* Archives converted so far, sets alive (including dead ones not yet freed) and the host bytes they hold. */
void port_model_archive_stats(int* converted, int* alive, int* dead, uint64_t* host_bytes)
{
    const PortArchive* a;
    int n = 0;
    int d = 0;
    uint64_t bytes = 0;

    for (a = g_archives; a != NULL; a = a->next) {
        n++;
        d += a->dead;
        bytes += a->host_bytes;
    }
    if (converted != NULL) {
        *converted = g_loaded;
    }
    if (alive != NULL) {
        *alive = n - d;
    }
    if (dead != NULL) {
        *dead = d;
    }
    if (host_bytes != NULL) {
        *host_bytes = bytes;
    }
}
