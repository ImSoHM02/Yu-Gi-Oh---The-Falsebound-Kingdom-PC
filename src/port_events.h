/*
 * The event scripts of the game with a mod's replacement (data mods, port/docs/mods.md "Stage 2", "Event scripts").
 *
 * The 51 event scripts (the story's cutscenes: dialogue windows, portraits, fades, models, effects, sounds) are byte code in the
 * DOL: a table of 52 big-endian u16 offsets (lbl_8017AF80; entry i + 1 is the start of script i, entry 0 the "no script" start) and
 * 24,784 bytes of commands (lbl_8017AFE8), one block in the retail file (table first, code right behind it). unit_800CFFBC.c, the
 * player, is built with both names redirected to the writable copies in port_events.c, so a mod can provide a replacement block.
 *
 * Format of a replacement (`data/events.bin`): the retail block, byte for byte: 52 u16 offsets, then the commands; all numbers
 * big-endian; offsets in the table and in commands count from the start of the commands. At most 65,520 bytes of commands.
 *
 * A command is an opcode byte (0..20) and a fixed number of operand bytes (the table in port_events.c, read from the player's 21
 * handlers and confirmed by walking all 5,909 commands of the retail scripts). The player trusts the bytes: an opcode of 21 or more
 * reads past its handler table, a jump into the middle of a command runs garbage, and a loop without a wait never returns to the
 * game. The check below refuses all of that before the block is ever used.
 */
#ifndef PORT_EVENTS_H
#define PORT_EVENTS_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PORT_EVT_TABLE_ENTRIES 52
#define PORT_EVT_TABLE_BYTES (PORT_EVT_TABLE_ENTRIES * 2)
#define PORT_EVT_CODE_MAX 0xFFF0 /* offsets are 16-bit */

typedef struct PortEventsInfo {
    uint32_t commands;    /* commands decoded from the 52 starts and the targets reachable from them */
    uint32_t code_bytes;  /* size of the command area */
    uint32_t calls;       /* call commands */
} PortEventsInfo;

/* Copies the DOL's block into the writable copies on the first call (before the game reads a script). */
void port_events_init(void);

/* Back to the DOL's block. */
void port_events_reset(void);

/* Is `blob` (`size` bytes: the table, then the commands) a replacement the player can run? Returns 1 (and the counts), or 0 and a one-line
 * reason in `why`. Nothing is installed. */
int port_events_check(const uint8_t* blob, size_t size, PortEventsInfo* info, char* why, size_t why_size);

/* Installs a block that passed the check (a copy is made). Returns 0 when it does not pass. */
int port_events_set(const uint8_t* blob, size_t size);

/* The retail block as a file image (the table big-endian, then the commands): returns its size, or 0 when `cap` is too small. */
size_t port_events_original(uint8_t* out, size_t cap);

/* A readable listing of a block: one line per command with its name and operands. Returns the number of commands written. */
int port_events_listing(FILE* f, const uint8_t* blob, size_t size);

/* The block as the player reads it right now (the installed one), as a file image. */
size_t port_events_current(uint8_t* out, size_t cap);

#ifdef __cplusplus
}
#endif

#endif
