/*
 * TPL (Nintendo texture palette) files in host layout.
 *
 * A TPL is three small structs with 32-bit pointer slots: TplPalette (magic, count, descriptor table),
 * TplDescriptor (image, clut) and the image and palette headers (TplImage, TplClut). The game relocates them in
 * place after the load (fn_8008FDBC); on the host the structs are wider and the fields big-endian, so they are
 * rebuilt instead (user decisions 2026-10-07: host layout at load, typed fields swapped once, texel and palette
 * data left big-endian for Aurora). The conversion is the generic one of dat_convert.c, driven by the descriptors
 * generated from the DAT_* annotations of include/game/asset_path.h (T_TplPalette); this file only adds the
 * checks and the sizing around it.
 *
 * Where the converted structs live is the caller's choice (the `arena`): the texel and palette bytes are never
 * copied, the converted TplImage.data and TplClut.data point into the big-endian file image `be`.
 */
#ifndef PORT_TPL_CONVERT_H
#define PORT_TPL_CONVERT_H

#include <stddef.h>
#include <stdint.h>

#include <game/asset_path.h>

/*
 * Bytes of host structs that port_tpl_convert may need for the TPL at `be` (an upper bound from the header's image
 * count), or 0 when `be` is not a plausible TPL: wrong magic, no or too many images, descriptor table outside the
 * `size` bytes. `base` as in port_tpl_convert.
 */
size_t port_tpl_struct_bytes(const uint8_t* be, size_t size, uint32_t base);

/*
 * Converts the big-endian TPL at `be` (`size` bytes, pointers are offsets from `be`, or `base` + offset when base is
 * not 0: the font table in the DOL's .rodata keeps absolute GameCube addresses) into host structs placed in
 * arena[0..arena_size). `arena` must be 16-byte aligned; the root TplPalette is arena[0]. Image and palette data are
 * not copied: they stay big-endian inside `be`, which must outlive the result. `unpacked` is set to 1 on every image
 * and palette, as fn_8008FDBC does once it has relocated them. Returns the root, or NULL (and logs why) for a bad
 * file or an arena that is too small; the arena is then garbage.
 */
TplPalette* port_tpl_convert(uint8_t* be, size_t size, uint32_t base, void* arena, size_t arena_size);

#endif
