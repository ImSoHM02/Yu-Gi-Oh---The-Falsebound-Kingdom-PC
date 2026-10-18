/*
 * The game's data tables and text from the disc image's own main.dol (port/docs/dol-data.md).
 *
 * The port compiles the static tables into the program (card_tables.c, card_data.c) and takes the text bank and the font from the
 * main.dol that was read when the program was configured (tools/extract_dol_data.py). An image changed by the toolkit's Text & Data
 * tab (or by any other editor of main.dol) would play with the built-in data on PC while the console plays the changes. So at start the
 * port reads the main.dol inside the opened disc image (Aurora's DVDGetDOLLocation) once:
 *
 *   - its SHA-1 is the retail one (1fad2150...): nothing is read, the built-in data is used (it is the same data);
 *   - else every table the toolkit can edit is read from it at its address, byte-swapped once into the game's host types (the same typed
 *     swap the built-in data had at build time), checked, and used as the original of that table; the text bank (its message start
 *     table and the glyph codes, whatever layout the editor wrote) and the font the same way. A table that fails its check stays the
 *     built-in one and the reason is logged and shown in the Developer tab.
 *
 * Order (port_data_tables.c, text_host.c): built-in < disc < data mods < cheats. The disc's tables become the originals that a reset
 * goes back to, so mods and cheats apply on top of them exactly as on top of the built-in ones.
 *
 * PORT_DOLDATA=build keeps the built-in data for the run (comparisons); it also keeps the configure-time cut-scenes (as PORT_EVENTS=build).
 *
 * Plain C.
 */
#ifndef PORT_DOL_DATA_H
#define PORT_DOL_DATA_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* SHA-1 of the retail main.dol (USA, GYFEA4). */
#define PORT_DOL_RETAIL_SHA1 "1fad2150196a99221f9f52bf748eb25b17076825"

typedef enum PortDolSource {
    PORT_DOL_NO_DISC,  /* no disc image was open (--dump-data without --disc, tools): the built-in data */
    PORT_DOL_FORCED,   /* PORT_DOLDATA=build: the built-in data */
    PORT_DOL_RETAIL,   /* the disc's main.dol is the retail one: the built-in data (identical) */
    PORT_DOL_CHANGED,  /* the disc's main.dol is changed: its tables (each one that passes its check) */
} PortDolSource;

/* The tables, in the order of the readout. */
typedef enum PortDolTable {
    PDT_MONSTER,
    PDT_CARD_NUMBER,
    PDT_MARSHAL,
    PDT_SKILL,
    PDT_GROWTH,
    PDT_EXP,
    PDT_MARSHAL_GROWTH,
    PDT_AFFINITY,
    PDT_AFFINITY_THRESHOLDS,
    PDT_ARENA,
    PDT_STAGE,
    PDT_MISSION,
    PDT_START_UNIT,
    PDT_DEBUG_DUEL,
    PDT_TEXT,
    PDT_FONT,
    PDT_COUNT
} PortDolTable;

typedef struct PortDolTableInfo {
    const char* name;   /* "monster", "text", ... (the data-mod table names where there is one) */
    const char* title;  /* "Monsters" */
    uint32_t addr;      /* GameCube address in main.dol */
    uint32_t size;      /* bytes read there */
    int from_disc;      /* 1: the game uses the disc's table */
    int changed;        /* from_disc and different from the built-in table */
    char why[200];      /* not from the disc although the disc is changed: the reason */
} PortDolTableInfo;

/* Reads the disc's main.dol once (the first call; later calls do nothing). Call after aurora_dvd_open and before the game reads any table
 * (port_data_tables_init does). */
void port_doldata_init(void);

PortDolSource port_doldata_source(void);
/* SHA-1 of the disc's main.dol as 40 hex digits ("" without a disc). */
const char* port_doldata_sha1(void);
const PortDolTableInfo* port_doldata_info(int table);
/* Number of tables taken from the disc, and of those that differ from the built-in data. */
int port_doldata_counts(int* changed);

/* The disc's table in host layout (the game's type; MissionDef[53] for missions, the three stories one after the other; u16[0xBC] for the
 * card numbers), or NULL: use the built-in table. */
const void* port_doldata_table(int table);
/* The disc's text bank in host order (4,791 message starts in u16 units, 179,360 glyph codes), or 0: use the built-in bank. */
int port_doldata_text(const uint32_t** index, const uint16_t** blob);
/* The disc's font (the big-endian TPL run of 0x10084 bytes at 0x80148EBC), or NULL: the built-in font. */
uint8_t* port_doldata_font(void);

/* ---- for the self test and tools ----------------------------------------------------------------------------------------------- */

/* Loads from a given main.dol as if it were the disc's (force = 1: also when it is the retail one, to check the decoders). Returns the
 * number of tables taken from it. port_doldata_unload goes back to the built-in data. Callers reset the tables afterwards
 * (port_data_tables_reset, port_text_reset). */
int port_doldata_load(const uint8_t* dol, size_t size, int force);
void port_doldata_unload(void);
/* Reads the disc's main.dol again, as at start (the self test goes back to the real state with it). */
void port_doldata_reinit(void);

/* Decodes and checks one table of a main.dol into `out` (host layout, port_doldata_table_size bytes). Returns 1, or 0 and the reason. */
size_t port_doldata_table_size(int table);
int port_doldata_decode(int table, const uint8_t* dol, size_t size, void* out, char* why, size_t why_size);

/* The bytes of a main.dol at a GameCube address, or NULL when no section holds all of them. */
const uint8_t* port_dol_at(const uint8_t* dol, size_t size, uint32_t addr, uint32_t len);

/* SHA-1 of `n` bytes as 40 hex digits plus NUL. */
void port_sha1_hex(const uint8_t* data, size_t n, char out[41]);

#ifdef __cplusplus
}
#endif

#endif
