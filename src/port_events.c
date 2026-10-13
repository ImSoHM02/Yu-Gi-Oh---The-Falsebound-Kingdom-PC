/*
 * The event scripts of the game, with a mod's replacement. See port_events.h.
 */
#include "port_events.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include <dolphin/types.h>

/* The DOL's block (dol_data_gen.c, generated from the user's main.dol): the offset table and the commands. */
extern u16 lbl_8017AF80[];
extern u8 lbl_8017AFE8[];

#define PORT_EVT_ORIG_CODE 0x60D0 /* config/GYFEA4/symbols.txt: lbl_8017AFE8 is 0x60D0 bytes */

/* What unit_800CFFBC.c reads (CMake renames its lbl_8017AF80 / lbl_8017AFE8 to these). */
u16 port_evt_offsets[PORT_EVT_TABLE_ENTRIES];
u8 port_evt_code[PORT_EVT_CODE_MAX + 32];

static int g_ready;

void port_events_reset(void)
{
    memset(port_evt_code, 0, sizeof(port_evt_code));
    memcpy(port_evt_offsets, lbl_8017AF80, sizeof(port_evt_offsets));
    memcpy(port_evt_code, lbl_8017AFE8, PORT_EVT_ORIG_CODE);
}

void port_events_init(void)
{
    if (g_ready) {
        return;
    }
    port_events_reset();
    g_ready = 1;
}

/* ---- the commands ----------------------------------------------------------------------------------------------------- */

#define EVT_OPS 21

/* Operand bytes of each opcode: what the handler of lbl_8018CD40[op] consumes (it returns pc + 1 + this). Confirmed against all 5,909
 * commands of the retail scripts: every command of every script decodes, all jump, call and mark targets are command starts, and every
 * script ends with opcode 18. */
static const uint8_t k_operands[EVT_OPS] = { 4, 2, 2, 4, 4, 3, 2, 8, 4, 9, 3, 4, 3, 2, 6, 2, 2, 0, 0, 2, 1 };

/* Provisional names, from what the handlers do (decomp names are for later). */
static const char* const k_names[EVT_OPS] = {
    "model",  "unload", "sync",  "screen", "anim",     "mask",  "scene", "effect",  "talk", "window", "curtain",
    "curtain_color", "screen_fade", "sound", "music", "jump", "call",  "return", "end",  "mark", "shadow",
};

static unsigned rd16(const uint8_t* p)
{
    return ((unsigned)p[0] << 8) | p[1];
}

static void fail(char* why, size_t n, const char* fmt, ...)
{
    va_list ap;

    if (why != NULL && n > 0 && why[0] == '\0') {
        va_start(ap, fmt);
        vsnprintf(why, n, fmt, ap);
        va_end(ap);
    }
}

