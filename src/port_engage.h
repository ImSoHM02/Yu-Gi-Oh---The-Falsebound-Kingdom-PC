/*
 * The arena of a battle on a cell that has none (lane WALLFIGHT, port/docs/new-maps.md "Walls and the battle's arena").
 *
 * When two moving units touch (map_unit_check_contact, map.c), the battle point is the midpoint between them and its cell id is the
 * battle's arena (map_terrain_at). Both units stand on open ground (the movement code keeps every unit's middle off the wall id 0x63),
 * but the point between them can be a wall cell: across the corner of a corridor on the retail maps 016 and 017, or across a wall two
 * cells thick on a mod's stage. The original then hands arena 0x63 to the battle, arena_def_get returns NULL and battle_build_arena reads
 * through it (handbook 7.1). On the PC:
 *   - port_engage_arena: a midpoint whose cell cannot hold a battle takes the nearest cell that can along the line between the two units
 *     (one-unit steps from the midpoint, the player unit's side first at equal distance); a midpoint on a usable cell is left alone, so
 *     every battle the original can fight keeps its arena;
 *   - port_battle_arena_guard: battle_enter's last line of defence: an arena with no ArenaDef (arena_def_get NULL) is replaced by
 *     arena 0 (or the first usable one) with a log line. Retail arena 19 has an ArenaDef and keeps hanging the camera search, as on the
 *     console (known-issues.md K5: left as the game's own).
 * Hooks in the generated map.c and battle.c (port/tools/gen_pc_sources.py). Plain C.
 */
#ifndef PORT_ENGAGE_H
#define PORT_ENGAGE_H

#ifdef __cplusplus
extern "C" {
#endif

/* A cell id a battle can be fought in: not the wall, and an arena the live table holds with masks that let the camera's search end
 * (port_arena_usable). `id` is what map_terrain_at returns (cell 0x11 already reads as 3). */
int port_engage_id_ok(int id);

/* The rule on its own, for the self test: the cell id under (x, z) comes from `cell`. Starts at the midpoint of a (the player unit) and
 * b (the enemy); returns the first id port_engage_id_ok accepts and its point in *px, *pz, or -1 when no point of the segment has one. */
typedef int (*PortEngageCellFn)(float x, float z, void* user);
int port_engage_pick(float ax, float az, float bx, float bz, PortEngageCellFn cell, void* user, float* px, float* pz);

/* The hook of map_unit_check_contact's midpoint branch: `arena` is map_terrain_at(midpoint), a and b the units' positions (x, y, z). */
int port_engage_arena(int arena, const float* a, const float* b);

/* The hook at the top of battle_enter: the arena the battle is really fought in. */
int port_battle_arena_guard(int arena);

#ifdef __cplusplus
}
#endif

#endif
