/*
 * Argument layout of the mission script commands (y/s/jNN.lsc, 16-byte `ScriptCmd`/`HubCmd` records).
 *
 * A command is `u8 kind, u8 op, u8 arg[14]`. The interpreters (map_script_step in map.c for the map scene,
 * hub_script_step in hub.c for the story hub) read an argument byte as a `u8` or a pair of bytes as a
 * big-endian `u16`/`s16`, depending on the opcode; the file is big-endian, so on a little-endian host the 16-bit
 * fields must be swapped once at load (user decision 2026-10-08: convert at load from a per-opcode layout table,
 * no byte-swap accessors in game code). This table says which bytes of each opcode are 16-bit fields.
 *
 * The table (script_layout.c) is derived from the interpreters' own reads (CB_066c/CW_066c/CS_066c in the map
 * interpreter, `arg.b[]`/`arg.w[]` in the hub's) and checked against them by tools/check_script_layout.py.
 * Bytes that no interpreter reads are not listed and stay as they are (the authoring tool left text and stale
 * pointers in the unused tail of many commands).
 */
#ifndef PORT_SCRIPT_LAYOUT_H
#define PORT_SCRIPT_LAYOUT_H

#include <stdint.h>

/* What a field means, for the checks of the self test (port_selftest_files.c). Nothing at run time uses it. */
typedef enum PortScriptSem {
    SEM_NONE = 0,
    SEM_MSG,    /* u16 text message id, 0xFFFF = none */
    SEM_JUMP,   /* u16 file offset of a command, must be valid (goto) */
    SEM_BRANCH, /* u16 file offset of a command: 0 = fall through, 0xFFFF = return, else must be valid */
    SEM_FLAG,   /* index into the 16 script flags */
    SEM_SIDE,   /* 0 player army, 1 enemy army (row of g_map_units) */
    SEM_UNIT,   /* 0..7, a unit of a side */
    SEM_UNIT_ANY, /* 0..7, or 0xFF for any unit */
    SEM_NODE,   /* 0..7, a base of the mission */
    SEM_ARENA,  /* the arena of a battle: 0xFF = the terrain's, else an arena that can hold a battle (port_arena_check.h) */
} PortScriptSem;

typedef enum PortScriptWidth {
    SW_B = 1, /* u8 */
    SW_W = 2, /* u16, big-endian in the file */
    SW_S = 3, /* s16, big-endian in the file */
} PortScriptWidth;

typedef struct PortScriptField {
    uint8_t width; /* PortScriptWidth */
    uint8_t off;   /* byte offset in the command (2..15 for the first command of an opcode, up to 31 for the second) */
    uint8_t sem;   /* PortScriptSem */
} PortScriptField;

typedef struct PortScriptOp {
    uint8_t op;
    uint8_t extra_cmds; /* following 16-byte records that belong to this command (their bytes are data, not commands) */
    uint8_t nfields;
    const PortScriptField* fields;
} PortScriptOp;

/* The layout of opcode `op` (kind 0 commands), or NULL for an opcode that has no argument the interpreters read
 * (no-ops and 0). */
const PortScriptOp* port_script_op(unsigned op);

/* Number of rows of the table and the row at `i`, for tools that walk it. */
unsigned port_script_op_count(void);
const PortScriptOp* port_script_op_at(unsigned i);

/* Commands of kind 0x4C ("Lk", entry/end marker) carry one u16 (the mode) at offset 2. */
#define PORT_SCRIPT_KIND_MARKER 0x4C
#define PORT_SCRIPT_KIND_SKIP 0xFF
#define PORT_SCRIPT_MARKER_MODE_OFF 2

#endif
