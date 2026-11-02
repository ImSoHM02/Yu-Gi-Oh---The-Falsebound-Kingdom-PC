/*
 * rand() and srand() of the game's C code on PC (port_game_rand.c): the console's MSL generator, always. include/port_prelude.h
 * renames the two calls of every C translation unit to port_game_rand / port_game_srand. Plain C.
 */
#ifndef PORT_GAME_RAND_H
#define PORT_GAME_RAND_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

int port_game_rand(void);                /* MSL's rand(): next = next * 1103515245 + 12345, (next >> 16) & 0x7FFF */
void port_game_srand(unsigned int seed); /* MSL's srand(): next = seed */
uint32_t port_game_rand_state(void);     /* the generator's state (`next`); 1 at start, as on the console */
void port_game_rand_set_state(uint32_t state);

#ifdef __cplusplus
}
#endif

#endif
