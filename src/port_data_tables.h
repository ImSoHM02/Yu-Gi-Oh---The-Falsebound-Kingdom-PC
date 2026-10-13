/*
 * The game's static data tables as the port sees them, and typed edits to them (data mods, stage 2; port/docs/mods.md).
 *
 * The tables live in src/game/card_tables.c as const C data (monsters, marshals, skill cards, experience and growth, card
 * numbers, arenas, stages). The port builds that unit with the definitions renamed (port/CMakeLists.txt, `port_rom_*`) and
 * defines the names the game reads (`lbl_80175540`, ...) itself, as writable arrays that start as copies of the originals
 * (port_data_tables.c). The game code is untouched and reads the copies through the same symbols as before. A reset copies
 * the originals back, so a set of mods can be applied, replaced and removed while the game runs.
 *
 * An edit names a field by the member names of the decomp's types ("monster.42", "trait.1.kind = 3"). Checking an edit
 * (field exists, value has the right type and range, the element exists) is separate from applying it, so a mod's files are
 * checked when they are scanned and written only when the set is installed.
 *
 * Plain C; the field tables are in port_data_tables.c, one row per member.
 */
#ifndef PORT_DATA_TABLES_H
#define PORT_DATA_TABLES_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "port_toml.h"

#ifdef __cplusplus
extern "C" {
#endif

struct PortDataField;

typedef enum PortDataEditKind {
    PORT_EDIT_FIELD, /* a member of a table element */
    PORT_EDIT_TEXT,  /* a message of the text bank, by id */
    PORT_EDIT_EVENTS, /* a replacement block of event scripts (data/events.bin, port_events.h) */
} PortDataEditKind;

/* One checked, resolved change. For PORT_EDIT_FIELD `target` points into the writable table; the key names the member
 * ("monster.42.trait.1.kind") and is what decides whether two mods change the same thing. */
typedef struct PortDataEdit {
    PortDataEditKind kind;
    const struct PortDataField* field;
    void* target;      /* PORT_EDIT_FIELD: the leaf (plain member) or the struct that holds it (bit-field, virtual member) */
    int64_t ivalue;    /* integer value, or the message id of a text edit */
    double fvalue;     /* float value */
    char* text;        /* PORT_EDIT_TEXT: UTF-8 text, NULL when `codes` is used */
    uint16_t* codes;   /* PORT_EDIT_TEXT: raw glyph codes instead of text */
    int n_codes;
    int wide;          /* PORT_EDIT_TEXT: the text is converted with the full-width glyph set ([text.wide]) */
    uint8_t* blob;     /* PORT_EDIT_EVENTS: the file's bytes */
    size_t blob_size;
    char key[112];
    int line;          /* line in the source file */
    char file[48];     /* source file name inside the mod's data folder */
} PortDataEdit;

typedef struct PortDataEditList {
    PortDataEdit* v;
    int n, cap;
} PortDataEditList;

void port_data_edits_free(PortDataEditList* l);

/* ---- the tables --------------------------------------------------------------------------------------------------- */

/* Copies the originals into the writable tables the first time it is called (and applies the host-layout rebuild, below);
 * later calls do nothing. Call before the game reads any table. */
void port_data_tables_init(void);

/* Puts every table back to the original contents. */
void port_data_tables_reset(void);

/* The host-layout rebuild of card_tables.c is on unless PORT_TABLE_FIX=0 (A/B comparison). The decomp writes some members of
 * MonsterDef and SkillDef as the console's big-endian bytes (the special-attack effect module, the effect and passive values,
 * the trait values); on the host they would read byte-swapped. See port_data_tables.c, "Host layout". */
int port_data_tables_fix_enabled(void);

/* ---- checking and applying edits -------------------------------------------------------------------------------- */

/* The table names ("monster", "marshal", "skill", "growth", "exp", ...), for messages and documentation. */
int port_data_table_count(void);
const char* port_data_table_name(int index);

/* Resolves the entry `key = value` in the table section `[section]` (for example section "monster.42", key "trait.1.kind")
 * into one or more edits appended to `out` (an array value expands to one edit per element). Returns 1, or 0 and a one-line
 * reason in `err`. `section` "text" holds messages: key = message id (decimal or 0x..), value = string or glyph codes.
 * Nothing is written to the tables. */
int port_data_resolve(const char* section, const char* key, const PortTomlValue* value, PortDataEditList* out, char* err, size_t err_size);

/* Writes one edit to the tables (field edits) . Text edits go to port_text_set (text_host.c); the caller routes them. */
void port_data_apply_field(const PortDataEdit* e);

/* ---- dumping ---------------------------------------------------------------------------------------------------- */

/* Writes every table in the mod file format ("[monster.0]" sections), so that loading the output as a mod changes nothing.
 * `only` limits it to one table name (NULL = all). Returns the number of sections written. */
int port_data_dump(FILE* f, const char* only);

/* Reads one member by its path ("monster.42.base_hp") for the self test and tools. Returns 1 and the value, or 0. */
int port_data_get_int(const char* path, int64_t* value);

#ifdef __cplusplus
}
#endif

#endif
