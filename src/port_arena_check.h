/*
 * Arena values that hang or crash a battle, and the mod loader's refusal of them (port/docs/mods.md, "Arena values the mod loader
 * refuses").
 *
 * A battle's arena is an index into the arena table (ArenaDef[20]; arena_def_get in card_data.c returns NULL for 20 and more, and
 * battle_build_arena reads through it). At the battle's start battle_cam_setup puts the camera cursor on column 3 of row 1 (column 2 in
 * the God-summon arenas 14, 17 and 18) and steps it a random number of times along the row and across the rows; each step of
 * battle_cam_cursor_step (battle.c) loops until it lands on a position whose bit is set in the arena's masks, so a mask without a usable
 * bit hangs the game (retail arena 19, all masks 0). An arena number reaches the battle from four places a mod can change: the arena
 * table itself, the terrain grid of a map (map_terrain_at: the cell id under the engagement point is the arena, 0x11 is read as 3,
 * 0x63 is a wall no unit stands on), a mission script's engagement at a point (opcode 33, its byte 11; 0xFF = the terrain's), and the
 * card menu's debug duels (debug_duel.<set>.<n>.scene_arg, written to the battle's arena variable by debug_duel_setup).
 *
 * The rule: a value that differs from the disc's and would hang or crash a battle is refused. The disc's own values load back unchanged
 * (the debug-only map025 grid holds ids up to 235 and arena 19 keeps its zero masks); where the disc has nothing to compare with (a
 * new stage's terrain file, a new mission's script) every value must be usable. Plain C.
 */
#ifndef PORT_ARENA_CHECK_H
#define PORT_ARENA_CHECK_H

#include <stddef.h>
#include <stdint.h>

#include "port_arenas.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PORT_ARENA_COUNT 20         /* the disc's arena table: arena_def_get accepts 0..19 (the new arenas of mods follow, port_arenas.h) */
#define PORT_ARENA_MASKS 5          /* cursor_mask[0..2], cursor_mask_b, cursor_mask_c */
#define PORT_TERRAIN_CELLS 90       /* the id grid is 90 x 90 cells */
#define PORT_TERRAIN_IDS_OFF 0x8164u /* the id grid's first byte in a terrain file (after the 91 x 91 heights) */
#define PORT_TERRAIN_WALL 0x63      /* a wall cell: move_blocked keeps every unit's middle off it */
#define PORT_ENGAGE_OP 33           /* the script command "engagement at a point" */
#define PORT_ENGAGE_ARENA_OFF 11    /* its arena byte (CB_066c(0xB) in map.c); 0xFF = the terrain's */
#define PORT_ENGAGE_TERRAIN 0xFF

/* The column the battle camera's cursor starts on in `arena` (battle_cam_setup): 2 in arenas 14, 17 and 18, else 3. */
int port_arena_start_column(int arena);

/* 1 when battle_cam_cursor_step always ends in `arena` (for a new arena: the retail arena it behaves like, port_arena_like) with these masks (cursor_mask[0..2], _b, _c), else 0 and the reason. */
int port_arena_masks_ok(int arena, const uint16_t masks[PORT_ARENA_MASKS], char* why, size_t why_size);

/* The disc's masks of `arena` (the arena table read from the disc's main.dol); 0 when the table was not read or the arena does not
 * exist. */
int port_arena_disc_masks(int arena, uint16_t masks[PORT_ARENA_MASKS]);

/*
 * The arena table a check judges by (port/docs/new-arenas.md, "The effective table"): per arena id whether it exists and its masks.
 * While a mod is scanned it is that mod's own view (the disc's table with the mod's own arena edits: the masks it gives an arena, arena
 * 19 or a new arena it defines), so a mod that repairs arena 19 or adds an arena may name it in its own terrain, scripts and duels.
 * Otherwise it is the live table (the disc's with the installed mods' arenas).
 */
