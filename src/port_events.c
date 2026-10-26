/*
 * The event scripts of the game, read from the disc image, with a mod's replacement. See port_events.h.
 */
#include "port_events.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include <dolphin/types.h>

/* The configure-time copy of the block (dol_data_gen.c, generated from the user's main.dol): the offset table and the commands. Used
 * only when the disc's own main.dol cannot be read (or its player code is unknown). */
extern u16 evt_offsets[];
extern u8 evt_commands[];

/* Aurora: the main.dol of the opened disc image (NULL before aurora_dvd_open). */
const u8* DVDGetDOLLocation(s32* out_size);

#define PORT_EVT_ORIG_CODE 0x60D0 /* config/GYFEA4/symbols.txt: evt_commands is 0x60D0 bytes */

/* What unit_800CFFBC.c reads (CMake renames its evt_offsets / evt_commands to these; the ids through the TARGET_PC names below). */
u16 port_evt_offsets[PORT_EVT_MAX_ENTRIES];
u8 port_evt_code[PORT_EVT_CODE_MAX + 32];
const u32* port_evt_ids;        /* NULL: the player's compiled table */
int port_evt_count = PORT_EVT_RETAIL_SCRIPTS;
const u32* port_evt_light_ids;  /* the 51 ids the 3D pass reads (the disc's 0x801810B8) */

static u32 g_ids[PORT_EVT_MAX_SCRIPTS + 3];
static u32 g_light_ids[PORT_EVT_RETAIL_SCRIPTS];
static uint8_t* g_start;        /* the start-up block as a file image (malloc'd) */
static size_t g_start_size;
static PortEventsSource g_source;
static int g_start_scripts = PORT_EVT_RETAIL_SCRIPTS;
static int g_ready;

static unsigned rd16(const uint8_t* p)
{
    return ((unsigned)p[0] << 8) | p[1];
}

