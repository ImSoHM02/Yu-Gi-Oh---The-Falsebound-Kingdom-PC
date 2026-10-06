/* See dat_gen_support.h. */
#include "dat_gen_support.h"

uint32_t dat_rd_be(const uint8_t* p, int width)
{
    switch (width) {
    case 1: return p[0];
    case 2: return (uint32_t)p[0] << 8 | p[1];
    default: return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
    }
}

/* Tile size of a texture format, as shifts of the width and height (__GXGetTexTileShift). */
static void tile_shift(uint32_t format, uint32_t* sx, uint32_t* sy)
{
    switch (format) {
    case 0x0: case 0x8: case 0xE: case 0x20: case 0x30:                           /* I4 C4 CMPR R4 Z4 */
        *sx = 3; *sy = 3; break;
    case 0x1: case 0x2: case 0x9: case 0x11: case 0x22: case 0x27: case 0x28:      /* I8 IA4 C8 Z8 RA4 A8 R8 */
    case 0x29: case 0x2A: case 0x39: case 0x3A:                                   /* G8 B8 Z8M Z8L */
        *sx = 3; *sy = 2; break;
    default:                                                                      /* IA8 RGB565 RGB5A3 RGBA8 C14X2 Z16 Z24X8 RA8 RG8 GB8 Z16L */
        *sx = 2; *sy = 2; break;
    }
}

uint32_t dat_GXGetTexBufferSize(uint16_t width, uint16_t height, uint32_t format, uint8_t mipmap, uint8_t max_lod)
{
    uint32_t sx, sy, tile_bytes, size, nx, ny, level;

    tile_shift(format, &sx, &sy);
    tile_bytes = (format == 0x6 || format == 0x16) ? 64 : 32;   /* RGBA8, Z24X8 */
    if (mipmap == 1) {
        size = 0;
        for (level = 0; level < max_lod; level++) {
            nx = (width + (1u << sx) - 1) >> sx;
            ny = (height + (1u << sy) - 1) >> sy;
            size += tile_bytes * (nx * ny);
            if (width == 1 && height == 1) break;
            width = width > 1 ? width >> 1 : 1;
            height = height > 1 ? height >> 1 : 1;
        }
    } else {
        nx = (width + (1u << sx) - 1) >> sx;
        ny = (height + (1u << sy) - 1) >> sy;
        size = nx * ny * tile_bytes;
    }
    return size;
}
