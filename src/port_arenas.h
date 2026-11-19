/*
 * New battle arenas on the PC (docs/new-arenas.md): the arena table entries a data mod adds.
 *
 * The game is sized for 20 arenas although only 0-18 can hold a battle: arena_def_get accepts 0-19, Model/BATTLE19.MRG is an empty
 * file and model.c has an offset table (21 zeros) for it, and arena 19's ArenaDef is all zeros (no scenery, no lights, no camera
 * position, so a battle in it hangs). An arena consists of its ArenaDef (scenery placements, lights, fog of the three times of day,
 * the battle camera), its scenery archive Model/BATTLEnn.MRG cut by g_arena_scene_offsets[nn], and the places in the code that test
 * the arena number (the God-summon arenas 14, 17 and 18, the terrain battle_enter sets for the Adept abilities, the sea-shore sound cues of arena 2).
 *
 * A `[new_arena.<id>]` entry defines the first two: id 19 takes over the retail game's empty arena, ids 20-49 are new. For a new id the
 * generated card_data.c asks port_new_arena_def past 19 (arena_def_get returns NULL there in the original), the generated model.c asks
 * port_arena_scene_offsets for the offset table (model.c's table has 20 rows), and the places that test an arena number (battle.c's
 * God-summon arenas, its terrain switch for the Adept abilities and the arena-2 sound cues; map.c's tests of a cell id: the spark emitters, the water
 * rings, the status window's terrain) ask port_arena_like, so the arena behaves there like the retail arena its `like` names.
 *
 * Ids: a terrain cell, a script's engagement byte and a duel's scene_arg are bytes; 20-49 are free in all of them (0x11 is read as 3,
 * 0x63 is the wall, 0xFF is the script's "the terrain's arena"), and 100 * id + piece, the retail arenas' model id numbering, stays
 * below the stages' 5000 for ids up to 49. Plain C.
 */
#ifndef PORT_ARENAS_H
#define PORT_ARENAS_H

#include <stddef.h>
#include <stdint.h>

#include "port_stages.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PORT_ARENA_NEW_FIRST 19 /* the ids a [new_arena.<id>] may define (19: the retail game's empty arena) */
#define PORT_ARENA_NEW_LAST 49
#define PORT_ARENA_DISC_COUNT 20 /* the disc's table: arena_def_get accepts 0..19 */
#define PORT_ARENA_IDS (PORT_ARENA_NEW_LAST + 1) /* arena ids the port knows: 0..PORT_ARENA_NEW_LAST */
#define PORT_ARENA_DONOR_LAST 18                 /* the retail arenas a new arena may start from (the ones that hold a battle) */
#define PORT_ARENA_PIECES 20                     /* scenery placements per arena (ArenaDef.place, model slots 0x14 + i) */

/* What a set of mods defines for one new arena (port_dataset_plan_arenas). */
typedef struct PortNewArenaPlan {
    int id;
    int donor;                               /* -1: an empty arena */
    int like;                                /* the retail arena it behaves like in the code's arena tests: `like`, else the donor, else 19 */
    int mod_pos;                             /* the mod that gave the last attribute */
    char mod_name[96];
    PortStagePiece piece[PORT_ARENA_PIECES];
    int piece_mod[PORT_ARENA_PIECES];        /* the mod that gave each piece */
    uint32_t offsets[PORT_ARENA_PIECES + 1]; /* the arena's offset table: piece i is [offsets[i], offsets[i + 1]) of Model/BATTLEnn.MRG */
} PortNewArenaPlan;

/* Back to the disc's state: arena 19's offset table as compiled (21 zeros), no new arena defined. Called by port_data_tables_reset,
 * after the arena table was copied from the disc and before any mod is installed. */
void port_arenas_reset(void);

/* Defines arena `p->id`: a copy of the donor's ArenaDef (or an empty arena), placements with their own model ids for the pieces it has,
 * and the offset table of p->offsets. The mod's member edits are applied after it. */
void port_arenas_define(const PortNewArenaPlan* p);

/* The memory a new arena's member edits write (the field tables of port_data_tables.c): its ArenaDef (19: the arena table's own
 * record). NULL when `id` is not a new arena id. */
void* port_arena_def(int id);

/* Is arena `id` defined by the installed mods ([new_arena.<id>])? */
int port_arena_defined(int id);

/* The retail arena the code's arena tests see for arena `id`: the `like` of a defined arena 19..49, else `id` itself (retail arenas,
 * undefined ids and map cell ids that are no arena, such as the wall 0x63). */
int port_arena_like(int id);

/* For arena_def_get (generated card_data.c) past the disc's 20: the ArenaDef of a defined new arena, NULL otherwise (as the original). */
const void* port_new_arena_def(int id);

/* For model_scene_load_done (generated model.c): the offset table of Model/BATTLEnn.MRG, model.c's own for 0..19, the port's for 20..49
 * (21 zeros while undefined), NULL past them. */
uint32_t* port_arena_scene_offsets(int index);

/* The model id of piece `piece` of arena `id`: 100 * arena + piece, the retail arenas' own numbering (arena 3's pieces are 300..319).
 * model_load_scene reloads the scenery only when an id differs from what the slots hold. */
int port_arena_piece_model_id(int id, int piece);

#ifdef __cplusplus
}
#endif

#endif
