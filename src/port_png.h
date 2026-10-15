/*
 * PNG reading for mod files (effect skins, mods stage 3b). Plain C, no game headers.
 */
#ifndef PORT_PNG_H
#define PORT_PNG_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 1 when the build has a PNG reader (libpng through Aurora). */
int port_png_available(void);

/* Decodes a PNG held in memory into 8-bit RGBA, rows top to bottom (any PNG colour type; palettes, grey and 16-bit channels are
 * converted). Refuses pictures wider or higher than `max_side`. Returns 1 and a malloc'd buffer of width * height * 4 bytes (free it),
 * or 0 and a one-line reason. */
int port_png_decode_rgba(const void* bytes, size_t size, int max_side, uint8_t** rgba, int* width, int* height, char* err, size_t err_size);

/* Encodes 8-bit RGBA rows as a PNG in memory (self tests and tools). Returns 1 and a malloc'd buffer (free it), or 0. */
int port_png_encode_rgba(const uint8_t* rgba, int width, int height, uint8_t** png, size_t* png_size);

#ifdef __cplusplus
}
#endif

#endif
