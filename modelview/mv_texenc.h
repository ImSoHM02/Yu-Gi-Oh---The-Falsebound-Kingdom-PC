/* Model import, textures: PNG reading and GameCube texture encoding. See mv_texenc.c. */
#ifndef MV_TEXENC_H
#define MV_TEXENC_H

#include "mv_core.h"

#ifdef __cplusplus
extern "C" {
#endif

enum { MV_TF_RGB5A3 = 5, MV_TF_RGBA8 = 6, MV_TF_CMPR = 14 };

int mv_png_read(const char* path, MvImage* out, char* err, int err_size);
int mv_png_read_mem(const uint8_t* data, size_t n, MvImage* out, char* err, int err_size);

/* Encodes an RGBA image to `fmt` with `levels` mip levels (1 = none), big-endian tiles. Returns the buffer (malloc'd). */
uint8_t* mv_gx_encode(const MvImage* im, int fmt, int levels, size_t* out_size);

/* 0 opaque, 1 only fully transparent or opaque texels, 2 partial alpha. */
int mv_image_alpha_kind(const MvImage* im);

#ifdef __cplusplus
}
#endif

#endif
