/*
 * New monsters (mods, stage 3; port/docs/mods.md "Mods, stage 3", docs/new-monsters.md).
 *
 * The game keys every monster by an 8-bit id. Retail ids are 0..0xBA (0..0xB0 roster monsters, 0xB1..0xBA model-only entries).
 * On the PC build MONSTER_NONE is 0xFF (include/game/card.h), so ids 0xBB..0xFE (68) are free for monsters that data mods
 * define (`[new_monster.<key>]` in a mod's data/*.toml). This unit owns them:
 *
 *   - the table of defined ids (`port_mon_flags`, read by the game's MON_* tests in card.h);
 *   - a new monster's entries in the game's tables: its MonsterDef and card number (copied from a donor, then changed by the
 *     mod), its eight texts (messages after the retail text bank, first the donor's texts), and the donor whose sound bank,
 *     cue slot and basic-attack effect module it uses (MON_ART);
 *   - its own model and picture records when the mod provides them (virtual records of Model/MONSTER.MRG and Texture/PICTURE.MRG,
 *     served by the mod loader's record layer);
 *   - the save hooks of src/game/save.c (PC save version 2: the roster has room for every id, and a key table lets a load find
 *     each new monster again when the mods change; version 1 files of earlier PC builds are converted).
 */
#ifndef PORT_MONSTERS_H
#define PORT_MONSTERS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PORT_NEWMON_FIRST 0xBB /* MONSTER_COUNT: the first id a new monster can have */
#define PORT_NEWMON_LAST 0xFE  /* the last (0xFF is MONSTER_NONE on PC) */
#define PORT_NEWMON_MAX (PORT_NEWMON_LAST - PORT_NEWMON_FIRST + 1)
#define PORT_NEWMON_KEY_MAX 48 /* bytes of a key, with the terminating zero */
#define PORT_NEWMON_TEXTS 8    /* name, trait 0..2 names, special 1 and 2 names, special 1 and 2 descriptions */
#define PORT_NEWMON_DONOR_MAX 0xB0 /* donors are roster monsters */

/* Which text of a monster (the order of the messages a new monster gets after the retail bank). */
enum {
    PORT_MON_TEXT_NAME = 0,
    PORT_MON_TEXT_TRAIT0 = 1, /* 1..3 */
    PORT_MON_TEXT_SPECIAL1 = 4,
    PORT_MON_TEXT_SPECIAL2 = 5,
    PORT_MON_TEXT_SPECIAL1_DESC = 6,
    PORT_MON_TEXT_SPECIAL2_DESC = 7,
};

/* The basic-attack module table behind MON_FX_B (card.h): one byte per id, PORT_FX_B_DONOR = the art donor's module. */
#define PORT_FX_B_DONOR 0xFF
#define PORT_FX_B_MAX 0xBA /* the highest value a mod may set (B_MODULE.MRG has slots 0..182; 183..186 hold no module) */
extern unsigned char port_mon_fx_b_table[0x100];
int port_mon_fx_b(int id);

/* The retail message a text of retail monster `id` has (the game's formulas), -1 when the game has none for that id. */
int port_mon_retail_msg(int id, int which);

/* Is `key` a usable key (1 to 47 characters of A-Z a-z 0-9 _ -)? 0 and a reason otherwise. */
int port_monsters_key_ok(const char* key, char* why, size_t why_size);

/* Removes every new monster: their table entries, flags, art and records. The retail tables are left as they are. */
void port_monsters_reset(void);

/* Defines new monster `key` from `donor` (0..0xB0) at `want_id` (0xBB..0xFE) or at the lowest free id (want_id < 0): copies the
 * donor's MonsterDef, card number and texts, and uses its sound bank, cues and basic-attack module. Returns the id, or -1 and a
 * reason (no free id, the wanted id taken, the key defined twice). */
int port_monsters_define(const char* key, int donor, int want_id, const char* mod, char* why, size_t why_size);

/* The id of `key`, or -1. */
int port_monsters_find(const char* key);
/* Can a new monster have id `id` (a new id that is not reserved: port/docs/monster-limit.md 3.2)? How many such ids there are. */
int port_monsters_id_usable(int id);
int port_monsters_id_count(void);
/* The key and the donor of new monster `id`, NULL / -1 when `id` is not a defined new monster. */
const char* port_monsters_key(int id);
int port_monsters_donor(int id);
const char* port_monsters_mod(int id);
/* Defined new monsters. */
int port_monsters_count(void);

/* The message that holds text `which` of new monster `id` (after the retail text bank), -1 when `id` is not one. */
int port_monsters_text_msg(int id, int which);

/* Own model / picture: a per-monster file the mod loader serves (port_mods.h), or none. A new monster with its own model gets a card
 * number of its own (port_monsters_assign_cards) so that the game's lookup finds its id. */
void port_monsters_set_card(int id, int card);
/* Gives every new monster with its own model a card number of its own (the mod's, from `explicit_card`, when it is free; else the pool).
 * Called once the set's edits are applied. */
void port_monsters_assign_cards(int (*explicit_card)(void* user, const char* key), void* user);
int port_monsters_picture_own(int id);
void port_monsters_set_picture_own(int id, int own);
int port_monsters_model_own(int id);
/* The path at which the mod loader serves new monster `id`'s own model (picture = 0) or picture file; 0 when it does not fit `size`. */
int port_monsters_file_path(int id, int picture, char* out, size_t size);
void port_monsters_set_model_own(int id, int own);

/* 64-bit FNV-1a of a key (never 0), what a save stores. */
uint64_t port_monsters_key_hash(const char* key);

/* One line per defined new monster, for the log. */
void port_monsters_log(void);

/* After the set of new monsters changed while the game runs (the Mods tab's Apply now): the formations and rankings of the live game
 * data that name a new id nobody defines any more are emptied, as a load does (port_save_image_in), so no army slot is built for a
 * monster without a definition. Returns the number of entries emptied. */
int port_monsters_sanitize_game(void);

#ifdef __cplusplus
}
#endif

#endif