static uint32_t rd32(const uint8_t* p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static void wr16(uint8_t* p, unsigned v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static void wr32(uint8_t* p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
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

/* ---- the two file formats --------------------------------------------------------------------------------------------- */

static uint32_t rounds3(uint32_t n) { return (n + 2) / 3; }
static uint32_t al4(uint32_t v) { return (v + 3u) & ~3u; }

typedef struct Parsed {
    int n;                 /* scripts with an id */
    const uint8_t* table;  /* n + 1 big-endian u16 */
    const uint8_t* ids;    /* n big-endian u32, or NULL (the retail format: the disc's ids) */
    const uint8_t* code;
    size_t code_n;
    int extended;
} Parsed;

static int parse_blob(const uint8_t* blob, size_t size, Parsed* p, char* why, size_t why_size)
{
    memset(p, 0, sizeof(*p));
    if (blob != NULL && size >= 4 && memcmp(blob, "FKEV", 4) == 0) {
        uint32_t n, cmd, area, ids_b, tab_b;

        if (size < PORT_EVT_EXT_HEADER) {
            fail(why, why_size, "an extended block (FKEV) has a 16-byte header; this file has %zu bytes", size);
            return 0;
        }
        n = rd16(blob + 6);
        cmd = rd32(blob + 8);
        area = rd32(blob + 12);
        if (blob[4] != 1 || n < PORT_EVT_RETAIL_SCRIPTS || n > PORT_EVT_MAX_SCRIPTS) {
            fail(why, why_size, "an extended block (FKEV) of version 1 with 51 to 255 scripts is needed (version %u, %u scripts)", blob[4], n);
            return 0;
        }
        ids_b = 12u * rounds3(n);
        tab_b = al4(2u * (n + 1u));
        if (cmd == 0 || cmd > PORT_EVT_CODE_MAX || area != PORT_EVT_EXT_HEADER + ids_b + tab_b + al4(cmd) || area != size) {
            fail(why, why_size, "the extended block's sizes do not agree (header says %u bytes of commands in %u bytes; the file has %zu)", cmd, area,
                 size);
            return 0;
        }
        p->n = (int)n;
        p->ids = blob + PORT_EVT_EXT_HEADER;
        p->table = p->ids + ids_b;
        p->code = p->table + tab_b;
        p->code_n = cmd;
        p->extended = 1;
        return 1;
    }
    if (blob == NULL || size < PORT_EVT_TABLE_BYTES + 1) {
        fail(why, why_size, "the file is %zu bytes; it must hold the 52-entry offset table (104 bytes) and at least one command", size);
        return 0;
    }
    if (size - PORT_EVT_TABLE_BYTES > PORT_EVT_CODE_MAX) {
        fail(why, why_size, "%zu bytes of commands: offsets are 16 bits, at most %d bytes can be addressed", size - PORT_EVT_TABLE_BYTES, PORT_EVT_CODE_MAX);
        return 0;
    }
    p->n = PORT_EVT_RETAIL_SCRIPTS;
    p->table = blob;
    p->code = blob + PORT_EVT_TABLE_BYTES;
    p->code_n = size - PORT_EVT_TABLE_BYTES;
    return 1;
}

/* Writes a file image: the retail format when n is 51 and the commands fit 0x60D0 bytes (padded to it), else the extended one. */
static size_t make_image(int n, const u16* table, const u32* ids, const uint8_t* code, size_t code_n, int force_ext, uint8_t* out, size_t cap)
{
    size_t i;

    if (!force_ext && n == PORT_EVT_RETAIL_SCRIPTS && code_n <= PORT_EVT_ORIG_CODE) {
        size_t total = PORT_EVT_TABLE_BYTES + PORT_EVT_ORIG_CODE;

        if (cap < total) {
            return 0;
        }
        memset(out, 0, total);
        for (i = 0; i < PORT_EVT_TABLE_ENTRIES; i++) {
            wr16(out + i * 2, table[i]);
        }
        memcpy(out + PORT_EVT_TABLE_BYTES, code, code_n);
        return total;
    } else {
        uint32_t ids_b = 12u * rounds3((uint32_t)n), tab_b = al4(2u * ((uint32_t)n + 1u));
        size_t total = PORT_EVT_EXT_HEADER + ids_b + tab_b + al4((uint32_t)code_n);
        uint8_t* q;

        if (cap < total || n > PORT_EVT_MAX_SCRIPTS) {
            return 0;
        }
        memset(out, 0, total);
        memcpy(out, "FKEV", 4);
        out[4] = 1;
        wr16(out + 6, (unsigned)n);
        wr32(out + 8, (uint32_t)code_n);
        wr32(out + 12, (uint32_t)total);
        q = out + PORT_EVT_EXT_HEADER;
        for (i = 0; i < 3u * rounds3((uint32_t)n); i++) {
            wr32(q + i * 4, i < (size_t)n ? ids[i] : 0xFFFFFFFFu);
        }
        q += ids_b;
        for (i = 0; i <= (size_t)n; i++) {
            wr16(q + i * 2, table[i]);
        }
        memcpy(q + tab_b, code, code_n);
        return total;
    }
}

/* ---- the disc's main.dol ---------------------------------------------------------------------------------------------- */

/* The player's reads of the tables (evt_cmd_mark mark, evt_cmd_call call, evt_cmd_jump jump, evt_start start, evt_start_id start by id)
 * and their retail words; the toolkit's code patch changes only the 16-bit immediates. */
static const uint32_t k_site_addr[15] = { 0x800D2074u, 0x800D2084u, 0x800D2110u, 0x800D211Cu, 0x800D2138u, 0x800D2148u, 0x800D34D0u, 0x800D34F8u,
                                          0x800D3508u, 0x800D3510u, 0x800D3518u, 0x800D3794u, 0x800D37A0u, 0x800D37A4u, 0x800D37E4u };
static const uint32_t k_site_word[15] = { 0x3CC08018u, 0x38C6AFE8u, 0x3CA08018u, 0x3805AFE8u, 0x3CA08018u, 0x3865AFE8u, 0x2C1D0033u, 0x3C808018u,
                                          0x3884AF80u, 0x3C608018u, 0x3803AFE8u, 0x3C808018u, 0x38000011u, 0x388410B8u, 0x2C050033u };
#define EVT_AREA_END 0x80148EBCu /* end of the text bank's region, where the code patch puts its area */

static long dol_off(const uint8_t* dol, size_t size, uint32_t addr, uint32_t len)
{
    int i;

    if (dol == NULL || size < 0x100) {
        return -1;
    }
    for (i = 0; i < 18; i++) {
        uint32_t off = rd32(dol + i * 4), a = rd32(dol + 0x48 + i * 4), n = rd32(dol + 0x90 + i * 4);

        if (n != 0 && addr >= a && addr - a < n && len <= n - (addr - a) && (size_t)off + (addr - a) + len <= size) {
            return (long)(off + (addr - a));
        }
    }
    return -1;
}

static uint32_t pair_addr(const uint32_t* w, int hi, int lo)
{
    return ((w[hi] & 0xFFFFu) << 16) + (uint32_t)(int32_t)(int16_t)(w[lo] & 0xFFFFu);
}

int port_events_from_dol(const uint8_t* dol, size_t size, uint8_t* out, size_t cap, size_t* out_size, uint32_t light_ids[51], char* why,
                         size_t why_size)
{
    uint32_t w[15], n, cmd_addr, tab_addr, ids_addr;
    int i, retail = 1;
    long o, lo;

    if (why != NULL && why_size > 0) {
        why[0] = '\0';
    }
    for (i = 0; i < 15; i++) {
        o = dol_off(dol, size, k_site_addr[i], 4);
        if (o < 0) {
            fail(why, why_size, "main.dol does not hold the cut-scene player's code (0x%08X)", k_site_addr[i]);
            return 0;
        }
        w[i] = rd32(dol + o);
        retail = retail && w[i] == k_site_word[i];
        if ((w[i] & 0xFFFF0000u) != (k_site_word[i] & 0xFFFF0000u)) {
            fail(why, why_size, "the cut-scene player's instruction at 0x%08X is %08X, neither the game's own nor the toolkit's code patch", k_site_addr[i],
                 w[i]);
            return 0;
        }
    }
    lo = dol_off(dol, size, 0x801810B8u, 51 * 4);
    if (lo < 0) {
        fail(why, why_size, "main.dol does not hold the id table at 0x801810B8");
        return 0;
    }
    if (light_ids != NULL) {
        for (i = 0; i < 51; i++) {
            light_ids[i] = rd32(dol + lo + i * 4);
        }
    }
    if (retail) {
        long t = dol_off(dol, size, 0x8017AF80u, PORT_EVT_TABLE_BYTES), c = dol_off(dol, size, 0x8017AFE8u, PORT_EVT_ORIG_CODE);
        u16 table[PORT_EVT_TABLE_ENTRIES];
        u32 ids[51];

        if (t < 0 || c < 0) {
            fail(why, why_size, "main.dol does not hold the cut-scene block at 0x8017AF80");
            return 0;
        }
        for (i = 0; i < PORT_EVT_TABLE_ENTRIES; i++) {
            table[i] = (u16)rd16(dol + t + i * 2);
        }
        for (i = 0; i < 51; i++) {
            ids[i] = rd32(dol + lo + i * 4);
        }
        *out_size = make_image(51, table, ids, dol + c, PORT_EVT_ORIG_CODE, 0, out, cap);
        if (*out_size == 0) {
            fail(why, why_size, "no room for the block");
            return 0;
        }
        return 51;
    }
    /* the code patch: four reads of the command base agree, the two counts and the search rounds agree, and the area header matches */
    cmd_addr = pair_addr(w, 9, 10);
    tab_addr = pair_addr(w, 7, 8);
    ids_addr = pair_addr(w, 11, 13);
    n = w[6] & 0xFFFFu;
    if (pair_addr(w, 0, 1) != cmd_addr || pair_addr(w, 2, 3) != cmd_addr || pair_addr(w, 4, 5) != cmd_addr || (w[14] & 0xFFFFu) != n ||
        (w[12] & 0xFFFFu) != rounds3(n) || n < PORT_EVT_RETAIL_SCRIPTS || n > PORT_EVT_MAX_SCRIPTS) {
        fail(why, why_size, "the cut-scene player's code is changed in a way the port does not know (not the toolkit's code patch)");
        return 0;
    }
    {
        uint32_t area = ids_addr - PORT_EVT_EXT_HEADER, size_a;
        long ao = dol_off(dol, size, area, PORT_EVT_EXT_HEADER);
        Parsed p;

        if (ao < 0 || memcmp(dol + ao, "FKEV", 4) != 0) {
            fail(why, why_size, "the code patch's area at 0x%08X has no FKEV header", area);
            return 0;
        }
        size_a = rd32(dol + ao + 12);
        if (area + size_a != EVT_AREA_END || dol_off(dol, size, area, size_a) != ao || !parse_blob(dol + ao, size_a, &p, why, why_size) ||
            (uint32_t)p.n != n || area + (uint32_t)(p.table - (dol + ao)) != tab_addr || area + (uint32_t)(p.code - (dol + ao)) != cmd_addr) {
            fail(why, why_size, "the code patch's area at 0x%08X does not match its instructions", area);
            return 0;
        }
        if (cap < size_a) {
            fail(why, why_size, "no room for the block");
            return 0;
        }
        memcpy(out, dol + ao, size_a);
        *out_size = size_a;
        return (int)n;
    }
}

/* ---- start-up and install --------------------------------------------------------------------------------------------- */

static void install_parsed(const Parsed* p)
{
    int i;

    memset(port_evt_offsets, 0, sizeof(port_evt_offsets));
    for (i = 0; i <= p->n; i++) {
        port_evt_offsets[i] = (u16)rd16(p->table + i * 2);
    }
    memset(port_evt_code, 0, sizeof(port_evt_code));
    memcpy(port_evt_code, p->code, p->code_n);
    if (p->ids != NULL) {
        for (i = 0; i < p->n; i++) {
            g_ids[i] = rd32(p->ids + i * 4);
        }
    } else {
        /* the retail format: the start-up block's first 51 ids (the disc's) */
        for (i = 0; i < PORT_EVT_RETAIL_SCRIPTS; i++) {
            g_ids[i] = g_light_ids[i];
        }
    }
    port_evt_count = p->n;
}

/* The start-up block: the disc's main.dol, or the configure-time copy. */
static void load_start(void)
{
    s32 dsz = 0;
    const char* env = getenv("PORT_EVENTS");
    const char* env_all = getenv("PORT_DOLDATA");
    /* PORT_EVENTS=build (or PORT_DOLDATA=build, all the DOL data): the configure-time copy */
    const u8* dol = (env != NULL && strcmp(env, "build") == 0) || (env_all != NULL && strcmp(env_all, "build") == 0) ? NULL : DVDGetDOLLocation(&dsz);
    char why[240];
    size_t n = 0;
    int scripts;

    free(g_start);
    g_start = (uint8_t*)malloc(PORT_EVT_FILE_MAX);
    if (g_start == NULL) {
        abort();
    }
    scripts = dol != NULL && dsz > 0 ? port_events_from_dol(dol, (size_t)dsz, g_start, PORT_EVT_FILE_MAX, &n, g_light_ids, why, sizeof(why)) : 0;
    if (scripts > 0) {
        g_start_size = n;
        g_start_scripts = scripts;
        g_source = memcmp(g_start, "FKEV", 4) == 0 ? PORT_EVT_FROM_DISC_EXT : PORT_EVT_FROM_DISC;
        if (g_source == PORT_EVT_FROM_DISC_EXT) {
            printf("[events] the disc's main.dol has the code patch \"More cut-scene numbers\": %d cut-scenes, %u bytes of commands\n", scripts,
                   rd32(g_start + 8));
        }
        port_evt_ids = g_ids;
        port_evt_light_ids = g_light_ids;
        return;
    }
    if (dol != NULL) {
        printf("[events] the disc's cut-scenes are not used: %s; the configure-time copy of main.dol is\n", why);
    }
    /* the configure-time copy (its ids: the player's compiled table) */
    memset(g_start, 0, PORT_EVT_TABLE_BYTES + PORT_EVT_ORIG_CODE);
    {
        int i;

        for (i = 0; i < PORT_EVT_TABLE_ENTRIES; i++) {
            wr16(g_start + i * 2, evt_offsets[i]);
        }
    }
    memcpy(g_start + PORT_EVT_TABLE_BYTES, evt_commands, PORT_EVT_ORIG_CODE);
    g_start_size = PORT_EVT_TABLE_BYTES + PORT_EVT_ORIG_CODE;
    g_start_scripts = PORT_EVT_RETAIL_SCRIPTS;
    g_source = PORT_EVT_FROM_BUILD;
    port_evt_ids = NULL;
    port_evt_light_ids = NULL;
}

void port_events_reset(void)
{
    Parsed p;

    if (g_start == NULL) {
        load_start();
    }
    if (!parse_blob(g_start, g_start_size, &p, NULL, 0)) {
        return; /* cannot happen: the start-up block was made here */
    }
    install_parsed(&p);
    if (g_source == PORT_EVT_FROM_BUILD) {
        port_evt_ids = NULL;
        port_evt_count = PORT_EVT_RETAIL_SCRIPTS;
    }
}

void port_events_init(void)
{
    if (g_ready) {
        return;
    }
    port_events_reset();
    g_ready = 1;
}

PortEventsSource port_events_source(void)
{
    port_events_init();
    return g_source;
}

int port_events_disc_scripts(void)
{
    port_events_init();
    return g_start_scripts;
}

/* ---- the commands ----------------------------------------------------------------------------------------------------- */

#define EVT_OPS 21

/* Operand bytes of each opcode: what the handler of evt_cmd_table[op] consumes (it returns pc + 1 + this). Confirmed against all 5,909
 * commands of the retail scripts: every command of every script decodes, all jump, call and mark targets are command starts, and every
 * script ends with opcode 18. */
static const uint8_t k_operands[EVT_OPS] = { 4, 2, 2, 4, 4, 3, 2, 8, 4, 9, 3, 4, 3, 2, 6, 2, 2, 0, 0, 2, 1 };

/* Provisional names, from what the handlers do (decomp names are for later). */
static const char* const k_names[EVT_OPS] = {
    "model",  "unload", "sync",  "screen", "anim",     "mask",  "scene", "effect",  "talk", "window", "curtain",
    "curtain_color", "screen_fade", "sound", "music", "jump", "call",  "return", "end",  "mark", "shadow",
};

int port_events_check(const uint8_t* blob, size_t size, PortEventsInfo* info, char* why, size_t why_size)
{
    uint16_t start[PORT_EVT_MAX_ENTRIES];
    Parsed pb;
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
    if (!parse_blob(blob, size, &pb, why, why_size)) {
        return 0;
    }
    n = pb.code_n;
    code = pb.code;
    for (i = 0; i <= (size_t)pb.n; i++) {
        start[i] = (uint16_t)rd16(pb.table + i * 2);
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
    for (i = 0; i <= (size_t)pb.n; i++) {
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
        info->scripts = (uint32_t)pb.n;
        info->extended = pb.extended;
    }
    return ok;
}

int port_events_set(const uint8_t* blob, size_t size)
{
    Parsed p;

    port_events_init();
    if (!port_events_check(blob, size, NULL, NULL, 0) || !parse_blob(blob, size, &p, NULL, 0)) {
        return 0;
    }
    install_parsed(&p);
    if (g_source == PORT_EVT_FROM_BUILD && p.ids == NULL) {
        port_evt_ids = NULL; /* the configure-time block: the player's compiled ids */
    } else {
        port_evt_ids = g_ids;
    }
    return 1;
}

size_t port_events_original(uint8_t* out, size_t cap)
{
    port_events_init();
    if (cap < g_start_size) {
        return 0;
    }
    memcpy(out, g_start, g_start_size);
    return g_start_size;
}

size_t port_events_current(uint8_t* out, size_t cap)
{
    size_t i;

    port_events_init();
    if (port_evt_count == PORT_EVT_RETAIL_SCRIPTS) {
        size_t total = PORT_EVT_TABLE_BYTES + PORT_EVT_CODE_MAX;

        if (cap < total) {
            return 0;
        }
        for (i = 0; i < PORT_EVT_TABLE_ENTRIES; i++) {
            wr16(out + i * 2, port_evt_offsets[i]);
        }
        memcpy(out + PORT_EVT_TABLE_BYTES, port_evt_code, PORT_EVT_CODE_MAX);
        return total;
    } else {
        size_t code_n = PORT_EVT_CODE_MAX;

        while (code_n > 0 && port_evt_code[code_n - 1] == 0) {
            code_n--;
        }
        return make_image(port_evt_count, port_evt_offsets, port_evt_ids != NULL ? port_evt_ids : g_ids, port_evt_code, code_n, 1, out, cap);
    }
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
    uint16_t start[PORT_EVT_MAX_ENTRIES];
    const uint8_t* code;
    size_t n, i;
    uint32_t subs[256];
    size_t nsubs = 0;
    int written = 0;
    Parsed pb;

    if (!parse_blob(blob, size, &pb, NULL, 0)) {
        return 0;
    }
    n = pb.code_n;
    code = pb.code;
    for (i = 0; i <= (size_t)pb.n; i++) {
        start[i] = (uint16_t)rd16(pb.table + i * 2);
    }
    fprintf(f, "# Event scripts of the game (a readable listing of events.bin; names are provisional). Offsets are hexadecimal, from the start of the commands.\n"
               "# Layout of a command: opcode, then its operand bytes; jump, call and mark carry a 16-bit target; talk is: window, face, 16-bit text (message id).\n");
    if (pb.extended) {
        fprintf(f, "# Extended block (the toolkit's code patch \"More cut-scene numbers\"): %d scripts.\n", pb.n);
    }
    for (i = 0; i <= (size_t)pb.n; i++) {
        uint32_t pc = start[i];

        if (pb.ids != NULL && i > 0) {
            uint32_t id = rd32(pb.ids + (i - 1) * 4);

            fprintf(f, "\nscript %d (table entry %zu, id %u/%u) at %04X:\n", (int)i - 1, i, id / 10000u, id % 10000u, pc);
        } else {
            fprintf(f, "\nscript %d (table entry %zu) at %04X:\n", (int)i - 1, i, pc);
        }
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
