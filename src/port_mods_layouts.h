/*
 * What the mod loader knows about the game's files (port/docs/mods.md): the record layout of every archive the game
 * cuts into records, and the size rules of the whole files it reads into fixed buffers.
 *
 * Both tables are data about the game, each row citing the decomp site that fixes it. The record layouts of the
 * archives whose offsets live in the game's own .data tables (BATTLEnn / LOCALnn, SYSTEM, EVENT, EFFECT, SCENE) point at
 * those tables, so they cannot drift from the code that reads them. Plain C, no game types.
 */
#ifndef PORT_MODS_LAYOUTS_H
#define PORT_MODS_LAYOUTS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* What a record holds; only used to warn a modder about an obviously wrong file (the game does its own checks). */
typedef enum PortRecordKind {
    PORT_REC_RAW, /* no check */
    PORT_REC_HSD, /* an HSD archive: the first word is its size and cannot be larger than the file */
    PORT_REC_TPL, /* a TPL texture file: starts with the magic 0x0020AF30 */
} PortRecordKind;

typedef struct PortArchiveLayout {
    const char* path;           /* "Model/MONSTER.MRG": the game's path, compared case-insensitively */
    uint32_t stride;            /* != 0: record i = [i * stride, (i + 1) * stride) */
    const uint32_t* offsets;    /* otherwise count + 1 byte offsets: record i = [offsets[i], offsets[i + 1]) */
    uint32_t count;             /* records in the disc's file */
    uint32_t max_count;         /* record indices the port accepts: > count lets a mod append records past the end of the file */
    PortRecordKind kind;
    const char* what;           /* one line: what a record is and how its index relates to ids */
    const char* source;         /* the decomp site that fixes the layout */
} PortArchiveLayout;

int port_layouts_count(void);
const PortArchiveLayout* port_layouts_at(int index);

/* The layout of a game path ("Model/MONSTER.MRG", any case, either slash), or NULL. */
const PortArchiveLayout* port_layout_find(const char* path);

/* The byte range of record `index` of the file: returns 1 and fills start and size (the room the record has), or 0 when the
 * index is not accepted (>= max_count) or the layout gives the record no room (an empty table slot). */
int port_layout_span(const PortArchiveLayout* layout, uint32_t index, uint32_t* start, uint32_t* size);

/* The size of the original file as the layout implies it (count records), 0 if unknown. */
uint32_t port_layout_original_size(const PortArchiveLayout* layout);

/*
 * Size rules of whole-file overrides. The first rule whose pattern ('?' one character, '*' any run, case-insensitive,
 * against the normalised game path) matches decides. `cap` is the largest size the game's buffer takes (0 = the game sizes
 * its buffer from the file or reads by explicit ranges, so any size up to 2 GiB works). `refuse` = never loaded.
 */
typedef struct PortFileRule {
    const char* pattern;
    uint32_t cap;
    uint32_t exact;     /* != 0: the port converts the file by its layout and needs exactly this many bytes (file_convert.h) */
    int refuse;
    const char* what;   /* how the game reads the file, and why the cap */
    const char* source; /* decomp site */
} PortFileRule;

int port_file_rules_count(void);
const PortFileRule* port_file_rules_at(int index);
const PortFileRule* port_file_rule_find(const char* path);

/* Normalises a game or mod path into a comparison key: lower case, forward slashes, no leading slash, repeated slashes
 * collapsed. Returns the length (0 and an empty key for an empty path or one that does not fit). */
size_t port_path_key(const char* path, char* out, size_t size);

/* '?' / '*' match of an already normalised key. */
int port_glob_match(const char* pattern, const char* key);

/* Test hooks: extra layouts (the copy of `path` is kept) that vanish with port_layouts_test_clear. */
int port_layouts_test_add(const PortArchiveLayout* layout);
void port_layouts_test_clear(void);

#ifdef __cplusplus
}
#endif

#endif
