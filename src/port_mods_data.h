/*
 * Data mods, stage 2: the `data/` folder of a mod (port/docs/mods.md, "Stage 2"). Plain C.
 *
 *   mods/<ModName>/data/<name>.toml   typed edits to the game's data tables and text bank, one or more files (read in
 *                                     alphabetical order)
 *   mods/<ModName>/data/events.bin    a replacement block of event scripts (port_events.h)
 *
 * A file is checked when the mod is scanned: syntax, table and member names, value types and ranges, text characters. What
 * passes becomes a list of resolved edits (port_data_tables.h); what does not is refused with its file and line. The edits of
 * the enabled mods are merged in load order (a later mod wins where two change the same member, every such place is a
 * conflict) into a data set, and installing a set puts the tables and the text bank back to the originals and applies it.
 */
#ifndef PORT_MODS_DATA_H
#define PORT_MODS_DATA_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct PortModData PortModData;
typedef struct PortDataSet PortDataSet;

/* Receives the scan's notes (level 0), warnings (1) and refusals (2) for the mod's message list. */
typedef void (*PortModDataMsgFn)(void* user, int level, const char* text);

struct PortArenaView;

/* Reads `<mod_dir>/data`. NULL when the mod has no data folder. Never fails otherwise: problems go to `msg`. `req` (may be NULL): the
 * arenas the mod takes from the mods it requires (the entries with a `borrowed` mark, port_arena_check.h), judged with its own. */
PortModData* port_moddata_scan(const char* mod_dir, const struct PortArenaView* req, PortModDataMsgFn msg, void* user);
void port_moddata_free(PortModData* d);

/* Edits that passed the checks, split into table members and text messages. */
void port_moddata_counts(const PortModData* d, int* field_edits, int* text_edits);

/* Builds a data set from checked edits (no files are read): the self test and tools use this to install edits directly. */
PortDataSet* port_dataset_new(void);
void port_dataset_free(PortDataSet* s);

/* Adds one mod's edits at load-order position `mod_pos`. Where an edit has the same key as one already in the set, the new one
 * replaces it; `conflict` gets one line for it (also when the same mod sets a member twice). */
typedef void (*PortDataConflictFn)(void* user, const char* line);
void port_dataset_add_mod(PortDataSet* s, const PortModData* d, const char* mod_name, int mod_pos, PortDataConflictFn conflict, void* user);
/* The same, leaving out the edits that name an arena of `drop_arenas` (bit a: arena a) taken from a required mod that is not loaded. */
void port_dataset_add_mod_ex(PortDataSet* s, const PortModData* d, const char* mod_name, int mod_pos, uint64_t drop_arenas, PortDataConflictFn conflict,
                             void* user);
/* The mod's edits that name an arena of `arenas` taken from a required mod: calls `fn` with each one's place ("data/x.toml line 3:
 * debug_duel.0.0.scene_arg") and the arenas it names among them. Returns how many. */
typedef void (*PortModDataBorrowFn)(void* user, const char* where, uint64_t arenas);
int port_moddata_borrowing(const PortModData* d, uint64_t arenas, PortModDataBorrowFn fn, void* user);

/* Winning edits of mod position `mod_pos`. */
int port_dataset_wins(const PortDataSet* s, int mod_pos);
void port_dataset_counts(const PortDataSet* s, int* field_edits, int* text_edits);

/* Calls `fn` for every edit of the set whose kind is `kind` (PortDataEditKind), with the mod that gave it (the enemy routes' plan). */
struct PortDataEdit;
typedef void (*PortDataEachFn)(void* user, const struct PortDataEdit* e, int mod_pos, const char* mod_name);
void port_dataset_each(const PortDataSet* s, int kind, PortDataEachFn fn, void* user);
/* The value of the set's table member edit `key` ("mission.0.22.stage"): 1 and *value, or 0 when no mod of the set sets it. */
int port_dataset_find_int(const PortDataSet* s, const char* key, int64_t* value);

/* Makes `s` (NULL = the originals) the live data: tables and text bank back to the originals, then the set applied. Main thread.
 * Objects the game already built from the old data (a roster, a loaded scene) keep what they copied. */
void port_dataset_install(const PortDataSet* s);

/* Writes every table and the text bank to <dir>/<table>.toml and <dir>/text.toml in the mod file format (the original game data, the
 * starting point of a data mod). Returns the number of files, or -1. */
int port_moddata_dump_dir(const char* dir);
/* Writes <dir>/new_content.toml: the new missions (key, title, table members, own hub icons) and new stages (base names, bases,
 * StageDef) of the installed set, and each mod's block of own lines. Returns 1, or -1. */
int port_moddata_dump_new(const char* dir);

/* Does the live data hold an edit with this key ("monster.42.base_hp", "text.188")? For the self test. */
int port_dataset_live_has(const char* key);

/*
 * New monsters (mods stage 3): the ids the set's `[new_monster.<key>]` definitions get, decided once per set: the keys with a fixed `id`
 * first (in set order: load order, then file and entry order), then the others at the lowest free id. A key with no donor, or whose
 * fixed id is taken, is not added (a line to `msg`). Installing the set defines the monsters at these ids; the mod loader serves their
 * own model and picture files as records of Model/MONSTER.MRG (index = id) and Texture/PICTURE.MRG (index = id + 1).
 */
