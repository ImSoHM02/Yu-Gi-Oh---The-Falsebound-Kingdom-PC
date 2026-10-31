/*
 * The game's static data tables as the port sees them, and typed edits to them (data mods, stage 2; port/docs/mods.md).
 *
 * On the console the tables are const data of main.dol (src/game/card_tables.c and card_data_missions.inc in the decomp:
 * monsters, marshals, skill cards, experience and growth, card numbers, arenas, stages, missions, start units, debug duels). The
 * PC build compiles neither: it defines the names the game reads (`monster_defs`, ...) itself, as writable arrays that start as
 * copies of the tables of the disc image's main.dol (port_dol_data.h, read at start). The game code is untouched and reads the
 * copies through the same symbols as before. A reset copies the originals back, so a set of mods can be applied, replaced and
 * removed while the game runs.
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
    PORT_EDIT_NEWMON, /* an attribute of a new monster (mods stage 3): its donor, id, model or picture file (`mon_attr`) */
    PORT_EDIT_SKIN,   /* an attribute of an effect skin (mods stage 3b, port_fx_skin.h): `skin`, `skin_attr`, `skin_index` */
    PORT_EDIT_SKINREF, /* a monster's skin (mods stage 3b): monster `ivalue` (or new monster `mon_key`) uses skin `text` ("" = none) */
    PORT_EDIT_MISSION, /* an attribute of a new mission (port_missions.h): `ivalue` = story * 256 + mission, `mission_attr` which one: its
                          script (`text` its host path after the scan's check, port_mods_data.c, and `mission_key` the default key), its
                          key (`text`), or a member of one of its own hub icons (`mission_icon`, the value in `mission_value`) */
    PORT_EDIT_NEWSTAGE, /* an attribute of a new map stage (port_stages.h): stage `stage_id`, its donor or scenery piece `stage_piece` */
    PORT_EDIT_NEWARENA, /* an attribute of a new battle arena (port_arenas.h): arena `arena_id`, its donor or scenery piece `arena_piece` */
    PORT_EDIT_PROPS,    /* a member of a place's props (port_props.h): place `props_battle`/`props_id`, prop or group `props_index`, `props_attr` */
    PORT_EDIT_ROUTE,    /* an attribute of an enemy unit's route (port_enemy_routes.h): `route_mission`, `route_unit`, `route_index`, `route_attr` */
} PortDataEditKind;

/* Attributes of a new mission (PORT_EDIT_MISSION). The icon members keep the value in `mission_value`. */
enum {
    PORT_MISSION_ATTR_SCRIPT,     /* text: host path of the script; mission_key: "<mod folder>/<script path>", the default key */
    PORT_MISSION_ATTR_KEY,        /* text: the mission's key */
    PORT_MISSION_ATTR_ICON_X,     /* hub icon `mission_icon` (20..31): x on the 640 x 480 hub picture */
    PORT_MISSION_ATTR_ICON_Y,
    PORT_MISSION_ATTR_ICON_IMAGE, /* the icon's picture, 1..19 */
};

/* Attributes of a new stage (PORT_EDIT_NEWSTAGE). */
enum {
    PORT_NEWSTAGE_ATTR_DONOR,   /* ivalue: the retail stage it starts as a copy of */
    PORT_NEWSTAGE_ATTR_SCENERY, /* text: host path of the piece's HSD archive (ivalue = its size), or a reference "local:S:P" / "battle:A:P" */
    PORT_NEWSTAGE_ATTR_VANILLA, /* ivalue: the retail stage (0..22) it starts as, by reference (port/docs/vanilla-ground.md) */
    PORT_NEWSTAGE_ATTR_CELLS,   /* blob: PortTerrainPatch[ivalue], cell ids (terrain.cells) */
    PORT_NEWSTAGE_ATTR_HEIGHTS, /* blob: PortTerrainPatch[ivalue], grid point heights (terrain.heights) */
};

/* Attributes of a new arena (PORT_EDIT_NEWARENA). */
enum {
    PORT_NEWARENA_ATTR_DONOR,   /* ivalue: the retail arena it starts as a copy of */
    PORT_NEWARENA_ATTR_SCENERY, /* text: host path of the piece's HSD archive (ivalue = its size), or a reference "battle:A:P" / "local:S:P" */
    PORT_NEWARENA_ATTR_LIKE,    /* ivalue: the retail arena (0..19) it behaves like in the code's arena tests (port_arena_like) */
};

