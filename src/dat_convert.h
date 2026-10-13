/*
 * Prototype of a type-description-driven loader for HSD archives (spike).
 *
 * An HSD archive is a big-endian image of 32-bit-pointer structs plus a
 * relocation table that lists every pointer slot (offsets from the data start).
 * The decomp's HSD code reads those structs directly through host pointers. This
 * converter produces a host-layout copy of the struct graph:
 *   - every scalar is byte-swapped to host order,
 *   - every relocated pointer becomes a host pointer to the converted target,
 *   - blobs the GPU or the stream parsers consume (display lists, vertex arrays,
 *     texels, palettes, keyframe streams) stay in the original buffer, untouched.
 * One description serves both builds: with 4-byte pointers (the 32-bit
 * executable) host layout == file layout and the conversion is done in place;
 * with 8-byte pointers each struct is rebuilt (offsetof() gives the host layout,
 * the file offsets are written down once).
 *
 * Counts, terminators and union discriminators are the information the decomp's
 * headers already carry as DAT_COUNT / DAT_TERMINATED / DAT_IF annotations
 * (include/dat_macros.h); here they are small C callbacks that read the already
 * converted parent.
 */
#ifndef PORT_DAT_CONVERT_H
#define PORT_DAT_CONVERT_H

#include <stddef.h>
#include <stdint.h>

/* The converter recurses once per level of structs reached through pointers; a pointer chain deeper than this is not followed
 * (DatStats.too_deep), so a crafted archive cannot overflow the stack. The deepest archive of the disc nests 55 levels (port_selftest_moddata.c checks all 894 model and texture records). */
#define DAT_MAX_DEPTH 512

typedef enum DatKind {
    DK_U8, DK_S8, DK_U16, DK_S16, DK_U32, DK_S32, DK_F32,
    DK_PTR,
} DatKind;

typedef enum DatPtrMode {
    DP_OBJ,        /* pointer to one struct of `target` */
    DP_OBJ_ARRAY,  /* pointer to an array of `target`: `count`, or until target->is_end */
    DP_PTR_ARRAY,  /* pointer to an array of pointers to `target`: `count`, or until NULL */
    DP_BLOB,       /* pointer to bytes that stay as they are (`count` = byte length, 0 = unknown) */
    DP_STRING,     /* pointer to a NUL-terminated string that stays as it is */
    DP_ID,         /* an object address used as an opaque key (HSD_AObjDesc.obj_id): becomes the host address of
                      whatever object ended up at that offset, else a pointer into the raw data */
    DP_PTR_ARRAY_OF_ARRAYS, /* NULL-terminated array of pointers, each to a terminated array of `target` (envelopes) */
    DP_UNTYPED,    /* a relocated pointer this description cannot follow (counted as a gap) */
} DatPtrMode;

typedef struct DatType DatType;
typedef int (*DatCountFn)(const void* parent);   /* parent = converted host struct */
typedef int (*DatCondFn)(const void* parent);

typedef struct DatField {
    uint16_t file_off;     /* offset in the GameCube (32-bit, big-endian) layout */
    uint16_t host_off;     /* offsetof() in the host struct */
    uint8_t kind;          /* DatKind */
    uint8_t n;             /* inline array length for scalars (Vec3 = 3 x F32) */
    uint8_t mode;          /* DatPtrMode, for DK_PTR */
    const DatType* target;
    DatCountFn count;      /* element count / blob length; NULL = terminated */
    DatCondFn cond;        /* field is valid only when this returns non-zero (union members) */
    const char* name;
    uint8_t extent;        /* DP_OBJ_ARRAY without count/terminator: runs until the next address any pointer refers to */
} DatField;

struct DatType {
    const char* name;
    uint16_t file_size;
    uint16_t host_size;
    const DatField* fields;
    int nfields;
    /* for DP_OBJ_ARRAY without a count: does this (still big-endian) element end the array? */
    int (*is_end)(const uint8_t* be_elem);
};

typedef struct DatStats {
    uint32_t objects;          /* converted structs */
    uint64_t host_bytes;       /* bytes allocated for them (0 when converting in place) */
    uint32_t reloc_total;      /* relocation entries in the archive */
    uint32_t reloc_explained;  /* consumed by a described pointer field */
    uint32_t unrelocated_ptr;  /* described pointer field, non-zero, but not in the relocation table */
    uint32_t relocated_scalar; /* relocation slot inside a converted struct that the description treats as a scalar */
    uint32_t untyped_ptr;      /* pointer fields marked DP_UNTYPED that were non-null */
    uint32_t reached_twice_as_different_type;
    uint32_t blobs;
    uint64_t blob_bytes_known;
    uint32_t extents;          /* blobs whose length is "up to the next thing in the archive" (vertex arrays), see dat_blob_extent */
    uint32_t max_depth;        /* deepest nesting of structs reached through pointers (the converter recurses once per level) */
    uint32_t too_deep;         /* pointers not followed because the nesting passed DAT_MAX_DEPTH (a crafted or damaged archive) */
} DatStats;