int port_events_check(const uint8_t* blob, size_t size, PortEventsInfo* info, char* why, size_t why_size)
{
    uint16_t start[PORT_EVT_TABLE_ENTRIES];
    const uint8_t* code;
    size_t n;
    uint8_t* len;      /* per byte: length of the command that starts here (0 = none) */
    uint8_t* covered;  /* per byte: inside a decoded command */
    uint32_t* work;    /* addresses still to decode */
    uint32_t* owner;   /* who asked: table entry (0..51) or 1000 + the call/jump command's address */
    size_t nwork = 0, i;
    uint32_t commands = 0, calls = 0;
    int ok = 1;

    if (why != NULL && why_size > 0) {
        why[0] = '\0';
    }
    if (info != NULL) {
        memset(info, 0, sizeof(*info));
    }
    if (blob == NULL || size < PORT_EVT_TABLE_BYTES + 1) {
        fail(why, why_size, "the file is %zu bytes; it must hold the 52-entry offset table (104 bytes) and at least one command", size);
        return 0;
    }
    n = size - PORT_EVT_TABLE_BYTES;
    if (n > PORT_EVT_CODE_MAX) {
        fail(why, why_size, "%zu bytes of commands: offsets are 16 bits, at most %d bytes can be addressed", n, PORT_EVT_CODE_MAX);
        return 0;
    }
    code = blob + PORT_EVT_TABLE_BYTES;
    for (i = 0; i < PORT_EVT_TABLE_ENTRIES; i++) {
        start[i] = (uint16_t)rd16(blob + i * 2);
    }
    len = (uint8_t*)calloc(n + 16, 1);
    covered = (uint8_t*)calloc(n + 16, 1);
    work = (uint32_t*)malloc((n + 64) * sizeof(uint32_t));
    owner = (uint32_t*)malloc((n + 64) * sizeof(uint32_t));
    if (len == NULL || covered == NULL || work == NULL || owner == NULL) {
        free(len);
        free(covered);
        free(work);
        free(owner);
        fail(why, why_size, "out of memory");
        return 0;
    }
    for (i = 0; i < PORT_EVT_TABLE_ENTRIES; i++) {
        if (start[i] >= n) {
            fail(why, why_size, "the offset table's entry %zu (script %d) is 0x%X, past the end of the %zu bytes of commands", i, (int)i - 1, start[i], n);
            ok = 0;
            break;
        }
        work[nwork] = start[i];
        owner[nwork++] = (uint32_t)i;
    }
    while (ok && nwork > 0) {
        uint32_t pc = work[--nwork];
        uint32_t who = owner[nwork];

        for (;;) {
            unsigned op, l;
            uint32_t j;

            if (pc >= n) {
                if (who < 1000) {
                    fail(why, why_size, "script %d (table entry %u) runs off the end of the commands: it has no end command (opcode 18)", (int)who - 1, who);
                } else {
                    fail(why, why_size, "the commands from the target of the command at 0x%X run off the end: no end command (opcode 18) or jump", who - 1000);
                }
                ok = 0;
                break;
            }
            if (len[pc] != 0) {
                break; /* decoded before */
            }
            if (covered[pc]) {
                fail(why, why_size, "0x%X is the middle of another command (a jump, call, mark or script start into the operands of a command)", pc);
                ok = 0;
                break;
            }
            op = code[pc];
            if (op >= EVT_OPS) {
                fail(why, why_size, "opcode %u at 0x%X: the player has 21 commands (0 to 20) and reads past its handler table for anything else", op, pc);
                ok = 0;
                break;
            }
            l = 1u + k_operands[op];
            if ((size_t)pc + l > n) {
                fail(why, why_size, "the %s command at 0x%X needs %u operand byte(s) and the commands end before them", k_names[op], pc, k_operands[op]);
                ok = 0;
                break;
            }
            for (j = 0; j < l; j++) {
                if (covered[pc + j]) {
                    fail(why, why_size, "the %s command at 0x%X overlaps another command", k_names[op], pc);
                    ok = 0;
                    break;
                }
            }
            if (!ok) {
                break;
            }
            len[pc] = (uint8_t)l;
            for (j = 0; j < l; j++) {
                covered[pc + j] = 1;
            }
            commands++;
            if (op == 15 || op == 16 || op == 19) {
                unsigned t = rd16(code + pc + 1);

                if (t >= n) {
                    fail(why, why_size, "the %s command at 0x%X targets 0x%X, past the end of the commands", k_names[op], pc, t);
                    ok = 0;
                    break;
                }
                if (op != 19 && t <= pc) {
                    fail(why, why_size, "the %s command at 0x%X targets 0x%X, backwards: jumps and calls may only go forward (a loop could never return to the game)", k_names[op], pc, t);
                    ok = 0;
                    break;
                }
                if (nwork + 1 >= n + 64) {
                    fail(why, why_size, "too many jump targets");
                    ok = 0;
                    break;
                }
                work[nwork] = t;
                owner[nwork++] = 1000u + pc;
                calls += op == 16;
            }
            if (op == 18 || op == 15) {
                break; /* the script ends here, or continues elsewhere */
            }
            pc += l;
        }
    }
    free(len);
    free(covered);
    free(work);
    free(owner);
    if (ok && info != NULL) {
        info->commands = commands;
        info->code_bytes = (uint32_t)n;
        info->calls = calls;
    }
    return ok;
}

int port_events_set(const uint8_t* blob, size_t size)
{
    size_t i, n;

    port_events_init();
    if (!port_events_check(blob, size, NULL, NULL, 0)) {
        return 0;
    }
    n = size - PORT_EVT_TABLE_BYTES;
    for (i = 0; i < PORT_EVT_TABLE_ENTRIES; i++) {
        port_evt_offsets[i] = (u16)rd16(blob + i * 2);
    }
    memset(port_evt_code, 0, sizeof(port_evt_code));
    memcpy(port_evt_code, blob + PORT_EVT_TABLE_BYTES, n);
    return 1;
}

