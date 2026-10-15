/*
 * PNG reading for mod files (port_png.h). Uses libpng's simplified API; libpng is the copy Aurora already builds and links (aurora_gx
 * reads and writes PNG with it), so the port adds no third-party dependency of its own. Built in its own small library without the
 * decomp prelude (port/CMakeLists.txt, `port_png`), so png.h sees the plain host headers.
 */
#include "port_png.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef PORT_HAVE_PNG
#include <png.h>
#endif

int port_png_available(void)
{
#ifdef PORT_HAVE_PNG
    return 1;
#else
    return 0;
#endif
}

int port_png_decode_rgba(const void* bytes, size_t size, int max_side, uint8_t** rgba, int* width, int* height, char* err, size_t err_size)
{
#ifdef PORT_HAVE_PNG
    png_image img;
    uint8_t* out;

    *rgba = NULL;
    *width = *height = 0;
    if (bytes == NULL || size < 8) {
        snprintf(err, err_size, "not a PNG file (too short)");
        return 0;
    }
    if (memcmp(bytes, "\x89PNG\r\n\x1a\n", 8) != 0) {
        snprintf(err, err_size, "not a PNG file (no PNG signature)");
        return 0;
    }
    memset(&img, 0, sizeof(img));
    img.version = PNG_IMAGE_VERSION;
    if (!png_image_begin_read_from_memory(&img, bytes, size)) {
        snprintf(err, err_size, "the PNG cannot be read: %s", img.message);
        png_image_free(&img);
        return 0;
    }
    if (img.width == 0 || img.height == 0 || (int)img.width > max_side || (int)img.height > max_side) {
        snprintf(err, err_size, "the picture is %ux%u; at most %dx%d is allowed", (unsigned)img.width, (unsigned)img.height, max_side, max_side);
        png_image_free(&img);
        return 0;
    }
    img.format = PNG_FORMAT_RGBA;
    out = (uint8_t*)malloc(PNG_IMAGE_SIZE(img));
    if (out == NULL) {
        snprintf(err, err_size, "out of memory");
        png_image_free(&img);
        return 0;
    }
    if (!png_image_finish_read(&img, NULL, out, 0, NULL)) {
        snprintf(err, err_size, "the PNG cannot be decoded: %s", img.message);
        free(out);
        png_image_free(&img);
        return 0;
    }
    *rgba = out;
    *width = (int)img.width;
    *height = (int)img.height;
    png_image_free(&img);
    return 1;
#else
    (void)bytes;
    (void)size;
    (void)max_side;
    *rgba = NULL;
    *width = *height = 0;
    snprintf(err, err_size, "this build reads no PNG files");
    return 0;
#endif
}

int port_png_encode_rgba(const uint8_t* rgba, int width, int height, uint8_t** png, size_t* png_size)
{
#ifdef PORT_HAVE_PNG
    png_image img;
    png_alloc_size_t n = 0;
    uint8_t* out;

    *png = NULL;
    *png_size = 0;
    memset(&img, 0, sizeof(img));
    img.version = PNG_IMAGE_VERSION;
    img.width = (png_uint_32)width;
    img.height = (png_uint_32)height;
    img.format = PNG_FORMAT_RGBA;
    if (!png_image_write_to_memory(&img, NULL, &n, 0, rgba, 0, NULL) || n == 0) {
        return 0;
    }
    out = (uint8_t*)malloc((size_t)n);
    if (out == NULL) {
        return 0;
    }
    if (!png_image_write_to_memory(&img, out, &n, 0, rgba, 0, NULL)) {
        free(out);
        return 0;
    }
    *png = out;
    *png_size = (size_t)n;
    return 1;
#else
    (void)rgba;
    (void)width;
    (void)height;
    *png = NULL;
    *png_size = 0;
    return 0;
#endif
}