typedef struct DatCtx DatCtx;

/*
 * `file` is the raw archive (big-endian). The header is decoded here. `in_place`
 * converts inside the buffer (only valid for 4-byte pointers).
 */
DatCtx* dat_open(uint8_t* file, size_t file_size, int in_place);
/*
 * For files that are not HSD archives but store pointers as offsets from the start of the file with no relocation
 * table, such as a Nintendo TPL: the whole file is the data, every non-zero pointer field is an offset, and the
 * root is converted with dat_convert_root(ctx, type, 0). Never in place.
 */
DatCtx* dat_open_flat(uint8_t* file, size_t file_size);
/*
 * dat_open_flat with two additions for the runtime TPL loader (port/src/tpl_convert.c):
 *   base  a pointer slot holds `base + offset` instead of `offset` (the font table in the DOL's .rodata keeps
 *         absolute GameCube addresses; `file` is then the bytes starting at address `base`);
 *   arena the converted structs are bump-allocated from arena[0..arena_size) (16-byte granules, first object at
 *         arena[0]) instead of a context-owned chunk, so the caller decides how long they live. When it is too
 *         small the context falls back to chunks (so nothing crashes) and dat_arena_overflowed() says the result
 *         must be discarded. arena = NULL: the context owns the structs (until dat_close), as in dat_open_flat.
 */
DatCtx* dat_open_flat_ex(uint8_t* file, size_t file_size, uint32_t base, void* arena, size_t arena_size);
int dat_arena_overflowed(const DatCtx* ctx);
void dat_close(DatCtx* ctx);
/* The newest open context, and closing all those opened since: for a caller that ran the converter behind an exception guard (the mod
 * scan, port_mods_validate.c) and must not leave the context of an aborted conversion in the list that dat_blob_extent searches. */
void* dat_live_mark(void);
void dat_close_since(void* mark);

/*
 * Frees the bookkeeping of the conversion (per-word type and address maps, memo, relocation table, ranges: about four
 * times the archive's data size) once dat_convert_root has returned and nothing needs dat_public, dat_owner_of,
 * dat_slot_explained, dat_unexplained or dat_type_tally any more (they report nothing afterwards; dat_stats keeps its
 * numbers). What stays is what a loaded archive needs for as long as it is in use: the converted structs, the data
 * pointer and the extent table of dat_blob_extent. Without it a context costs several times the structs it produced.
 */
void dat_trim(DatCtx* ctx);

const uint8_t* dat_data(const DatCtx* ctx);
uint32_t dat_data_size(const DatCtx* ctx);
/* Public symbol (file offset of its object) or 0xFFFFFFFF. */
uint32_t dat_public(const DatCtx* ctx, const char* name);

/* Convert the object at `off` (data-relative) as `type`; returns the host pointer. */
void* dat_convert_root(DatCtx* ctx, const DatType* type, uint32_t off);

/* Relocation slots the conversion has not explained: fills `out` with up to `max` slot offsets. */
uint32_t dat_unexplained(const DatCtx* ctx, uint32_t* out, uint32_t max);
/* Which converted struct (if any) contains data offset `off`: its type name and start. */
const char* dat_owner_of(const DatCtx* ctx, uint32_t off, uint32_t* start);

const DatStats* dat_stats(const DatCtx* ctx);

/* Is the relocation slot at data offset `slot` consumed by a described pointer field? (-1 if it is not a relocation) */
int dat_slot_explained(const DatCtx* ctx, uint32_t slot);
/* Relocation table, host order. */
uint32_t dat_reloc_count(const DatCtx* ctx);
uint32_t dat_reloc_at(const DatCtx* ctx, uint32_t i);

/*
 * Length in bytes of the blob that starts at `p` when the descriptors mark its length as "up to whatever comes next"
 * (DAT_EXTENT: a vertex array, whose size the archive does not store): from p to the next address any pointer of the
 * archive refers to, or the end of the data. 0 when p is not the start of such a blob of an open archive. This is what
 * port_GXSetArray hands to Aurora as the array size. Not thread safe against dat_open/dat_close.
 */
size_t dat_blob_extent(const void* p);
/* Does p lie in the data of an archive that is open (dat_open .. dat_close)? Diagnostics: a display list or vertex array
 * that is drawn after its archive was released is not. */
int dat_in_live_data(const void* p);

/*
 * Digest of what the conversion produced (every converted struct, pointers normalised to offsets), for regression
 * checks: it must not change when the descriptors are regenerated unless the layout meant to change. Meaningful only
 * between runs of the same build mode (host struct layout, or in place).
 */
uint64_t dat_digest(const DatCtx* ctx);

/* Per-type tally of what was converted: calls fn(type name, structs, file bytes) for each type seen. */
void dat_type_tally(const DatCtx* ctx, void (*fn)(const char* name, uint32_t count, uint32_t bytes, void* user), void* user);

/* Checks every field's file_off against host_off; meaningful (and required to pass) on 4-byte-pointer builds. */
int dat_selfcheck(const DatType* const* types, int ntypes, int verbose);

#endif