size_t port_events_original(uint8_t* out, size_t cap)
{
    size_t i, total = PORT_EVT_TABLE_BYTES + PORT_EVT_ORIG_CODE;

    if (cap < total) {
        return 0;
    }
    for (i = 0; i < PORT_EVT_TABLE_ENTRIES; i++) {
        out[i * 2] = (uint8_t)(lbl_8017AF80[i] >> 8);
        out[i * 2 + 1] = (uint8_t)lbl_8017AF80[i];
    }
    memcpy(out + PORT_EVT_TABLE_BYTES, lbl_8017AFE8, PORT_EVT_ORIG_CODE);
    return total;
}

size_t port_events_current(uint8_t* out, size_t cap)
{
    size_t i, total = PORT_EVT_TABLE_BYTES + PORT_EVT_CODE_MAX;

    port_events_init();
    if (cap < total) {
        return 0;
    }
    for (i = 0; i < PORT_EVT_TABLE_ENTRIES; i++) {
        out[i * 2] = (uint8_t)(port_evt_offsets[i] >> 8);
        out[i * 2 + 1] = (uint8_t)port_evt_offsets[i];
    }
    memcpy(out + PORT_EVT_TABLE_BYTES, port_evt_code, PORT_EVT_CODE_MAX);
    return total;
}

/* ---- the listing ------------------------------------------------------------------------------------------------------ */

static void list_command(FILE* f, const uint8_t* code, uint32_t pc)
{
    unsigned op = code[pc];
    unsigned i;

    fprintf(f, "  %04X  %-14s", pc, k_names[op]);
    if (op == 15 || op == 16 || op == 19) {
        fprintf(f, " -> %04X", rd16(code + pc + 1));
    } else if (op == 8) {
        unsigned text = rd16(code + pc + 3);

        fprintf(f, " window %u  face %u  message %s", code[pc + 1], code[pc + 2], text == 0xFFFFu ? "none" : "");
        if (text != 0xFFFFu) {
            fprintf(f, "%u", text);
        }
    } else {
        for (i = 0; i < k_operands[op]; i++) {
            fprintf(f, " %02X", code[pc + 1 + i]);
        }
    }
    fputc('\n', f);
}

int port_events_listing(FILE* f, const uint8_t* blob, size_t size)
{
    uint16_t start[PORT_EVT_TABLE_ENTRIES];
    const uint8_t* code;
    size_t n, i;
    uint32_t subs[256];
    size_t nsubs = 0;
    int written = 0;

    if (blob == NULL || size < PORT_EVT_TABLE_BYTES + 1) {
        return 0;
    }
    n = size - PORT_EVT_TABLE_BYTES;
    code = blob + PORT_EVT_TABLE_BYTES;
    for (i = 0; i < PORT_EVT_TABLE_ENTRIES; i++) {
        start[i] = (uint16_t)rd16(blob + i * 2);
    }
    fprintf(f, "# Event scripts of the game (a readable listing of events.bin; names are provisional). Offsets are hexadecimal, from the start of the commands.\n"
               "# Layout of a command: opcode, then its operand bytes; jump, call and mark carry a 16-bit target; talk is: window, face, 16-bit text (message id).\n");
    for (i = 0; i < PORT_EVT_TABLE_ENTRIES; i++) {
        uint32_t pc = start[i];

        fprintf(f, "\nscript %d (table entry %zu) at %04X:\n", (int)i - 1, i, pc);
        while (pc < n) {
            unsigned op = code[pc];
            unsigned l;

            if (op >= EVT_OPS) {
                fprintf(f, "  %04X  ?? opcode %u\n", pc, op);
                break;
            }
            l = 1u + k_operands[op];
            if (pc + l > n) {
                break;
            }
            list_command(f, code, pc);
            written++;
            if (op == 16 && nsubs < 256) {
                uint32_t t = rd16(code + pc + 1);
                size_t k;

                for (k = 0; k < nsubs && subs[k] != t; k++) {
                }
                if (k == nsubs) {
                    subs[nsubs++] = t;
                }
            }
            if (op == 18 || op == 15) {
                break;
            }
            pc += l;
        }
    }
    for (i = 0; i < nsubs; i++) {
        uint32_t pc = subs[i];

        fprintf(f, "\nsubroutine at %04X:\n", pc);
        while (pc < n) {
            unsigned op = code[pc];
            unsigned l;

            if (op >= EVT_OPS) {
                break;
            }
            l = 1u + k_operands[op];
            if (pc + l > n) {
                break;
            }
            list_command(f, code, pc);
            written++;
            if (op == 17 || op == 18 || op == 15) {
                break;
            }
            pc += l;
        }
    }
    return written;
}
