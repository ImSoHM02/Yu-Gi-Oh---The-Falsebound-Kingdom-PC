/*
 * The arena of a battle on a cell that has none (port_engage.h, port/docs/new-maps.md "Walls and the battle's arena").
 */
#include "port_engage.h"

#include <math.h>
#include <stdio.h>

#include <game/card_data.h>
#include <game/map.h>

#include "port_arena_check.h"

int port_engage_id_ok(int id)
{
    char why[300];

    return id != PORT_TERRAIN_WALL && port_arena_usable(id, why, sizeof(why));
}

int port_engage_pick(float ax, float az, float bx, float bz, PortEngageCellFn cell, void* user, float* px, float* pz)
{
    /* the midpoint as vec_midpoint (hud.c) computes it: a + (b - a) / 2 */
    float mx = ax + (bx - ax) / 2.0f;
    float mz = az + (bz - az) / 2.0f;
    float half = sqrtf((bx - ax) * (bx - ax) + (bz - az) * (bz - az)) / 2.0f;
    int n = (int)ceilf(half);
    int k, side, id;

    id = cell(mx, mz, user);
    if (port_engage_id_ok(id)) {
        *px = mx;
        *pz = mz;
        return id;
    }
    if (n < 1) {
        n = 1;
    }
    /* steps of at most one unit (a cell is 32) from the midpoint toward each unit; at equal distance the player unit's side first,
     * as the original falls back to the player unit's own cell when that unit stands still */
    for (k = 1; k <= n; k++) {
        float f = (float)k / (float)n;

        for (side = 0; side < 2; side++) {
            float ex = side == 0 ? ax : bx;
            float ez = side == 0 ? az : bz;
            float x = mx + (ex - mx) * f;
            float z = mz + (ez - mz) * f;

            id = cell(x, z, user);
            if (port_engage_id_ok(id)) {
                *px = x;
                *pz = z;
                return id;
            }
        }
    }
    return -1;
}

static int map_cell(float x, float z, void* user)
{
    Vec p;

    (void)user;
    p.x = x;
    p.y = 0.0f;
    p.z = z;
    return map_terrain_at(&p); /* the game's own lookup (cell 0x11 reads as 3); only p.y is written */
}

int port_engage_arena(int arena, const float* a, const float* b)
{
    float px, pz;
    int id;

    if (port_engage_id_ok(arena)) {
        return arena; /* every battle the original can fight keeps its arena */
    }
    id = port_engage_pick(a[0], a[2], b[0], b[2], map_cell, NULL, &px, &pz);
    if (id < 0) {
        printf("[arena] engagement between (%.0f, %.0f) and (%.0f, %.0f): the point between them is on cell id %d (%s) and no cell on the "
               "line between the units holds an arena; the battle's start takes another arena (below)\n",
               a[0], a[2], b[0], b[2], arena, arena == PORT_TERRAIN_WALL ? "the wall" : "no arena");
        return arena;
    }
    printf("[arena] engagement between (%.0f, %.0f) and (%.0f, %.0f): the point between them is on cell id %d (%s); the battle takes arena %d "
           "from the nearest cell on the line between the units, at (%.0f, %.0f)\n",
           a[0], a[2], b[0], b[2], arena, arena == PORT_TERRAIN_WALL ? "the wall" : "no arena", id, px, pz);
    return id;
}

int port_battle_arena_guard(int arena)
{
    char why[300];
    int a;

    if (arena_def_get(arena) != NULL) {
        return arena; /* an arena the battle can build (arena 19's masks still hang it: the game's own, known-issues.md K5) */
    }
    port_arena_usable(arena, why, sizeof(why)); /* only for the reason in the log line */
    for (a = 0; a < PORT_ARENA_COUNT; a++) {
        char w2[300];

        if (port_arena_usable(a, w2, sizeof(w2))) {
            printf("[arena] battle_enter was handed arena %d, which has no ArenaDef (%s); the battle is fought in arena %d instead\n", arena, why, a);
            return a;
        }
    }
    printf("[arena] battle_enter was handed arena %d, which has no ArenaDef (%s); no arena can hold the battle\n", arena, why);
    return arena;
}