typedef struct PortArenaView {
    uint8_t exists[PORT_ARENA_IDS];
    uint8_t like[PORT_ARENA_IDS]; /* the retail arena whose camera start column applies (port_arena_like) */
    uint16_t masks[PORT_ARENA_IDS][PORT_ARENA_MASKS];
    /* 0, or k: the arena's entry comes from the k-th mod of the scanned mod's `requires` line (port/docs/new-arenas.md, "Arenas of
     * required mods"); a check that passes such an arena is recorded (port_arena_borrow_take) */
    uint8_t borrowed[PORT_ARENA_IDS];
} PortArenaView;

void port_arena_view_disc(PortArenaView* v);        /* the disc's own table (0 masks when it was not read) */
void port_arena_view_begin(const PortArenaView* v); /* judge by `v` until port_arena_view_end (a copy is kept) */
void port_arena_view_end(void);

/* Adds the arenas a mod takes from the mods it requires to its view `v`: every arena of `req` with a `borrowed` mark, unless the mod
 * itself has an entry for that arena (touch[a], may be NULL). */
void port_arena_view_borrow(PortArenaView* v, const uint8_t* touch, const PortArenaView* req);

/* The borrowed arenas (bit a: arena a) that checks passed since the last call (or port_arena_borrow_reset), judged by a view with
 * `borrowed` marks: what the entry just checked needs from the mods it requires. */
void port_arena_borrow_reset(void);
uint64_t port_arena_borrow_take(void);

/* A line added to the reason when an arena from 19 up is refused (the scanned mod's requires line, another mod that defines the arena);
 * the last hint a refusal used, or "" (cleared by port_arena_borrow_reset). */
void port_arena_hint_set(int arena, const char* text);
void port_arena_hints_clear(void);
const char* port_arena_last_hint(void);

/* An arena a battle can be fought in, judged by the view above (or the live table): an arena that exists (0..19, or a new arena that
 * is defined) and masks that let the camera's cursor search end. */
int port_arena_usable(int arena, char* why, size_t why_size);

/* A terrain id the map can hand to a battle: an id a battle can use as its arena (0x11 as 3), or the wall id. */
int port_arena_terrain_id_ok(int id, char* why, size_t why_size);

/* Checks a terrain file's id grid (`ids`, 90 x 90 bytes, row z then column x) against the rule above: `disc` is the disc's grid of the
 * same file, or NULL when the disc has none. Returns the number of refused cells; the first in *x, *z, *id with its reason. */
int port_arena_check_terrain(const uint8_t* ids, const uint8_t* disc, int* x, int* z, int* id, char* why, size_t why_size);

/* The disc's id grid of map<stage>_map_<stage>.dat (stage 0..29), or NULL when the disc has no such file. Read once, before any mod's
 * file can stand in for the disc's (port_arena_snapshot_disc_terrain is called by the mod loader's scan and install). */
const uint8_t* port_arena_disc_terrain(int stage);
void port_arena_snapshot_disc_terrain(void);

/* Checks a mission script (PORT_LSC_SIZE bytes, the disc's format): the engagement commands (opcode 33) whose arena byte is neither
 * 0xFF nor a usable arena. Returns how many; the first is described in `why` ("command 123 (offset 0x8E0): ..."). */
int port_arena_check_script(const uint8_t* lsc, size_t size, char* why, size_t why_size);

/* The arena of a data edit's target when it is one of an arena's cursor masks (index 0..4 into masks[] in *which), else -1. */
int port_arena_mask_target(const void* target, int* which);

/* After a set of mods is installed: an arena whose masks the mods together leave unusable (each mod alone passed its own check) gets
 * the disc's masks back, with a line in the log; arena 19 and the new arenas, whose disc masks cannot hold a battle, get `fallback[a]`
 * instead when `has[a]` (the masks of the last mod that gave the arena its camera, which passed that mod's own check). Returns the
 * arenas restored. */
int port_arena_fix_installed(const uint16_t (*fallback)[PORT_ARENA_MASKS], const uint8_t* has);

#ifdef __cplusplus
}
#endif

#endif
