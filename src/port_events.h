/*
 * The event scripts of the game, read from the disc image, with a mod's replacement (data mods, port/docs/mods.md "Stage 2", "Event
 * scripts"; port/docs/events.md).
 *
 * The 51 event scripts (the story's cutscenes: dialogue windows, portraits, fades, models, effects, sounds) are byte code in the
 * DOL: a table of 52 big-endian u16 offsets (evt_offsets; entry i + 1 is the start of script i, entry 0 the "no script" start),
 * 24,784 bytes of commands (evt_commands) and a table of 51 ids (0x801810B8, the start of the player's own .rodata). event.c,
 * the player, is built with the two block names redirected to the writable copies in port_events.c, and (under TARGET_PC) reads the
 * ids, the script count and the god-light ids through port_evt_ids, port_evt_count and port_evt_light_ids.
 *
 * At start the port reads all of it from the disc's own main.dol (the executable has no copy), so a modified image behaves on PC as on
 * the console. That includes images with the toolkit's code patch "More cut-scene numbers" (up to 255 scripts): fifteen instructions of
 * the player then point at one area at the end of the text bank's region (header "FKEV", the ids, the offsets, the commands;
 * port/docs/events.md has the layout). The port reads those instructions and that area; any other change to them is refused with a
 * message and the game does not start (port_events_error, port_doldata_start_check).
 *
 * Formats of a replacement (`data/events.bin`), all numbers big-endian; offsets in the table and in commands count from the start of
 * the commands:
 *   - the retail block, byte for byte: 52 u16 offsets, then the commands (51 scripts; the ids stay the disc's);
 *   - the extended block, which is the toolkit's area byte for byte: "FKEV", version 1, 0, n (u16), command bytes (u32), area size
 *     (u32); 3 * ceil(n / 3) u32 ids; n + 1 u16 offsets padded to 4 bytes; the commands. It brings its own ids and count (51..255).
 * At most 65,520 bytes of commands.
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

#define PORT_EVT_TABLE_ENTRIES 52 /* the retail table: script -1 and scripts 0..50 */
#define PORT_EVT_TABLE_BYTES (PORT_EVT_TABLE_ENTRIES * 2)
#define PORT_EVT_RETAIL_SCRIPTS 51
#define PORT_EVT_MAX_SCRIPTS 255 /* the player keeps the running script's number in a byte, 255 being script -1 */
#define PORT_EVT_MAX_ENTRIES (PORT_EVT_MAX_SCRIPTS + 1)
#define PORT_EVT_CODE_MAX 0xFFF0 /* offsets are 16-bit */
#define PORT_EVT_EXT_HEADER 16
/* the largest file of either format */
#define PORT_EVT_FILE_MAX (PORT_EVT_EXT_HEADER + 4 * PORT_EVT_MAX_SCRIPTS + 4 + 2 * PORT_EVT_MAX_ENTRIES + PORT_EVT_CODE_MAX)

typedef struct PortEventsInfo {
    uint32_t commands;    /* commands decoded from the starts and the targets reachable from them */
    uint32_t code_bytes;  /* size of the command area */
    uint32_t calls;       /* call commands */
    uint32_t scripts;     /* scripts with an id (51, or the extended block's count) */
    int extended;         /* the file is in the extended format (with its own ids) */
} PortEventsInfo;

/* Where the block came from at start. */
typedef enum PortEventsSource {
    PORT_EVT_NONE = 0,       /* not read: no disc, or a main.dol whose player code is unknown (port_events_error says why; the game does
                                not start) */
    PORT_EVT_FROM_DISC,      /* the disc's main.dol, the game's own layout */
    PORT_EVT_FROM_DISC_EXT,  /* the disc's main.dol with the code patch "More cut-scene numbers" */
} PortEventsSource;

/* Reads the disc's block into the writable copies on the first call (before the game reads a script). */
void port_events_init(void);

/* Back to the disc's block (the start-up one). */
void port_events_reset(void);

/* Reads the start-up block again from the disc image now open (the start-up's disc picker, port_disc.c, after a refused image). */
void port_events_reload(void);

/* Where the start-up block came from, and its script count. */
PortEventsSource port_events_source(void);
int port_events_disc_scripts(void);
/* NULL when the disc's block was read, else why not (the start check, port_doldata_start_check, refuses the disc then). */
const char* port_events_error(void);

/* Reads a block out of a main.dol image (`dol`, `size` bytes): the game's own layout or the code patch's. Returns the scripts with an id
 * (51..255) and fills the file image (either format, see above) into `out` (cap bytes, PORT_EVT_FILE_MAX is enough) with its size, or
 * 0 and a reason. `light_ids` (may be NULL) receives the 51 ids at 0x801810B8 that the 3D pass reads. */
int port_events_from_dol(const uint8_t* dol, size_t size, uint8_t* out, size_t cap, size_t* out_size, uint32_t light_ids[51], char* why,
                         size_t why_size);

/* Is `blob` (`size` bytes, either format) a replacement the player can run? Returns 1 (and the counts), or 0 and a one-line reason in
 * `why`. Nothing is installed. */
int port_events_check(const uint8_t* blob, size_t size, PortEventsInfo* info, char* why, size_t why_size);

/* Installs a block that passed the check (a copy is made). A retail-format block keeps the disc's ids for its 51 scripts. Returns 0
 * when it does not pass. */
int port_events_set(const uint8_t* blob, size_t size);

/* The start-up block (the disc's) as a file image: returns its size, or 0 when `cap` is too small. The retail format when it has 51
 * scripts that fit 0x60D0 bytes, else the extended one. */
size_t port_events_original(uint8_t* out, size_t cap);

/* A readable listing of a block (either format): one line per command with its name and operands. Returns the number of commands. */
int port_events_listing(FILE* f, const uint8_t* blob, size_t size);

/* The block as the player reads it right now (the installed one), as a file image: the retail format with every command byte the
 * player can address (52 offsets and PORT_EVT_CODE_MAX bytes) while it has 51 scripts, else the extended format. */
size_t port_events_current(uint8_t* out, size_t cap);

#ifdef __cplusplus
}
#endif

#endif
