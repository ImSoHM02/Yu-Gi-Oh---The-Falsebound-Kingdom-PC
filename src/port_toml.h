/*
 * A small reader for the subset of TOML that data mods use (port/docs/mods.md, "Stage 2"). Plain C, no game types.
 *
 * Supported: comments, [dotted.table.headers] with bare segments (letters, digits, '_' and '-': 42 and 0x2A are fine),
 * `key = value` lines with dotted bare keys, integers (decimal, 0x, 0o, 0b, a sign, '_' separators), floats (plain
 * decimal or exponent form), true/false, "basic strings" with the TOML escapes (\n, \t, \\, \", \uXXXX, \UXXXXXXXX),
 * 'literal strings', and arrays of those on one or several lines, whose items may be arrays of scalars themselves (one level:
 * `points = [[100, -300], "base:2"]`, the enemy routes, port_enemy_routes.h). Not supported, and refused with a message that names
 * the line: arrays of tables ([[x]]), inline tables ({ }), multi-line strings, dates, quoted keys, arrays nested deeper than one
 * level, nan and inf. A key set twice in one table is an error, as TOML says. Every file is read as UTF-8 (a BOM is skipped).
 *
 * Everything is returned as a flat list of entries in file order; the entry's `table` is the dotted header path ("" before
 * the first header) and `key` the dotted key, so `[monster.42]` + `trait.1.kind = 3` is table "monster.42", key "trait.1.kind".
 */
#ifndef PORT_TOML_H
#define PORT_TOML_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum PortTomlKind {
    PTOML_INT,
    PTOML_FLOAT,
    PTOML_STR,
    PTOML_BOOL,
    PTOML_ARRAY,
} PortTomlKind;

typedef struct PortTomlValue {
    PortTomlKind kind;
    int64_t i;                       /* PTOML_INT, PTOML_BOOL (0/1) */
    double f;                        /* PTOML_FLOAT */
    char* s;                         /* PTOML_STR: UTF-8, NUL-terminated (may hold an embedded NUL only if the file escaped it, which is refused) */
    struct PortTomlValue* items;     /* PTOML_ARRAY: scalars, or arrays of scalars (one level) */
    int n_items;
} PortTomlValue;

typedef struct PortTomlEntry {
    char* table;
    char* key;
    PortTomlValue value;
    int line;
} PortTomlEntry;

typedef struct PortToml {
    PortTomlEntry* entries;
    int n_entries;
    int cap_entries;
} PortToml;

/* Parses `n` bytes of `text`. Returns 1 and fills `out` (to be released with port_toml_free), or 0 with a one-line reason
 * in `err` ("line 12: ..."); `out` is then empty and needs no free. */
int port_toml_parse(const char* text, size_t n, PortToml* out, char* err, size_t err_size);
void port_toml_free(PortToml* t);

/* Reads a whole file (at most `max_bytes`) and parses it. Returns 0 with the reason in `err` when the file cannot be read. */
int port_toml_load_file(const char* path, size_t max_bytes, PortToml* out, char* err, size_t err_size);

#ifdef __cplusplus
}
#endif

#endif