typedef struct PortNewMonPlan {
    char key[48];
    int id;
    int donor;
    int mod_pos;
    char mod_name[96];
    const char* model;   /* host path of the own model record, or NULL */
    uint64_t model_size;
    const char* picture; /* host path of the own picture record, or NULL */
    uint64_t picture_size;
} PortNewMonPlan;

typedef void (*PortDataNoteFn)(void* user, const char* line);
int port_dataset_plan_monsters(PortDataSet* s, PortDataNoteFn msg, void* user);
int port_dataset_monster_count(const PortDataSet* s);
const PortNewMonPlan* port_dataset_monster(const PortDataSet* s, int i);
/* The card number a mod gives new monster `key` (its `card_number` member), -1 when none. */
int port_dataset_monster_card(const PortDataSet* s, const char* key);

/*
 * New missions (port/docs/new-missions.md): `[mission.<story>.<n>]` with `script = "<file>"` for n = the story's retail count and up. A story
 * gets the new missions that follow its last retail one without a gap: the first n without a script ends the list, and a script after
 * that gap is not used (a line to `msg`). The mod loader serves each script at port_mission_new_script_path; installing the set raises the
 * story's mission count. Returns the number of new missions of `story`; the k-th one's (0-based) file through port_dataset_mission_script.
 */
int port_dataset_plan_missions(const PortDataSet* s, int story, PortDataNoteFn msg, void* user);
int port_dataset_mission_script(const PortDataSet* s, int story, int k, const char** host, uint64_t* size, int* mod_pos);
/* The key of new mission k of `story` (its `key`, from the mod whose script it uses, or "<mod folder>/<script path>"), "" when none; all
 * 16 key hashes of the story (0 past its new missions), returning the count, for the Mods tab's Apply check. */
const char* port_dataset_mission_key(const PortDataSet* s, int story, int k);
int port_dataset_mission_keys(const PortDataSet* s, int story, uint64_t keys[16]);

/*
 * The mods' own lines (port/docs/new-missions.md, "Text renumbering"): each mod's [text] ids 0x4000..0x7FFF get a block of their own when
 * the mod is added to the set (in load order; the first mod keeps its ids). port_dataset_text_map gives the message a local id `id` of the
 * mod at `mod_pos` is now (ids outside 0x4000..0x7FFF are returned as they are; a local id the mod does not fill gives 1, the space
 * message); port_dataset_rewrite_script rewrites a mission script of that mod (PORT_LSC_SIZE bytes, the disc's byte order) in place: the
 * header's win_msg/lose_msg and opcode 22's message id. Returns the number of ids changed.
 */
int port_dataset_text_map(const PortDataSet* s, int mod_pos, int id);
int port_dataset_rewrite_script(const PortDataSet* s, int mod_pos, uint8_t* lsc, size_t size);

/*
 * New stages (port_stages.h): what the set's `[new_stage.<id>]` entries define, per stage id (the donor, the scenery pieces and the offset
 * table they make). Installing the set defines the stages; the mod loader serves the pieces as records of Model/LOCALnn.MRG at those
 * offsets (a mod's file, or the bytes of the disc archive a reference names).
 */
struct PortNewStagePlan;
int port_dataset_plan_stages(PortDataSet* s, PortDataNoteFn msg, void* user);
int port_dataset_stage_count(const PortDataSet* s);
const struct PortNewStagePlan* port_dataset_stage(const PortDataSet* s, int i);

/* New arenas (port_arenas.h): the same for the set's `[new_arena.<id>]` entries; the pieces are served as records of
 * Model/BATTLEnn.MRG. */
struct PortNewArenaPlan;
int port_dataset_plan_arenas(PortDataSet* s, PortDataNoteFn msg, void* user);
int port_dataset_arena_count(const PortDataSet* s);
const struct PortNewArenaPlan* port_dataset_arena(const PortDataSet* s, int i);

/* The mod's own view of the arena table (port_arena_check.h): the disc's with the mod's own arena entries; NULL for no data. */
const struct PortArenaView* port_moddata_arena_view(const PortModData* d);
/* What the mod's files are judged by when it is scanned: its own view with the arenas of the mods it requires; NULL for no data. */
const struct PortArenaView* port_moddata_judge_view(const PortModData* d);
/* The mod's own view from its arena entries alone ([arena.N] and [new_arena.N] in any data file; nothing reported), and touch[a] = 1
 * where the mod has an entry for arena a (19 and up): what a mod that requires it may take. 0 (and the disc's view) without data. */
int port_moddata_arena_prepass(const char* mod_dir, struct PortArenaView* v, uint8_t touch[]);
/* The arenas the set's mods make usable over the disc's (each mod's own view), for the resolve's checks; NULL when no mod has data. */
const struct PortArenaView* port_dataset_arena_view(const PortDataSet* s);

/* Props (port_props.h): the set's edits one by one (with the mod that gave each), and the plan made at the resolve. */
struct PortDataEdit;
#ifndef PORT_PROPS_PLAN_DEFINED
#define PORT_PROPS_PLAN_DEFINED
typedef struct PortPropsPlan PortPropsPlan;
#endif
int port_dataset_edit_count(const PortDataSet* s);
const struct PortDataEdit* port_dataset_edit(const PortDataSet* s, int i, int* mod_pos, const char** mod_name);
void port_dataset_set_props(PortDataSet* s, PortPropsPlan* p); /* the set owns the plan (freed with it) */
PortPropsPlan* port_dataset_props(const PortDataSet* s);

#ifdef __cplusplus
}
#endif

#endif
