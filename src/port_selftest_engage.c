/*
 * Self test of the arena of a battle point on a cell that has none (port_engage.h, lane WALLFIGHT): the midpoint rule on synthetic grids
 * (an open field, a wall two cells thick as in the mod stage that crashed, a one-cell wall, the tie-break, ids with no arena, a grid with
 * no usable cell), a corridor corner of the disc's own map 016, and battle_enter's guard. Runs with no mod installed. Called from
 * port_selftest.c.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "port_loop.h"
#include "port_arena_check.h"
#include "port_engage.h"

static int failures;

static void check(int ok, const char* what)
{
    printf("[selftest] %s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) {
        failures++;
    }
}

/* A synthetic 90 x 90 grid, as map_terrain_at reads one: cell (gx, gz) of a point, clamped to 0..89, 0x11 read as 3. */
typedef struct Grid {
    unsigned char ids[PORT_TERRAIN_CELLS * PORT_TERRAIN_CELLS];
} Grid;

static int grid_cell(float x, float z, void* user)
{
    const Grid* g = (const Grid*)user;
    int gz = (int)((1440.0f + z) / 32.0f);
    int gx = (int)((1440.0f + x) / 32.0f);
    int id;

    gz = gz < 0 ? 0 : gz > 89 ? 89 : gz;
    gx = gx < 0 ? 0 : gx > 89 ? 89 : gx;
    id = g->ids[gz * PORT_TERRAIN_CELLS + gx];
    return id == 0x11 ? 3 : id;
}

/* A wall band 10 units either side of z = *mid, id 0 above it and 16 below (x does not matter). */
static int band_cell(float x, float z, void* user)
{
    float mid = *(const float*)user;

    (void)x;
    return fabsf(z - mid) < 10.0f ? PORT_TERRAIN_WALL : z > mid ? 0 : 16;
}

static void fill_rows(Grid* g, int z0, int z1, int id)
{
    int z, x;

    for (z = z0; z <= z1; z++) {
        for (x = 0; x < PORT_TERRAIN_CELLS; x++) {
            g->ids[z * PORT_TERRAIN_CELLS + x] = (unsigned char)id;
        }
    }
}

static int row_of(float z)
{
    return (int)((1440.0f + z) / 32.0f);
}

