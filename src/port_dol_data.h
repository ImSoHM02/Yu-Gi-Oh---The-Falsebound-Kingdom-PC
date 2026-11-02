/*
 * The game's data tables and text from the disc image's own main.dol (docs/dol-data.md).
 *
 * The executable carries no game data (release blocker R1, docs/release-checklist.md): the decomp's card_tables.c and the mission
 * tables of card_data.c are not compiled on the PC, and the build reads no main.dol. At start the port reads the main.dol inside the
 * opened disc image (Aurora's DVDGetDOLLocation) once, retail or changed (an image written by the toolkit's Text & Data tab, its .fkp
 * patch, or any other editor): every table is read at its GameCube address, turned into the game's host type (big-endian members
 * swapped, bit-fields from the top of their byte or halfword as CodeWarrior allocates them; texts and the font stay what the game
 * expects), checked, and used as the original of that table. The text bank (its message start table and the glyph codes, whatever
 * layout the editor wrote), the font and the skill card names the same way; the cut-scenes through port_events.h.
 *
 * There is no fallback: a table that fails its check stops the start (port_doldata_start_check, pc_main.c), with the table and the
 * reason in the message.
 *
 * Order (port_data_tables.c, text_host.c): disc < data mods < cheats. The disc's tables are the originals that a reset goes back to.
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
    PORT_DOL_NO_DISC,  /* no main.dol was read yet (no disc image open): no game data */
    PORT_DOL_RETAIL,   /* the disc's main.dol is the retail one */
    PORT_DOL_CHANGED,  /* the disc's main.dol is another one (an edited image) */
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
    PDT_SKILL_NAMES,
    PDT_COUNT
} PortDolTable;

/* The skill card names (skill_dev_names, read through its pointer table): one NUL-padded field of this size per card. */
#define PORT_SKILL_NAME_SIZE 48

typedef struct PortDolTableInfo {
    const char* name;   /* "monster", "text", ... (the data-mod table names where there is one) */
    const char* title;  /* "Monsters" */
    uint32_t addr;      /* GameCube address in main.dol */
    uint32_t size;      /* bytes read there */
    int from_disc;      /* 1: decoded and checked (the game uses it) */
    int changed;        /* from_disc and its bytes in main.dol differ from the retail game's */
    char why[200];      /* not from_disc: the reason */
} PortDolTableInfo;

/* Reads the disc's main.dol once (the first call; later calls do nothing). Call after aurora_dvd_open and before the game reads any table
 * (port_data_tables_init does). */
void port_doldata_init(void);

/* The start check (pc_main.c, after the disc image is open): reads the disc's main.dol (port_doldata_init) and the cut-scenes
 * (port_events_init). Returns 1 when every table decoded and passed its check; else 0 and a message for the player that names the first
 * table that failed and why (and how many others failed). */
int port_doldata_start_check(char* msg, size_t msg_size);

PortDolSource port_doldata_source(void);
/* SHA-1 of the disc's main.dol as 40 hex digits ("" without a disc). */
const char* port_doldata_sha1(void);
const PortDolTableInfo* port_doldata_info(int table);
/* Number of tables taken from the disc, and of those that differ from the retail game's. */
int port_doldata_counts(int* changed);

/* The disc's table in host layout (the game's type; for missions MissionDef[53], the three stories one after the other, followed by the
 * three mission counts; u16[0xBC] for the card numbers; char[SKILL_COUNT][PORT_SKILL_NAME_SIZE] for the skill card names), or NULL when
 * it was not read. */
const void* port_doldata_table(int table);
/* The disc's text bank in host order (4,791 message starts in u16 units, 179,360 glyph codes), or 0. */
int port_doldata_text(const uint32_t** index, const uint16_t** blob);
/* The disc's font (the big-endian TPL run of 0x10084 bytes at 0x80148EBC), or NULL. */
uint8_t* port_doldata_font(void);

/* ---- for the self test and tools ----------------------------------------------------------------------------------------------- */

/* Loads from a given main.dol as if it were the disc's. Returns the number of tables taken from it. Callers reset the tables afterwards
 * (port_data_tables_reset, port_text_reset); port_doldata_reinit goes back to the disc's main.dol. */
int port_doldata_load(const uint8_t* dol, size_t size);
/* Reads the disc's main.dol again, as at start (the self test goes back to the real state with it). */
void port_doldata_reinit(void);

/* Decodes and checks one table of a main.dol into `out` (host layout, port_doldata_table_size bytes). Returns 1, or 0 and the reason. */
size_t port_doldata_table_size(int table);
int port_doldata_decode(int table, const uint8_t* dol, size_t size, void* out, char* why, size_t why_size);
/* SHA-1 of the bytes of one table as they are in a main.dol (the ranges the decoder reads), "" when they are not there; and the retail
 * game's (what `changed` compares with). */
void port_doldata_raw_sha1(int table, const uint8_t* dol, size_t size, char out[41]);
const char* port_doldata_retail_sha1(int table);
/* The same bytes' SHA-256 (64 hex digits; the versus manifest's table lines, port_manifest.h). */
void port_doldata_raw_sha256(int table, const uint8_t* dol, size_t size, char out[65]);

/* The bytes of a main.dol at a GameCube address, or NULL when no section holds all of them. */
const uint8_t* port_dol_at(const uint8_t* dol, size_t size, uint32_t addr, uint32_t len);

/* SHA-1 of `n` bytes as 40 hex digits plus NUL. */
void port_sha1_hex(const uint8_t* data, size_t n, char out[41]);

/* The same in pieces (the whole-disc check of port_disc.c hashes 1.4 GB as it reads it). */
typedef struct PortSha1 {
    uint32_t h[5];
    uint64_t total;
    uint8_t buf[64];
    size_t used;
} PortSha1;
void port_sha1_init(PortSha1* c);
void port_sha1_update(PortSha1* c, const uint8_t* data, size_t n);
void port_sha1_final(PortSha1* c, char out[41]);

#ifdef __cplusplus
}
#endif

#endif