/* Attributes of a new monster (PORT_EDIT_NEWMON). */
enum {
    PORT_NEWMON_ATTR_DONOR, /* ivalue: the donor id (required) */
    PORT_NEWMON_ATTR_ID,    /* ivalue: the id wanted (0xBB..0xFE) */
    PORT_NEWMON_ATTR_MODEL, /* text: host path of the model record (an HSD archive) */
    PORT_NEWMON_ATTR_PICTURE, /* text: host path of the picture record (a 96x96 TPL) */
};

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
    /* New monsters (mods stage 3): the key of the monster this edit belongs to, "" for the retail tables. A field edit's target then
     * points into a scratch MonsterDef (or card number 0) and is moved onto the monster's id when the set is installed; a text edit's
     * ivalue is unused and mon_text says which of the monster's texts it is (PORT_MON_TEXT_*). */
    char mon_key[48];
    int mon_attr;
    int mon_text;
    /* Effect skins (mods stage 3b): the skin's name, which attribute (PORT_SKIN_ATTR_*) and the texture number. A texture's `text` is the
     * picture's host path and `blob` its pixels as a GX RGBA8 texture (encoded when the mod is scanned), `ivalue` = width << 16 | height;
     * a tint's `ivalue` = r << 24 | g << 16 | b << 8 | a; a hue's `fvalue` the degrees; a flag's `ivalue` 0 or 1. */
    char skin[48];
    int skin_attr;
    int skin_index;
    /* New stages (port_stages.h): the stage id, the attribute (PORT_NEWSTAGE_ATTR_*) and the scenery piece (0..19); stage_id is 0 for
     * every other edit (new stage ids start at 23). A member edit of a new stage is a plain PORT_EDIT_FIELD into the stage's memory. */
    int stage_id;
    int stage_attr;
    int stage_piece;
    /* New arenas (port_arenas.h): the arena id, the attribute (PORT_NEWARENA_ATTR_*) and the scenery piece (0..19); arena_id is 0 for
     * every other edit (new arena ids start at 19). A member edit of a new arena is a plain PORT_EDIT_FIELD into the arena's memory. */
    int arena_id;
    int arena_attr;
    int arena_piece;
    /* New missions (port_missions.h): the attribute (PORT_MISSION_ATTR_*), the hub icon (20..31) and its value, and the default key of a
     * script edit (set when the mod is scanned). */
    int mission_attr;
    int mission_icon;
    int mission_value;
    char mission_key[112];
    /* Enemy routes (port_enemy_routes.h): the mission as the section names it ("y05", or a new mission's key, lower case), the enemy unit
     * (0..7), the route (0..7) and the attribute (PORT_ROUTE_ATTR_*); the points are in `blob` (PortRoutePoint[], `ivalue` of them), a
     * weight or an `after` rule in `ivalue`. */
    char route_mission[48];
    int route_unit;
    int route_index;
    int route_attr;
    /* The arenas (bit a: arena a) the entry names that come from mods its mod requires (port/docs/new-arenas.md, "Arenas of required
     * mods"): the edit is left out when such a mod is disabled. Set when the mod is scanned. */
    uint64_t arena_borrow;
    /* Props (port_props.h): the place (props_battle 1 = arena, 0 = stage; props_id), the prop or group index, the attribute
     * (PORT_PROPS_ATTR_*) and a vector value (pos, rot, scale; show as 0/1). The key carries the mod's position once the set holds it,
     * so the props of several mods add up instead of replacing each other. */
    int props_battle;
    int props_id;
    int props_index;
    int props_attr;
    float props_vec[3];
    int line;          /* line in the source file */
    char file[48];     /* source file name inside the mod's data folder */
} PortDataEdit;

typedef struct PortDataEditList {
    PortDataEdit* v;
    int n, cap;
} PortDataEditList;

void port_data_edits_free(PortDataEditList* l);

/* ---- the tables --------------------------------------------------------------------------------------------------- */

/* Reads the disc's main.dol (port_doldata_init) and copies its tables into the writable tables the first time it is called; later
 * calls do nothing. Call before the game reads any table (after the disc image is open). */
void port_data_tables_init(void);

/* Puts every table back to the original contents: the disc's tables (port_dol_data.h); zeros when the disc's main.dol was not read. */
void port_data_tables_reset(void);

/* The writable arena table (ArenaDef[ARENA_DEF_COUNT]). The game's headers declare `arena_defs` const, and a store through a cast of that
 * declaration may be dropped by the compiler (clang treats the object as constant), so port code that writes or re-reads it uses this. */
void* port_data_arena_defs(void);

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

/* The same for a field edit of new monster `id` (an edit with mon_key set): its target is moved from the scratch onto the id. */
void port_data_apply_newmon_field(const PortDataEdit* e, int id);

/* ---- dumping ---------------------------------------------------------------------------------------------------- */

/* Writes every table in the mod file format ("[monster.0]" sections), so that loading the output as a mod changes nothing.
 * `only` limits it to one table name (NULL = all). Returns the number of sections written. */
int port_data_dump(FILE* f, const char* only);
/* The members of one mission (a new mission's too) and of a new stage (its base rows as base.<n>.*, then its StageDef), as dump_struct
 * writes a table element: for --dump-data's file of what the installed mods add. */
void port_data_dump_mission(FILE* f, int story, int mission);
void port_data_dump_new_stage(FILE* f, int id);
void port_data_dump_new_arena(FILE* f, int id); /* the members of a new arena ([new_arena.<id>], port_arenas.h) */

/* Reads one member by its path ("monster.42.base_hp") for the self test and tools. Returns 1 and the value, or 0. */
int port_data_get_int(const char* path, int64_t* value);

#ifdef __cplusplus
}
#endif

#endif
