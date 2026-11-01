/*
 * Texture references (port/docs/vanilla-ground.md, "Texture references"): a mod's own HSD scene archive (a stage or arena piece, a
 * prop's file) may say that a texture slot takes its pixels from an image of a disc archive, so that no disc pixels are ever in a mod.
 *
 * In the archive (big-endian, like the rest of it): a public symbol `texture_refs` at a table
 *
 *     u32 count;                       1 .. PORT_TEXREF_MAX
 *     struct { u32 image;              pointer (relocated) to the slot: an HSD_ImageDesc of this archive
 *              u32 source;             pointer (relocated) to a NUL-terminated reference, "local:<stage>:<piece>" or
 *                                      "battle:<arena>:<piece>" (the pieces the game's own offset tables cut)
 *              u32 index;              the image's number in the source piece (port_texref_find_image's order)
 *              u32 reserved; } ref[count];   0
 *
 * The slot's HSD_ImageDesc declares the expected image: width, height, format, the mipmap flag and maxLOD; its image_ptr points
 * (relocated) at an area of this archive's data of exactly GXGetTexBufferSize(width, height, format, mipmap, maxLOD + 1) bytes that
 * holds no pointer (zeros, by convention). When the archive is read (model_host.c, before the conversion; props' own files when a
 * group is built) the source image's bytes are copied into that area. The archive's size and layout never change.
 *
 * Images of a piece are numbered in draw-tree order, each HSD_ImageDesc once: model set 0 first; in a joint its DObjs in list order,
 * each DObj's material's TObjs in list order; then the joint's children depth first, then its next. Instance, particle and spline joints
 * hold no DObj. Images that only a material animation names (texture swaps) are not numbered.
 *
 * Palette formats (C4, C8, C14X2) are refused: their colours live in the TObj's own TLUT description, which a reference does not carry.
 * Mipmapped images are copied whole (every level) when the slot declares the same mipmap flag and maxLOD.
 */
#ifndef PORT_TEXREF_H
#define PORT_TEXREF_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PORT_TEXREF_SYMBOL "texture_refs"
#define PORT_TEXREF_MAX 64

typedef struct PortTexImage {
    uint32_t desc;     /* data offset of the HSD_ImageDesc */
    uint32_t pixels;   /* data offset of its pixels */
    uint32_t bytes;    /* GXGetTexBufferSize of the declared image */
    uint32_t width, height, format, mipmap;
    float max_lod;
} PortTexImage;

typedef struct PortTexRef {
    PortTexImage slot; /* the slot in the referring archive */
    char source[48];   /* the reference as written */
    uint32_t index;    /* the image's number in the source */
} PortTexRef;

/* The archive's texture references (pure, no disc). Returns their count (0: the archive has none), -1 with a reason. */
int port_texref_parse(const uint8_t* arc, uint32_t size, PortTexRef* out, int max, char* why, size_t why_size);

/* Image `index` of an HSD archive with scene_data (pure). 1 with its fields; 0 with a reason (no such image, a damaged archive). */
int port_texref_find_image(const uint8_t* arc, uint32_t size, uint32_t index, PortTexImage* out, char* why, size_t why_size);

/* How many images the archive's draw tree has (the order above), -1 for a damaged archive. */
int port_texref_count_images(const uint8_t* arc, uint32_t size);

/* Checks every reference against the disc: the source piece exists and is readable, it has that image, the image has the slot's size,
 * format and mipmaps, and is no palette format. 1 = fine (*n_refs references, maybe 0); 0 with a reason for the first that fails. */
int port_texref_check(const uint8_t* arc, uint32_t size, int* n_refs, char* why, size_t why_size);

/* Fills the slots in place from the disc. Returns how many were filled (0: none to fill), -1 with a reason (nothing was copied after the
 * first failure; the slots filled before it keep their pixels). Logs one line per filled texture, naming `what`. */
int port_texref_fill(uint8_t* arc, uint32_t size, const char* what, char* why, size_t why_size);

/* Self test: forget the cached source pieces. */
void port_texref_cache_clear(void);

#ifdef __cplusplus
}
#endif

#endif
