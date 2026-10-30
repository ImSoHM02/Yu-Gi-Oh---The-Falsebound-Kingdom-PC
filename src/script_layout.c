/*
 * The per-opcode argument layout of the mission script commands. See script_layout.h.
 *
 * Provenance: every row below is the set of argument reads of the opcode's `case` in the map interpreter
 * (map_script_step, src/game/map.c: the macros CB_066c(o) = byte, CW_066c(o) = u16, CS_066c(o) = s16 at
 * command offset o) and in the story hub's interpreter (hub_script_step, src/game/hub.c: arg.b[i] at offset
 * 2 + i, arg.w[i] at 2 + 2 i); where both read the opcode they agree. tools/check_script_layout.py re-derives the
 * rows from those two functions and fails on any difference, so a change of the interpreters cannot silently
 * outdate the table. Opcodes that no interpreter reads an argument of (0, 15, 16, 17, 30, 31) have no row.
 *
 * Opcode 41 (enemy squad appears) reads past its own 16 bytes: offsets 16..20 are bytes 0..4 of the next record,
 * and the interpreter skips that record (`pc += 2`), so it is data and not a command (extra_cmds = 1). Nothing
 * else reads beyond offset 15.
 *
 * The semantic column (SEM_*) states what the interpreter does with a value: it indexes `g_map_units[side][unit]`,
 * `g_map_units[2][node]` or `ctx->flag[]`, it is a text message id for text_get_message, or it is a command offset for
 * map_script_offset_to_index / map_script_call. It is what the self test checks over every script on the disc.
 *
 * Row format (parsed by tools/check_script_layout.py): OP(opcode, extra records, F(width, offset, semantic)...).
 */
#include "script_layout.h"

#include <stddef.h>

#define F(w, o, s) { SW_##w, (o), SEM_##s }
#define OP(op, extra, ...) \
    { (op), (extra), (uint8_t)(sizeof((const PortScriptField[]){ __VA_ARGS__ }) / sizeof(PortScriptField)), (const PortScriptField[]){ __VA_ARGS__ } },

