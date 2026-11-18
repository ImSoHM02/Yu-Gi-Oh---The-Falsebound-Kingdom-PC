/*
 * The battle's logic state as one 64-bit hash, plus both random states (port_state_hash.c; docs/versus-core.md "State hash").
 *
 * For the desync check of online versus: two PCs in lockstep compare it every so many ticks. It reads only values, never addresses,
 * and never struct padding, so it is the same on two PCs that run the same build on the same disc with the same mods (pointers differ
 * between processes; the raw GameData hash differed between builds, docs/multiplayer-plan.md section 1). The camera and the HUD are
 * left out on purpose: a presentation option of one player (a mirrored view, a hidden menu) must not trip the check.
 *
 * No network types: the network layer sends the struct's three numbers in whatever form it likes. Plain C.
 */
#ifndef PORT_STATE_HASH_H
#define PORT_STATE_HASH_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct PortStateHash {
    uint64_t logic;    /* port_state_hash_logic() */
    uint32_t hsd_rand; /* HSD_Rand's state (the battle's rolls, the retrace callback's two draws a tick) */
    uint32_t c_rand;   /* rand()'s state (MSL's generator: the effect modules, the retrace callback) */
} PortStateHash;

/* FNV-1a 64 over the battle's logic: both sides (monsters with their army-slot stats, rosters before the battle, the summon, the
 * marshal, scores, the side bits), the turn queue, the acting/target/roll masks, the phase and its timers, the winner, the intro frame
 * and the flags. Valid in any scene (outside a battle it hashes what the last one left). */
uint64_t port_state_hash_logic(void);

/* All three values of this moment. */
void port_state_hash_get(PortStateHash* out);

/* Both random states at once (a round start sets them from the session seed). */
void port_state_rand_set(uint32_t hsd_rand, uint32_t c_rand);

#ifdef __cplusplus
}
#endif

#endif
