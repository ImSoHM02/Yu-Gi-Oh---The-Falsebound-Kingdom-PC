/*
 * rand() and srand() of the decomp's C code: the console's own generator (the decomp's src/MSL/rand.c, which is not compiled for PC),
 * for good. include/port_prelude.h renames the calls of every C translation unit that force-includes it (the game, the effect modules,
 * the port's own C files) to these functions.
 *
 * Before 2026-11-02 the calls went to the host C library: on Windows the CRT's per-thread generator (another algorithm), on Linux
 * glibc's (another again), which any library could advance. The effect modules are its main users (981 call sites: sparks, particle
 * spreads, flicker); the battle's logic draws HSD_Rand, never rand() (docs/multiplayer-plan.md section 1). With MSL's generator the
 * effects draw the console's stream on every system, and online versus can read, set and compare its state (docs/versus-core.md).
 */
#include "port_game_rand.h"

static uint32_t g_next = 1; /* MSL's `next` */

int port_game_rand(void)
{
    g_next = g_next * 1103515245u + 12345u;
    return (int)((g_next >> 16) & 0x7FFF);
}

void port_game_srand(unsigned int seed)
{
    g_next = seed;
}

uint32_t port_game_rand_state(void)
{
    return g_next;
}

void port_game_rand_set_state(uint32_t state)
{
    g_next = state;
}
