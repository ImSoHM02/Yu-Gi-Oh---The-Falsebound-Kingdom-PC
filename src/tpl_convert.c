/* See tpl_convert.h. */
#include "tpl_convert.h"

#include <stdio.h>

#include "dat_convert.h"
#include "dat_types_gen.h"

/* No TPL on the disc has more than 66 images (EFFECT.MRG); the header field is untrusted anyway. */
#define TPL_MAX_IMAGES 4096u

/* dat_convert hands out 16-byte granules. */
#define GRANULE(n) (((size_t)(n) + 15u) & ~(size_t)15u)

static uint32_t rd32(const uint8_t* p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

size_t port_tpl_struct_bytes(const uint8_t* be, size_t size, uint32_t base)
{
    uint32_t count, table;

    if (be == NULL || size < 0x14 || size > 0x7FFFFFF0u || rd32(be) != TPL_MAGIC) {
        return 0;
    }
    count = rd32(be + 4);
    table = rd32(be + 8) - base;
    if (count == 0 || count > TPL_MAX_IMAGES || table >= size || (uint64_t)table + (uint64_t)count * 8u > size) {
        return 0;
    }
    /* the palette header, the descriptor array, and at most one image and one palette header per descriptor */
    return GRANULE(sizeof(TplPalette)) + GRANULE((size_t)count * sizeof(TplDescriptor)) +
           (size_t)count * (GRANULE(sizeof(TplImage)) + GRANULE(sizeof(TplClut)));
}

TplPalette* port_tpl_convert(uint8_t* be, size_t size, uint32_t base, void* arena, size_t arena_size)
{
    DatCtx* ctx;
    TplPalette* root;
    uint32_t i;
    const char* why = NULL;

    if (port_tpl_struct_bytes(be, size, base) == 0) {
        printf("[tpl] not a TPL (bad magic, image count or descriptor table), %zu bytes\n", size);
        return NULL;
    }
    if (arena == NULL || ((uintptr_t)arena & 15u) != 0) {
        printf("[tpl] the arena must be 16-byte aligned\n");
        return NULL;
    }
    ctx = dat_open_flat_ex(be, size, base, arena, arena_size);
    if (ctx == NULL) {
        return NULL;
    }
    root = (TplPalette*)dat_convert_root(ctx, &T_TplPalette, 0);
    if (dat_arena_overflowed(ctx)) {
        why = "the arena is too small";
    } else if (root != (TplPalette*)arena || root->descriptors == NULL) {
        why = "the descriptor table did not convert";
    }
    dat_close(ctx);
    if (why != NULL) {
        printf("[tpl] conversion failed: %s (%zu bytes, arena %zu)\n", why, size, arena_size);
        return NULL;
    }

    /* A descriptor whose image has no usable pixel pointer would be bound with garbage later: refuse the file. */
    for (i = 0; i < root->count; i++) {
        TplDescriptor* d = &root->descriptors[i];

        if (d->image != NULL) {
            const uint8_t* px = (const uint8_t*)d->image->data;

            if (px == NULL || px < be || px >= be + size) {
                printf("[tpl] image %u of %zu bytes has its data outside the file\n", i, size);
                return NULL;
            }
            d->image->unpacked = 1;
        }
        if (d->clut != NULL) {
            const uint8_t* px = (const uint8_t*)d->clut->data;

            if (px == NULL || px < be || px >= be + size) {
                printf("[tpl] palette %u of %zu bytes has its data outside the file\n", i, size);
                return NULL;
            }
            d->clut->unpacked = 1;
        }
    }
    return root;
}