static const PortScriptOp ops[] = {
    /* 12: play the movie numbered w4 + w2 * 10000 (hub and map) */
    OP(12, 0, F(W, 2, NONE), F(W, 4, NONE))
    /* 13, 14: fade to black / white: b2 direction (0 out, 1 in), b3 frames */
    OP(13, 0, F(B, 2, NONE), F(B, 3, NONE))
    OP(14, 0, F(B, 2, NONE), F(B, 3, NONE))
    /* 18: flag b2 = random 0..b3 */
    OP(18, 0, F(B, 2, FLAG), F(B, 3, NONE))
    /* 19: clock back by day b2, hour b3, minute b4 */
    OP(19, 0, F(B, 2, NONE), F(B, 3, NONE), F(B, 4, NONE))
    /* 20: damage the army slot (b2, b3) by b4 percent */
    OP(20, 0, F(B, 2, NONE), F(B, 3, NONE), F(B, 4, NONE))
    /* 21: damage the garrison of base b2 by b3 percent */
    OP(21, 0, F(B, 2, NODE), F(B, 3, NONE))
    /* 22: dialogue: message w2 (0xFFFF = continue the open one), b4 and w6 passed on to the dialogue window (evt_talk), b5 style 0/1 */
    OP(22, 0, F(W, 2, MSG), F(B, 4, NONE), F(B, 5, NONE), F(W, 6, NONE))
    /* 23: camera to base b8 in b9 frames */
    OP(23, 0, F(B, 8, NODE), F(B, 9, NONE))
    /* 24: camera to the point (s2, s4, s6) in b14 frames */
    OP(24, 0, F(S, 2, NONE), F(S, 4, NONE), F(S, 6, NONE), F(B, 14, NONE))
    /* 25: wait w2 frames (0: wait for the loader) */
    OP(25, 0, F(W, 2, NONE))
    /* 26: popup w2 */
    OP(26, 0, F(W, 2, NONE))
    /* 27: goto w2 */
    OP(27, 0, F(W, 2, JUMP))
    /* 28: flag b2 = b3 */
    OP(28, 0, F(B, 2, FLAG), F(B, 3, NONE))
    /* 29: facilities of base b2 */
    OP(29, 0, F(B, 2, NODE), F(B, 3, NONE), F(B, 4, NONE))
    /* 32: engage when marshal b3 is met by enemy unit b5; w6 / w8 branch targets */
    OP(32, 0, F(B, 3, NONE), F(B, 5, UNIT), F(W, 6, BRANCH), F(W, 8, BRANCH))
    /* 33: engage near the point (s2, s4) within w6 against enemy unit b10; b11 the battle's arena (0xFF = the terrain's); w12 / w14 targets */
    OP(33, 0, F(S, 2, NONE), F(S, 4, NONE), F(W, 6, NONE), F(B, 10, UNIT), F(B, 11, ARENA), F(W, 12, BRANCH), F(W, 14, BRANCH))
    /* 34: engage at base b2 with enemy unit b4; w6 / w8 targets */
    OP(34, 0, F(B, 2, NODE), F(B, 4, UNIT), F(W, 6, BRANCH), F(W, 8, BRANCH))
    /* 35: give monster w2 at level b5 (b4 0: create, 1 and 2: other roster changes), b6 show the popup */
    OP(35, 0, F(W, 2, NONE), F(B, 4, NONE), F(B, 5, NONE), F(B, 6, NONE))
    /* 36: remove marshal / monster b3 (b2 0: marshal) */
    OP(36, 0, F(B, 2, NONE), F(B, 3, NONE))
    /* 37, 38: show / hide location icon b2 (hub) */
    OP(37, 0, F(B, 2, NONE))
    OP(38, 0, F(B, 2, NONE))
    /* 39: end of mission (b2 0: lost) */
    OP(39, 0, F(B, 2, NONE))
    /* 40: b2 on: close the map windows; off: open them */
    OP(40, 0, F(B, 2, NONE))
    /* 41: an enemy squad appears as unit b3: marshal b5, monsters b7, b12, b17 with levels b6, b11, b16 and skills b8 to b10,
       b13 to b15, b18 to b20; spans two records (offsets 16 to 20 are the second record's first five bytes) */
    OP(41, 1, F(B, 3, UNIT), F(B, 4, NONE), F(B, 5, NONE), F(B, 6, NONE), F(B, 7, NONE), F(B, 8, NONE), F(B, 9, NONE), F(B, 10, NONE),
       F(B, 11, NONE), F(B, 12, NONE), F(B, 13, NONE), F(B, 14, NONE), F(B, 15, NONE), F(B, 16, NONE), F(B, 17, NONE), F(B, 18, NONE),
       F(B, 19, NONE), F(B, 20, NONE))
    /* 42: player unit b3 appears from formation (b2, b4) */
    OP(42, 0, F(B, 2, NONE), F(B, 3, UNIT), F(B, 4, NONE))
    /* 43: load the model of monster / marshal w2 (b4 0: marshal) */
    OP(43, 0, F(W, 2, NONE), F(B, 4, NONE))
    /* 44: switch unit (b2, b3) on */
    OP(44, 0, F(B, 2, SIDE), F(B, 3, UNIT))
    /* 45: place unit (b2, b3) (b4 0: into base b5, else onto the map at (s6, s8) heading for unit (b10, b11)) */
    OP(45, 0, F(B, 2, SIDE), F(B, 3, UNIT), F(B, 4, NONE), F(B, 5, NONE), F(S, 6, NONE), F(S, 8, NONE), F(B, 10, SIDE), F(B, 11, UNIT))
    /* 46: remove unit (b2, b3) */
    OP(46, 0, F(B, 2, SIDE), F(B, 3, UNIT))
    /* 47: AI of enemy unit b2 */
    OP(47, 0, F(B, 2, UNIT), F(B, 3, NONE), F(B, 4, NONE), F(B, 5, NONE))
    /* 48 to 63: conditions, each with a taken and a not-taken target (0 falls through, 0xFFFF returns) */
    OP(48, 0, F(W, 2, BRANCH), F(W, 4, BRANCH))
    OP(49, 0, F(W, 2, BRANCH), F(W, 4, BRANCH))
    OP(50, 0, F(B, 2, NODE), F(B, 3, NONE), F(W, 4, BRANCH), F(W, 6, BRANCH))
    OP(51, 0, F(W, 2, BRANCH), F(W, 4, BRANCH), F(B, 6, NODE))
    OP(52, 0, F(B, 2, FLAG), F(B, 3, NONE), F(W, 4, BRANCH), F(W, 6, BRANCH))
    OP(53, 0, F(B, 3, NONE), F(B, 5, UNIT_ANY), F(W, 6, BRANCH), F(W, 8, BRANCH))
    OP(54, 0, F(S, 2, NONE), F(S, 4, NONE), F(W, 6, NONE), F(B, 8, SIDE), F(B, 9, NONE), F(W, 10, BRANCH), F(W, 12, BRANCH))
    OP(55, 0, F(B, 2, NONE), F(B, 3, NONE), F(B, 4, NODE), F(W, 6, BRANCH), F(W, 8, BRANCH))
    OP(56, 0, F(B, 2, NONE), F(B, 3, NONE), F(W, 4, BRANCH), F(W, 6, BRANCH))
    OP(57, 0, F(B, 2, NONE), F(B, 3, NONE), F(B, 4, NONE), F(W, 6, BRANCH), F(W, 8, BRANCH))
    OP(58, 0, F(B, 2, NONE), F(W, 4, BRANCH), F(W, 6, BRANCH))
    OP(59, 0, F(W, 2, NONE), F(W, 4, BRANCH), F(W, 6, BRANCH))
    OP(60, 0, F(B, 2, SIDE), F(B, 3, NONE), F(W, 4, BRANCH), F(W, 6, BRANCH))
    OP(61, 0, F(W, 2, NONE), F(W, 4, NONE), F(W, 6, BRANCH), F(W, 8, BRANCH))
    OP(62, 0, F(W, 2, BRANCH), F(W, 4, BRANCH))
    OP(63, 0, F(W, 2, BRANCH), F(W, 4, BRANCH))
    /* 64: play sound w2 */
    OP(64, 0, F(W, 2, NONE))
    /* 65: copy the hp of unit (b2, b3) to unit (b4, b5) */
    OP(65, 0, F(B, 2, SIDE), F(B, 3, UNIT), F(B, 4, SIDE), F(B, 5, UNIT))
};

#define OP_COUNT (sizeof(ops) / sizeof(ops[0]))

static const PortScriptOp* by_op[256];
static int by_op_ready;

static void build_index(void)
{
    unsigned i;

    for (i = 0; i < OP_COUNT; i++) {
        by_op[ops[i].op] = &ops[i];
    }
    by_op_ready = 1;
}

const PortScriptOp* port_script_op(unsigned op)
{
    if (!by_op_ready) {
        build_index();
    }
    return op < 256 ? by_op[op] : NULL;
}

unsigned port_script_op_count(void)
{
    return (unsigned)OP_COUNT;
}

const PortScriptOp* port_script_op_at(unsigned i)
{
    return i < OP_COUNT ? &ops[i] : NULL;
}