int port_selftest_engage(void)
{
    static Grid g;
    float px = 0.0f, pz = 0.0f;
    int id;

    failures = 0;

    /* the cell ids a battle can use */
    check(!port_engage_id_ok(PORT_TERRAIN_WALL), "engage: the wall id 0x63 holds no battle");
    check(port_engage_id_ok(10) && port_engage_id_ok(0) && port_engage_id_ok(16) && port_engage_id_ok(3), "engage: retail field ids 0, 3, 10, 16 hold a battle");
    check(!port_engage_id_ok(19), "engage: retail arena 19 (masks 0, hangs) holds no battle without a mod");
    check(!port_engage_id_ok(20) && !port_engage_id_ok(45) && !port_engage_id_ok(235), "engage: ids 20, 45, 235 hold no battle without a mod");

    /* an open field: the midpoint's own cell, as the original */
    memset(&g, 1, sizeof(g));
    id = port_engage_pick(-100.0f, 50.0f, 60.0f, -30.0f, grid_cell, &g, &px, &pz);
    check(id == 1 && px == -20.0f && pz == 10.0f, "engage: open field keeps the midpoint and its cell (arena 1)");

    /* the crash: a wall two cells thick (rows 26, 27 = z -608..-544), the player unit outside at (633, -531) in id 0, the enemy
     * inside at (640, -640) in id 16; the midpoint (636.5, -585.5) is on the wall, 22.5 from the inside face, 41.5 from the outside */
    memset(&g, 0, sizeof(g));
    fill_rows(&g, 0, 25, 16);
    fill_rows(&g, 26, 27, PORT_TERRAIN_WALL);
    check(grid_cell(636.5f, -585.5f, &g) == PORT_TERRAIN_WALL, "engage: thick wall: the repro's midpoint is a wall cell");
    id = port_engage_pick(633.0f, -531.0f, 640.0f, -640.0f, grid_cell, &g, &px, &pz);
    check(id == 16 && row_of(pz) == 25 && pz > -609.0f, "engage: thick wall: the nearest open cell on the line, the enemy's side (arena 16, row 25, just past the face)");

    /* a wall one cell thick (row 27) with the midpoint (row 26) inside the compound: unchanged */
    memset(&g, 0, sizeof(g));
    fill_rows(&g, 0, 26, 16);
    fill_rows(&g, 27, 27, PORT_TERRAIN_WALL);
    id = port_engage_pick(633.0f, -531.0f, 640.0f, -640.0f, grid_cell, &g, &px, &pz);
    check(id == 16 && pz == -585.5f, "engage: one-cell wall: a midpoint off the wall keeps its cell (arena 16)");

    /* the midpoint in the middle of a one-cell wall (row 26): the open cell nearest to it */
    memset(&g, 0, sizeof(g));
    fill_rows(&g, 0, 25, 16);
    fill_rows(&g, 26, 26, PORT_TERRAIN_WALL);
    id = port_engage_pick(0.0f, -552.0f, 0.0f, -632.0f, grid_cell, &g, &px, &pz);
    check(id == 0 && row_of(pz) == 27, "engage: midpoint in a one-cell wall: the nearest open cell (row 27, arena 0)");

    /* a true tie (a band 10 either side of the midpoint is wall, id 0 above it, 16 below): the player unit's side */
    {
        float mid = -592.0f;

        id = port_engage_pick(0.0f, -552.0f, 0.0f, -632.0f, band_cell, &mid, &px, &pz);
        check(id == 0 && pz == -582.0f, "engage: equal distance: the player unit's side (arena 0)");
        id = port_engage_pick(0.0f, -632.0f, 0.0f, -552.0f, band_cell, &mid, &px, &pz);
        check(id == 16 && pz == -602.0f, "engage: equal distance, units swapped: the player unit's side (arena 16)");
    }

    /* a midpoint on an id with no arena (45: no mod defines it) takes the next usable cell too */
    fill_rows(&g, 26, 26, 45);
    id = port_engage_pick(0.0f, -552.0f, 0.0f, -632.0f, grid_cell, &g, &px, &pz);
    check(id == 0, "engage: a midpoint on id 45 (no arena) takes the nearest usable cell");

    /* no usable cell on the segment */
    memset(&g, PORT_TERRAIN_WALL, sizeof(g));
    id = port_engage_pick(0.0f, 0.0f, 50.0f, 50.0f, grid_cell, &g, &px, &pz);
    check(id == -1, "engage: no usable cell on the line: -1 (battle_enter's guard decides)");

    /* the disc's map 016 (Y21's corridors): two units on either side of the corridor corner at cell (26, 11), 60 apart (a contact
     * distance of two radius-30 teams); their midpoint is the wall, the rule gives the corridor's id 10 */
    {
        const unsigned char* disc = port_arena_disc_terrain(16);

        if (disc == NULL) {
            check(1, "engage: map 016 corner (skipped: no disc grid)");
        } else {
            memcpy(g.ids, disc, sizeof(g.ids));
            check(grid_cell(-588.0f, -1076.0f, &g) == PORT_TERRAIN_WALL && grid_cell(-574.0f, -1102.0f, &g) == 10 && grid_cell(-602.0f, -1050.0f, &g) == 10,
                  "engage: map 016: (-574, -1102) and (-602, -1050) open, their midpoint (-588, -1076) a wall cell");
            id = port_engage_pick(-574.0f, -1102.0f, -602.0f, -1050.0f, grid_cell, &g, &px, &pz);
            check(id == 10 && grid_cell(px, pz, &g) == 10, "engage: map 016 corner: the battle takes arena 10, the corridor's");
        }
    }

    /* battle_enter's guard */
    check(port_battle_arena_guard(5) == 5 && port_battle_arena_guard(16) == 16 && port_battle_arena_guard(17) == 17, "engage guard: arenas 5, 16, 17 unchanged");
    check(port_battle_arena_guard(PORT_TERRAIN_WALL) == 0, "engage guard: arena 0x63 (no ArenaDef) is fought in arena 0");
    check(port_battle_arena_guard(19) == 19, "engage guard: arena 19 has an ArenaDef and is left alone (its hang is the game's own, K5)");
    check(port_battle_arena_guard(20) == 0 && port_battle_arena_guard(-1) == 0 && port_battle_arena_guard(255) == 0, "engage guard: arenas 20 (undefined), -1, 255 are fought in arena 0");

    return failures;
}
