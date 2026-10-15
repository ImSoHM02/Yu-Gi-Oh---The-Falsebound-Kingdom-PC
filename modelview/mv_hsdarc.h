/*
 * HSD archive reader and writer on raw bytes (big-endian, as the disc stores them), without type knowledge.
 *
 * An archive is cut into blocks: a block starts at offset 0, at every public symbol and at every address a relocated pointer
 * refers to, and runs to the next start (so a block carries any padding or unreferenced bytes that follow it). Pointer slots are
 * kept as (target block, offset inside it), so blocks can be moved, added, copied and dropped and the relocation table is rebuilt
 * on write. Written in the original order, an unedited archive comes out byte for byte as it was read (port/docs/model-import.md).
 */
#ifndef MV_HSDARC_H
#define MV_HSDARC_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct HaPtr {
    uint32_t at;   /* offset of the pointer word inside its block */
    int tblk;      /* target block */
    uint32_t toff; /* offset inside the target block */
} HaPtr;

typedef struct HaBlock {
    uint32_t orig_off; /* offset in the data section it was read from; UINT32_MAX for a block made by the editor */
    uint32_t size;
    uint8_t* data;     /* big-endian bytes; pointer slots hold garbage until written */
    uint32_t align;    /* alignment kept when the block moves (1..32) */
    HaPtr* ptr;
    int n_ptr, cap_ptr;
    int dead;          /* dropped (not written) */
    int glue_next;     /* the next block (index + 1) continues one object (a display list a pointer splits): never separated */
    uint32_t new_off;  /* placement of the last write */
} HaBlock;

typedef struct HaSym {
    char name[64];
    int blk;       /* public: the block of the symbol's address; extern: the block holding the slot */
    uint32_t off;
} HaSym;

typedef struct HaArc {
    HaBlock* b;
    int nb, cap;
    HaSym* pub;
    int n_pub;
    HaSym* ext;
    int n_ext;
    uint8_t version[4];
    uint32_t pad[2];
    uint32_t orig_file_size;
} HaArc;

/* Parses an archive. NULL and a message on failure. */
HaArc* ha_parse(const uint8_t* file, size_t size, char* err, int err_size);
void ha_free(HaArc* a);

/* Block holding data offset `off` of the original archive (binary search over the read blocks), -1 if none. */
int ha_block_of(const HaArc* a, uint32_t off, uint32_t* inner);

/* Pointer slot at (blk, at): the index in b[blk].ptr, -1 when that word is not a pointer. */
int ha_ptr_index(const HaArc* a, int blk, uint32_t at);
/* Reads the pointer at (blk, at): 1 and the target, or 0 when the word is not relocated (a NULL or a scalar). */
int ha_get_ptr(const HaArc* a, int blk, uint32_t at, int* tblk, uint32_t* toff);
/* Sets (or adds) the pointer slot at (blk, at); tblk < 0 clears it (the word becomes 0). */
void ha_set_ptr(HaArc* a, int blk, uint32_t at, int tblk, uint32_t toff);

/* Adds a block (copies `size` bytes; NULL = zeros). Returns its index. */
int ha_new_block(HaArc* a, const void* data, uint32_t size, uint32_t align);
/* Copies a block with its pointer slots (same targets). */
int ha_clone_block(HaArc* a, int blk);

/* Big-endian scalars inside a block. */
uint32_t ha_u32(const HaArc* a, int blk, uint32_t at);
uint16_t ha_u16(const HaArc* a, int blk, uint32_t at);
float ha_f32(const HaArc* a, int blk, uint32_t at);
void ha_put_u32(HaArc* a, int blk, uint32_t at, uint32_t v);
void ha_put_u16(HaArc* a, int blk, uint32_t at, uint16_t v);
void ha_put_f32(HaArc* a, int blk, uint32_t at, float v);

/* Declares that the original bytes [off, off + len) are one object (a display list, texels): the blocks it spans move and drop
 * together. */
void ha_glue_range(HaArc* a, uint32_t off, uint32_t len);

/* Marks blocks reachable from the public symbols (and extern slots): reach[nb] = 1. */
void ha_reach(const HaArc* a, uint8_t* reach);
/* Drops blocks that `before` (a ha_reach of the archive before the edits) marked and that are no longer reachable. Blocks
 * nothing reached before (residue the original carries) are kept. Returns how many were dropped. */
int ha_drop_unreached(HaArc* a, const uint8_t* before, int nb_before);

/* Layouts for ha_write. */
enum {
    HA_LAYOUT_ORIGINAL = 0, /* read blocks in their original order, new blocks after them */
    HA_LAYOUT_REVERSED = 1, /* every block in reverse order (a test of the writer: every pointer moves) */
};

/* Serialises the archive (header, data, relocation table, public and extern tables, strings). Returns a malloc'd buffer and its
 * size, or NULL. */
uint8_t* ha_write(HaArc* a, int layout, size_t* out_size);

/* Checks a written image against the graph it was written from: every block's bytes at its placement, every pointer slot
 * relocated to its target's placement, nothing else relocated. 1 when it holds; a message otherwise. */
int ha_check_written(const HaArc* a, const uint8_t* img, size_t size, char* err, int err_size);

#ifdef __cplusplus
}
#endif

#endif
