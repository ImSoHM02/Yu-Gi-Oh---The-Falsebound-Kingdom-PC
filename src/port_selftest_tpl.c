/*
 * Self test of the TPL conversion (--selftest, called from port_selftest.c): the converter on synthetic files in
 * both pointer forms (offsets, and absolute GameCube addresses as in the DOL's font table), and the hooks of
 * asset_host.c through the game's own entry points (asset_load, asset_load_picture_archive, asset_get_image, asset_release), with the
 * results compared against the bytes of the files on the disc.
 */
#include "port_loop.h"

#include <stdio.h>
#include <string.h>

#include <game/asset_path.h>
#include <game/dvd_file.h>
#include <game/sys_init.h>

#include "tpl_convert.h"

static int failures;

static void check(int ok, const char* what)
{
    printf("[selftest] %s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) {
        failures++;
    }
}

static void put16(uint8_t* p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static void put32(uint8_t* p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static uint32_t get32(const uint8_t* p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static uint32_t get16(const uint8_t* p)
{
    return (uint32_t)p[0] << 8 | p[1];
}

/*
 * A two-image TPL of 0x400 bytes (image 0 direct colour, image 1 colour-indexed with a palette), pointers stored as
 * base + offset (base 0 = a file, an address = the font table of the DOL).
 */
static void build_tpl(uint8_t* raw, uint32_t base)
{
    int i;

    memset(raw, 0, 0x400);
    for (i = 0x100; i < 0x400; i++) {
        raw[i] = (uint8_t)(i * 7 + 3);
    }
    put32(raw + 0x00, TPL_MAGIC);
    put32(raw + 0x04, 2);
    put32(raw + 0x08, base + 0x0C);
    put32(raw + 0x0C, base + 0x1C); /* descriptor 0: image only */
    put32(raw + 0x10, 0);
    put32(raw + 0x14, base + 0x40); /* descriptor 1: image and palette */
    put32(raw + 0x18, base + 0x64);
    put16(raw + 0x1C, 32);          /* image 0: 48 x 32, format 5 */
    put16(raw + 0x1E, 48);
    put32(raw + 0x20, 5);
    put32(raw + 0x24, base + 0x100);
    put32(raw + 0x28, 1);
    put32(raw + 0x2C, 2);
    put32(raw + 0x30, 3);
    put32(raw + 0x34, 1);
    put32(raw + 0x38, 0x3F000000u); /* lod bias 0.5 */
    put16(raw + 0x40, 8);           /* image 1: 16 x 8, format 9 (C8) */
    put16(raw + 0x42, 16);
    put32(raw + 0x44, 9);
    put32(raw + 0x48, base + 0x200);
    raw[0x61] = 3;                  /* min_lod, max_lod of image 1: a mipmapped texture */
    raw[0x62] = 4;
    put16(raw + 0x64, 256);         /* palette: 256 entries, format 2 */
    put32(raw + 0x68, 2);
    put32(raw + 0x6C, base + 0x300);
}

static void check_built_tpl(const TplPalette* t, const uint8_t* raw, const char* what)
{
    char msg[160];
    const TplDescriptor* d0;
    const TplDescriptor* d1;

    snprintf(msg, sizeof(msg), "%s: root, count, descriptor table", what);
    check(t != NULL && t->magic == TPL_MAGIC && t->count == 2 && t->descriptors != NULL, msg);
    if (t == NULL || t->descriptors == NULL) {
        return;
    }
    d0 = &t->descriptors[0];
    d1 = &t->descriptors[1];
    snprintf(msg, sizeof(msg), "%s: image 0 fields swapped, data points into the file, unpacked set", what);
    check(d0->image != NULL && d0->clut == NULL && d0->image->height == 32 && d0->image->width == 48 &&
              d0->image->format == 5 && d0->image->wrap_s == 1 && d0->image->wrap_t == 2 &&
              d0->image->min_filter == 3 && d0->image->mag_filter == 1 && d0->image->lod_bias == 0.5f &&
              d0->image->data == (const void*)(raw + 0x100) && d0->image->unpacked == 1,
          msg);
    snprintf(msg, sizeof(msg), "%s: image 1 and its palette", what);
    check(d1->image != NULL && d1->clut != NULL && d1->image->height == 8 && d1->image->width == 16 &&
              d1->image->format == 9 && d1->image->min_lod == 3 && d1->image->max_lod == 4 &&
              d1->image->data == (const void*)(raw + 0x200) && d1->clut->entries == 256 && d1->clut->format == 2 &&
              d1->clut->data == (const void*)(raw + 0x300) && d1->clut->unpacked == 1,
          msg);
}

static void test_synthetic(void)
{
    uint64_t file_store[0x80];
    uint64_t arena_store[0x40];
    uint64_t copy_store[0x80];
    uint8_t* raw = (uint8_t*)file_store;
    uint8_t* copy = (uint8_t*)copy_store;
    size_t need;
    TplPalette* t;

    build_tpl(raw, 0);
    memcpy(copy, raw, 0x400);
    need = port_tpl_struct_bytes(raw, 0x400, 0);
    check(need == 16 + 2 * 16 + 2 * (0x30 + 0x10) && need <= sizeof(arena_store), "tpl: struct bytes for two images");
    t = port_tpl_convert(raw, 0x400, 0, arena_store, need);
    check_built_tpl(t, raw, "tpl file form");
    check(t == (TplPalette*)arena_store, "tpl: the root is the first object of the arena");
    check(memcmp(raw, copy, 0x400) == 0, "tpl: the file image (texels, palette) is left untouched");

    build_tpl(raw, 0x80100000u);
    t = port_tpl_convert(raw, 0x400, 0x80100000u, arena_store, need);
    check_built_tpl(t, raw, "tpl absolute-address form (base 0x80100000)");

    build_tpl(raw, 0);
    /* the bound counts a palette for image 0 too; the real use is 160 bytes, so 128 cannot hold it */
    check(port_tpl_convert(raw, 0x400, 0, arena_store, need - 48) == NULL, "tpl: an arena that is too small is refused");
    put32(raw, 0x12345678);
    check(port_tpl_struct_bytes(raw, 0x400, 0) == 0 && port_tpl_convert(raw, 0x400, 0, arena_store, need) == NULL,
          "tpl: wrong magic is refused");
    build_tpl(raw, 0);
    put32(raw + 4, 0);
    check(port_tpl_struct_bytes(raw, 0x400, 0) == 0, "tpl: no images is refused");
    build_tpl(raw, 0);
    put32(raw + 8, 0x3F8);
    check(port_tpl_struct_bytes(raw, 0x400, 0) == 0, "tpl: a descriptor table running past the file is refused");
    build_tpl(raw, 0);
    put32(raw + 0x24, 0x7000); /* image 0 data outside the file */
    check(port_tpl_convert(raw, 0x400, 0, arena_store, need) == NULL, "tpl: image data outside the file is refused");
}

typedef struct RawProbe {
    int calls;
    int ok;
    u8* data;
} RawProbe;

static void raw_probe_cb(DvdRequest* req, int ok)
{
    RawProbe* p = (RawProbe*)req->user;

    p->calls++;
    p->ok = ok;
    p->data = (u8*)req->dest;
}

extern const char* asset_archive_names[9]; /* asset_path.c: the archive of each kind */
extern u32 asset_system_offsets[8];         /* asset_path.c: member offsets of SYSTEM.MRG */
const uint8_t* port_font_bytes(void); /* asset_host.c: the disc's font bytes the registered font points into */

/* Every image and palette of the loaded asset (kind, sub) against the bytes of the file it came from, read raw. */
static int compare_with_file(u8 kind, u8 sub, const char* path, s32 size, u32 offset, int* images_out)
{
    RawProbe raw = { 0 };
    int i;
    int good = 1;
    u32 count;
    u32 table;

    dvd_request_queue(0x40000020, 0, path, NULL, size, (s32)offset, raw_probe_cb, &raw);
    port_dvd_pump();
    if (raw.calls != 1 || raw.ok != 1 || raw.data == NULL) {
        return 0;
    }
    count = get32(raw.data + 4);
    table = get32(raw.data + 8);
    for (i = 0; i < (int)count; i++) {
        TplDescriptor* d = asset_get_image(kind, sub, i);
        u32 ioff = get32(raw.data + table + 8 * i);
        u32 coff = get32(raw.data + table + 8 * i + 4);

        if (d == NULL || (ioff != 0) != (d->image != NULL) || (coff != 0) != (d->clut != NULL)) {
            good = 0;
            break;
        }
        if (d->image != NULL) {
            const u8* h = raw.data + ioff;

            if (d->image->height != get16(h) || d->image->width != get16(h + 2) || d->image->format != get32(h + 4) ||
                d->image->wrap_s != get32(h + 0xC) || d->image->mag_filter != get32(h + 0x18) ||
                d->image->min_lod != h[0x21] || d->image->max_lod != h[0x22] ||
                memcmp(d->image->data, raw.data + get32(h + 8), 32) != 0) {
                good = 0;
            }
        }
        if (d->clut != NULL) {
            const u8* h = raw.data + coff;

            if (d->clut->entries != get16(h) || d->clut->format != get32(h + 4) ||
                memcmp(d->clut->data, raw.data + get32(h + 8), 32) != 0) {
                good = 0;
            }
        }
    }
    if (images_out != NULL) {
        *images_out = (int)count;
    }
    game_free(raw.data);
    return good;
}

static void test_assets(void)
{
    u8* picture;
    TplDescriptor* d;
    int images = 0;
    int k;

    /* SYSTEM.MRG member 2 (the world map, 20 images, 0x3CA60 bytes), loaded the way the game loads it. */
    asset_release(ASSET_SYSTEM, 2);
    check(asset_get_image(ASSET_SYSTEM, 2, 0) == NULL, "asset: released, so the lookup finds nothing");
    check(asset_load(ASSET_SYSTEM, 2, 0) == 1, "asset: asset_load queues SYSTEM member 2");
    check(asset_get_image(ASSET_SYSTEM, 2, 0) == NULL, "asset: not visible while still loading");
    port_dvd_pump();
    d = asset_get_image(ASSET_SYSTEM, 2, 0);
    check(d != NULL && d->image != NULL && d->image->width == 640 && d->image->height == 480,
          "asset: image 0 is 640 x 480");
    check(compare_with_file(ASSET_SYSTEM, 2, asset_archive_names[0], (s32)(asset_system_offsets[3] - asset_system_offsets[2]),
                            asset_system_offsets[2], &images) &&
              images > 1 && asset_get_image(ASSET_SYSTEM, 2, images - 1) != NULL &&
              asset_get_image(ASSET_SYSTEM, 2, images) == NULL,
          "asset: every image and palette equals what the file says, texels are the file's bytes");

    /* release and load again: the game's own free of the block, then another conversion */
    for (k = 0; k < 3; k++) {
        asset_release(ASSET_SYSTEM, 2);
        asset_load(ASSET_SYSTEM, 2, 0);
        port_dvd_pump();
    }
    check(asset_get_image(ASSET_SYSTEM, 2, 19) != NULL, "asset: released and loaded three more times");

    /* a member with a palette */
    asset_release(ASSET_SYSTEM, 0);
    asset_load(ASSET_SYSTEM, 0, 0);
    port_dvd_pump();
    check(compare_with_file(ASSET_SYSTEM, 0, asset_archive_names[0], (s32)(asset_system_offsets[1] - asset_system_offsets[0]),
                            asset_system_offsets[0], &images) &&
              images == 12 && asset_get_image(ASSET_SYSTEM, 0, 0)->clut != NULL,
          "asset: SYSTEM member 0 (12 images, with a palette) equals its file");

    /* the font table of the DOL: two 256 x 256 I4 glyph pages whose texels are the DOL's bytes */
    d = asset_get_image(ASSET_MEMORY8, 0, 0);
    check(d != NULL && d->image != NULL && d->clut == NULL && d->image->width == 256 && d->image->height == 256 &&
              d->image->format == 0 && port_font_bytes() != NULL && d->image->data == (void*)(port_font_bytes() + 0x84),
          "font: page 0 is 256 x 256 I4 over the DOL bytes at 0x80148F40");
    d = asset_get_image(ASSET_MEMORY8, 0, 1);
    check(d != NULL && d->image != NULL && port_font_bytes() != NULL && d->image->data == (void*)(port_font_bytes() + 0x8084) &&
              asset_get_image(ASSET_MEMORY8, 0, 2) == NULL,
          "font: page 1 over the DOL bytes at 0x80150F40, no third page");

    /* PICTURE.MRG: 178 members at a 0x1240 stride in the caller's buffer (asset_load_picture_archive, callback asset_on_picture_archive_loaded) */
    picture = game_alloc(0xD6700 + 32);
    check(picture != NULL && asset_load_picture_archive(0, picture) == 1, "picture archive: queued");
    check(asset_get_image(ASSET_PICTURE, 0, 0) == NULL, "picture archive: nothing registered before the read");
    port_dvd_pump();
    d = asset_get_image(ASSET_PICTURE, 0, 0);
    check(d != NULL && d->image != NULL && d->image->width == 96 && d->image->height == 96 &&
              d->image->data == (void*)(picture + 0x40) && asset_get_image(ASSET_PICTURE, 0, 1) == NULL,
          "picture archive: member 0 registered, texels in place in the caller's buffer, one image");
    d = asset_get_image(ASSET_PICTURE, 0xB1, 0);
    check(d != NULL && d->image != NULL && d->image->data == (void*)(picture + 0xD54C0 + 0x40) &&
              asset_get_image(ASSET_PICTURE, 0xB2, 0) == NULL,
          "picture archive: member 0xB1 (at 0xD54C0) registered, 0xB2 is not");
    asset_release(ASSET_PICTURE, ASSET_ANY);
    check(asset_get_image(ASSET_PICTURE, 0, 0) == NULL, "picture archive: released");
    asset_load_picture_archive(0, picture); /* the next conversion frees the structs of the first */
    port_dvd_pump();
    check(asset_get_image(ASSET_PICTURE, 0xB1, 0) != NULL, "picture archive: loaded again");
    asset_release(ASSET_PICTURE, ASSET_ANY);
    game_free(picture);
}

int port_selftest_tpl(void)
{
    failures = 0;
    test_synthetic();
    test_assets();
    return failures;
}
