/*
 * Self test of the raw game file conversion (--selftest, called from port_selftest.c): file_convert.c on synthetic
 * mission scripts, and on every mission script (56), terrain file (26) and world map file (26) of the disc, read
 * through the game's own loader (so the hook in dvd_host.c is what is tested) and compared with the raw bytes.
 *
 * The script checks are the invariants the interpreters rely on, taken from their code (script_layout.c says which
 * read each one comes from): message ids index the 4,791-entry text table, jump and branch targets are the offset of a
 * real command (never the second record of a two-record command), unit, base and flag indices are in range, every
 * command has a kind and an opcode the interpreters know. A wrong layout (a 16-bit field taken for two bytes or the
 * other way round) breaks them at once: a swapped message id is above 0x4700, a swapped jump target is not a multiple of
 * 16 plus 0x130.
 */
#include "port_loop.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <dolphin/dvd.h>
#include <game/dvd_file.h>
#include <game/map_types.h>
#include <game/sys_init.h>
#include <game/hub.h>

#include "file_convert.h"
#include "port_arena_check.h"
#include "script_layout.h"

/* Entries of the text message table (text_msg_index is 0x4ADC bytes of u32 offsets in config/GYFEA4/symbols.txt). */
#define MSG_COUNT 4791u
#define CMD_COUNT 0x400u
#define CMD_BASE 0x130u
#define SENTINEL_ENTRY 0xFFF0u /* an entry point that the last script of a story does not have */

static int failures;

static void check(int ok, const char* what)
{
    printf("[selftest] %s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) {
        failures++;
    }
}

static uint16_t be16(const uint8_t* p)
{
    return (uint16_t)(((unsigned)p[0] << 8) | p[1]);
}

static uint32_t be32(const uint8_t* p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static uint16_t host16(const uint8_t* p)
{
    uint16_t v;

    memcpy(&v, p, sizeof(v));
    return v;
}

/* ---- synthetic scripts ------------------------------------------------------------------------------------------ */

static void put16(uint8_t* p, unsigned v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static uint8_t* cmd_at(uint8_t* script, unsigned i)
{
    return script + CMD_BASE + i * 16;
}

static void test_synthetic(void)
{
    uint8_t* raw = (uint8_t*)calloc(1, PORT_LSC_SIZE);
    uint8_t* ref = (uint8_t*)calloc(1, PORT_LSC_SIZE);
    uint8_t* s;
    unsigned fields = 0;
    unsigned i;
    int tail_same = 1;
    int others_same = 1;

    if (raw == NULL || ref == NULL) {
        check(0, "synthetic script: memory");
        return;
    }
    s = raw;
    put16(s + 0x9C, 0x0A47); /* win_msg[0] */
    put16(s + 0xA2, 0x0123); /* lose_msg[0] */
    put16(s + 0xA6, 0xFFFF); /* lose_msg[2] */
    s[0xA8 + 3 * 8 + 2] = 1;
    put16(s + 0xA8 + 3 * 8 + 4, (unsigned)(-1340 & 0xFFFF)); /* placement[3].x */
    put16(s + 0xA8 + 3 * 8 + 6, 1095);                      /* placement[3].z */
    put16(s + 0x128, 0x02F0);
    put16(s + 0x12A, 0x0400);
    for (i = 0; i < CMD_COUNT; i++) {
        cmd_at(s, i)[0] = 0xFF; /* skipped */
    }
    /* 0: marker with a mode */
    cmd_at(s, 0)[0] = 0x4C;
    cmd_at(s, 0)[1] = 0x6B;
    put16(cmd_at(s, 0) + 2, 0x0102);
    /* 1: dialogue: message 0x0A47, bytes 4 and 5, w6 = 8; the tail is stale text */
    cmd_at(s, 1)[0] = 0;
    cmd_at(s, 1)[1] = 22;
    put16(cmd_at(s, 1) + 2, 0x0A47);
    cmd_at(s, 1)[4] = 2;
    cmd_at(s, 1)[5] = 1;
    put16(cmd_at(s, 1) + 6, 8);
    memcpy(cmd_at(s, 1) + 8, "ABCDEFGH", 8);
    /* 2 and 3: opcode 41 and its second record, which looks like a dialogue command */
    cmd_at(s, 2)[0] = 0;
    cmd_at(s, 2)[1] = 41;
    cmd_at(s, 2)[3] = 7;
    cmd_at(s, 3)[0] = 0;
    cmd_at(s, 3)[1] = 22;
    put16(cmd_at(s, 3) + 2, 0x1234);
    /* 4: camera to a point with negative coordinates */
    cmd_at(s, 4)[0] = 0;
    cmd_at(s, 4)[1] = 24;
    put16(cmd_at(s, 4) + 2, (unsigned)(-1000 & 0xFFFF));
    put16(cmd_at(s, 4) + 4, 0);
    put16(cmd_at(s, 4) + 6, 500);
    cmd_at(s, 4)[14] = 30;
    /* 5: goto */
    cmd_at(s, 5)[0] = 0;
    cmd_at(s, 5)[1] = 27;
    put16(cmd_at(s, 5) + 2, 0x02D0);
    /* 6: a no-argument opcode with data in the tail, 7: an opcode that is in no interpreter */
    cmd_at(s, 6)[0] = 0;
    cmd_at(s, 6)[1] = 30;
    put16(cmd_at(s, 6) + 2, 0x4142);
    cmd_at(s, 7)[0] = 0;
    cmd_at(s, 7)[1] = 99;
    put16(cmd_at(s, 7) + 2, 0x4344);
    memcpy(ref, raw, PORT_LSC_SIZE);

    fields = port_script_convert(s);
    {
        const MissionScript* m = (const MissionScript*)s;
        const HubCmd* c1 = (const HubCmd*)cmd_at(s, 1);
        const HubCmd* c4 = (const HubCmd*)cmd_at(s, 4);

        check(m->win_msg[0] == 0x0A47 && m->lose_msg[0] == 0x0123 && m->lose_msg[2] == 0xFFFF && m->win_msg[1] == 0,
              "synthetic script: win/lose message ids read back as host u16 through MissionScript");
        check(m->placement[3].x == -1340 && m->placement[3].z == 1095 && m->placement[3].mode == 1,
              "synthetic script: placement x/z are host s16 (negative value), mode byte unchanged");
        check(host16((const uint8_t*)&m->pad128[0]) == 0x02F0 && m->start_cmd == 0x0400, "synthetic script: the two entry points are host u16");
        check(((const HubCmd*)cmd_at(s, 0))->arg.w[0] == 0x0102 && cmd_at(s, 0)[0] == 0x4C, "synthetic script: marker mode is host u16 (HubCmd.arg.w[0])");
        check(c1->arg.w[0] == 0x0A47 && c1->arg.b[2] == 2 && c1->arg.b[3] == 1 && c1->arg.w[2] == 8,
              "synthetic script: dialogue command read through HubCmd (w[0], b[2], b[3], w[2])");
        check(memcmp(cmd_at(s, 1) + 8, "ABCDEFGH", 8) == 0, "synthetic script: unread tail bytes of a command are untouched");
        check(memcmp(cmd_at(s, 3), cmd_at(ref, 3), 16) == 0 && cmd_at(s, 2)[3] == 7,
              "synthetic script: the second record of opcode 41 is data and is not converted");
        check(((const s16*)c4->arg.w)[0] == -1000 && c4->arg.w[2] == 500 && c4->arg.b[12] == 30, "synthetic script: opcode 24 s16 and u16 fields, trailing byte");
        check(((const HubCmd*)cmd_at(s, 5))->arg.w[0] == 0x02D0, "synthetic script: goto target is host u16");
        check(memcmp(cmd_at(s, 6), cmd_at(ref, 6), 16) == 0 && memcmp(cmd_at(s, 7), cmd_at(ref, 7), 16) == 0,
              "synthetic script: opcodes without a layout row keep their bytes");
        for (i = 8; i < CMD_COUNT; i++) {
            if (memcmp(cmd_at(s, i), cmd_at(ref, i), 16) != 0) {
                others_same = 0;
            }
        }
        check(others_same, "synthetic script: skipped commands are untouched");
        for (i = 0x12C; i < CMD_BASE; i++) {
            if (s[i] != ref[i]) {
                tail_same = 0;
            }
        }
        check(tail_same, "synthetic script: bytes 0x12C to 0x12F (read by nobody) are untouched");
        /* 6 header + 32 placement + 2 entries + marker 1 + dialogue 2 + goto 1 + camera 3 */
        check(fields == 6 + 32 + 2 + 1 + 2 + 1 + 3, "synthetic script: number of converted values");
    }

    memcpy(ref, raw, PORT_LSC_SIZE);
    check(port_file_convert("y01.lsc", raw, PORT_LSC_SIZE - 16, NULL) == PORT_FILE_OTHER && memcmp(raw, ref, PORT_LSC_SIZE) == 0,
          "a script of the wrong size is left alone");
    free(raw);
    free(ref);
}

static void test_classify(void)
{
    check(port_file_classify("y01.lsc") == PORT_FILE_MISSION_SCRIPT && port_file_classify("S22.LSC") == PORT_FILE_MISSION_SCRIPT
              && port_file_classify("dbg.lsc") == PORT_FILE_MISSION_SCRIPT && port_file_classify("DVD:/j11.lsc") == PORT_FILE_MISSION_SCRIPT,
          "classify: mission scripts (any case, with a directory or prefix)");
    check(port_file_classify("map000_map_000.dat") == PORT_FILE_MAP_TERRAIN && port_file_classify("MAP025_MAP_025.DAT") == PORT_FILE_MAP_TERRAIN,
          "classify: terrain files");
    check(port_file_classify("map000W.dat") == PORT_FILE_MAP_WORLD && port_file_classify("MAP025W.DAT") == PORT_FILE_MAP_WORLD, "classify: world map files");
    check(port_file_classify("icon/card_y.bin") == PORT_FILE_OTHER && port_file_classify("Model/MONSTER.MRG") == PORT_FILE_OTHER
              && port_file_classify("map00_map_000.dat") == PORT_FILE_OTHER && port_file_classify("map000W.bin") == PORT_FILE_OTHER
              && port_file_classify("lsc") == PORT_FILE_OTHER && port_file_classify(NULL) == PORT_FILE_OTHER,
          "classify: other files, near misses and NULL are not ours");
}

/* ---- the files of the disc ---------------------------------------------------------------------------------------- */

typedef struct Probe {
    int calls;
    int ok;
    void* dest;
    s32 size;
} Probe;

static void probe_cb(DvdRequest* req, int ok)
{
    Probe* p = (Probe*)req->user;

    p->calls++;
    p->ok = ok;
    p->dest = req->dest;
    p->size = req->size;
}

/* Reads a whole file straight from the disc image (Aurora), no conversion. Returns a malloc block or NULL. */
static uint8_t* read_raw(const char* name, size_t* size)
{
    DVDFileInfo fi;
    uint8_t* buf;

    if (!DVDOpen(name, &fi)) {
        return NULL;
    }
    buf = (uint8_t*)malloc(fi.length + 32);
    if (buf != NULL && DVDReadPrio(&fi, buf, (s32)fi.length, 0, 2) <= 0) {
        free(buf);
        buf = NULL;
    }
    *size = fi.length;
    DVDClose(&fi);
    return buf;
}

/* Reads a file through the game's loader as a category 4 request (what the map scene and the hub do). */
static uint8_t* load_game(const char* name, int id, s32* size)
{
    Probe p = { 0 };

    if (dvd_request_queue_simple(0x40000000 | id, name, NULL, -1, probe_cb, &p) == NULL) {
        return NULL;
    }
    port_dvd_pump();
    if (p.calls != 1 || !p.ok) {
        return NULL;
    }
    *size = p.size;
    return (uint8_t*)p.dest;
}

static unsigned violations;

static void bad(const char* name, unsigned cmd, const char* fmt, ...)
{
    va_list ap;

    violations++;
    if (violations <= 24) {
        printf("[files] %s command %u: ", name, cmd);
        va_start(ap, fmt);
        vprintf(fmt, ap);
        va_end(ap);
        printf("\n");
    }
}

/* A command offset (as in a jump or branch field): the file offset of a command record that is not the second record of
 * a two-record command. */
static int valid_target(unsigned v, const uint8_t* cont)
{
    return v >= CMD_BASE && v < CMD_BASE + CMD_COUNT * 16 && ((v - CMD_BASE) & 15) == 0 && !cont[(v - CMD_BASE) >> 4];
}

typedef struct ScriptTotals {
    unsigned scripts, commands, fields, markers, skipped, noargs, two_record, header_values;
    unsigned per_op[256];
} ScriptTotals;

/* Checks the converted script `s` against the raw bytes `raw` and the interpreters' invariants. */
static void check_script(const char* name, const uint8_t* s, const uint8_t* raw, ScriptTotals* t)
{
    uint8_t cont[CMD_COUNT];
    uint8_t touched[PORT_LSC_SIZE];
    const MissionScript* m = (const MissionScript*)s;
    unsigned i;
    unsigned o;

    memset(cont, 0, sizeof(cont));
    memset(touched, 0, sizeof(touched));
    t->scripts++;

    /* The second records of two-record commands (found by the same walk the converter uses, on the raw bytes). */
    for (i = 0; i < CMD_COUNT;) {
        const uint8_t* c = raw + CMD_BASE + i * 16;
        unsigned step = 1;

        if (c[0] == 0) {
            const PortScriptOp* op = port_script_op(c[1]);

            if (op != NULL && op->extra_cmds != 0) {
                unsigned e;

                for (e = 1; e <= op->extra_cmds; e++) {
                    if (i + e < CMD_COUNT) {
                        cont[i + e] = 1;
                    } else {
                        bad(name, i, "op %u needs %u more records but the script ends", c[1], op->extra_cmds);
                    }
                }
                step += op->extra_cmds;
                t->two_record++;
            }
        }
        i += step;
    }

    /* Header values. */
    for (i = 0; i < 3; i++) {
        unsigned w = m->win_msg[i];
        unsigned l = m->lose_msg[i];

        if (w != 0xFFFF && w >= MSG_COUNT) {
            bad(name, 0, "win_msg[%u] = 0x%X is not a message id", i, w);
        }
        if (l != 0xFFFF && l >= MSG_COUNT) {
            bad(name, 0, "lose_msg[%u] = 0x%X is not a message id", i, l);
        }
        if (w != be16(raw + offsetof(MissionScript, win_msg) + 2 * i) || l != be16(raw + offsetof(MissionScript, lose_msg) + 2 * i)) {
            bad(name, 0, "message ids differ from the raw big-endian values");
        }
        memset(touched + offsetof(MissionScript, win_msg) + 2 * i, 1, 2);
        memset(touched + offsetof(MissionScript, lose_msg) + 2 * i, 1, 2);
        t->header_values += 2;
    }
    for (i = 0; i < MAP_SIDES * MAP_UNITS_PER_SIDE; i++) {
        const ScriptPlacement* pl = &m->placement[i];
        const uint8_t* r = raw + offsetof(MissionScript, placement) + i * sizeof(ScriptPlacement);

        if (pl->x != (s16)be16(r + 4) || pl->z != (s16)be16(r + 6)) {
            bad(name, 0, "placement[%u] x/z differ from the raw values", i);
        }
        if (pl->mode == 0 && pl->base >= 8) {
            bad(name, 0, "placement[%u] garrisoned in base %u", i, pl->base);
        }
        if (pl->mode == 1 && (pl->x < -1440 || pl->x > 1440 || pl->z < -1440 || pl->z > 1440)) {
            bad(name, 0, "placement[%u] outside the 90 x 32 map: (%d, %d)", i, pl->x, pl->z);
        }
        memset(touched + offsetof(MissionScript, placement) + i * sizeof(ScriptPlacement) + 4, 1, 4);
        t->header_values += 2;
    }
    {
        unsigned ea = host16(&m->pad128[0]);
        unsigned eb = m->start_cmd;

        /* The last script of each story has no entry points: A is 0xFFF0 and B is 0 (never turned into a command index). */
        if (ea != SENTINEL_ENTRY && ea != 0 && !valid_target(ea, cont)) {
            bad(name, 0, "entry A 0x%X is not a command", ea);
        }
        if (eb != SENTINEL_ENTRY && eb != 0 && !valid_target(eb, cont)) {
            bad(name, 0, "entry B 0x%X is not a command", eb);
        }
        memset(touched + offsetof(MissionScript, pad128), 1, 4);
        t->header_values += 2;
    }

    /* Commands. */
    for (i = 0; i < CMD_COUNT; i++) {
        const uint8_t* c = s + CMD_BASE + i * 16;
        const uint8_t* rc = raw + CMD_BASE + i * 16;
        unsigned kind = c[0];

        if (cont[i]) {
            continue; /* data of the previous command */
        }
        t->commands++;
        if (kind == 0xFF) {
            t->skipped++;
        } else if (kind == PORT_SCRIPT_KIND_MARKER) {
            t->markers++;
            if (host16(c + 2) != be16(rc + 2)) {
                bad(name, i, "marker mode differs from the raw value");
            }
            memset(touched + CMD_BASE + i * 16 + 2, 1, 2);
            t->fields++;
        } else if (kind == 0) {
            unsigned opn = c[1];
            const PortScriptOp* op = port_script_op(opn);

            t->per_op[opn]++;
            if (op == NULL) {
                if (opn != 0 && opn != 15 && opn != 16 && opn != 17 && opn != 30 && opn != 31) {
                    bad(name, i, "opcode %u is in neither interpreter's layout", opn);
                }
                t->noargs++;
                continue;
            }
            for (o = 0; o < op->nfields; o++) {
                const PortScriptField* f = &op->fields[o];
                unsigned v;

                if (f->width == SW_B) {
                    v = c[f->off];
                } else {
                    v = host16(c + f->off);
                    if (v != be16(rc + f->off)) {
                        bad(name, i, "op %u offset %u differs from the raw big-endian value", opn, f->off);
                    }
                    memset(touched + CMD_BASE + i * 16 + f->off, 1, 2);
                    t->fields++;
                }
                switch (f->sem) {
                case SEM_MSG:
                    if (v != 0xFFFF && v >= MSG_COUNT) {
                        bad(name, i, "op %u message id 0x%X is not in the text table", opn, v);
                    }
                    break;
                case SEM_JUMP:
                    if (!valid_target(v, cont)) {
                        bad(name, i, "op %u goto target 0x%X is not a command", opn, v);
                    }
                    break;
                case SEM_BRANCH:
                    if (v != 0 && v != 0xFFFF && !valid_target(v, cont)) {
                        bad(name, i, "op %u branch target 0x%X is not a command", opn, v);
                    }
                    break;
                case SEM_FLAG:
                    if (v >= 16) {
                        bad(name, i, "op %u flag index %u", opn, v);
                    }
                    break;
                case SEM_SIDE:
                    if (v > 1) {
                        bad(name, i, "op %u side %u", opn, v);
                    }
                    break;
                case SEM_UNIT:
                    if (v >= 8) {
                        bad(name, i, "op %u unit index %u", opn, v);
                    }
                    break;
                case SEM_UNIT_ANY:
                    if (v >= 8 && v != 0xFF) {
                        bad(name, i, "op %u unit index %u", opn, v);
                    }
                    break;
                case SEM_NODE:
                    if (v >= 8) {
                        bad(name, i, "op %u base index %u", opn, v);
                    }
                    break;
                case SEM_ARENA: {
                    /* the mod loader refuses scripts with an arena no battle can use, strictly: so every disc script must pass the rule */
                    char why[300];

                    if (v != PORT_ENGAGE_TERRAIN && !port_arena_usable((int)v, why, sizeof(why))) {
                        bad(name, i, "op %u arena %u: %s", opn, v, why);
                    }
                    break;
                }
                default:
                    break;
                }
            }
        } else {
            bad(name, i, "kind 0x%02X is not a command (0, 0x4C marker, 0xFF skipped)", kind);
        }
    }

    /* Nothing but the listed fields changed. */
    for (o = 0; o < PORT_LSC_SIZE; o++) {
        if (!touched[o] && s[o] != raw[o]) {
            bad(name, 0, "byte 0x%X changed but is in no listed field", o);
            break;
        }
    }
}

static void test_scripts(void)
{
    static const struct {
        char letter;
        int count;
    } sets[] = { { 'y', 23 }, { 's', 22 }, { 'j', 11 } };
    ScriptTotals t;
    unsigned files = 0;
    unsigned missing = 0;
    unsigned wrong_size = 0;
    unsigned op;
    unsigned used = 0;
    unsigned k;
    int n;

    memset(&t, 0, sizeof(t));
    violations = 0;
    for (k = 0; k < sizeof(sets) / sizeof(sets[0]); k++) {
        for (n = 1; n <= sets[k].count; n++) {
            char name[16];
            size_t raw_size = 0;
            s32 size = 0;
            uint8_t* raw;
            uint8_t* conv;

            snprintf(name, sizeof(name), "%c%02d.lsc", sets[k].letter, n);
            raw = read_raw(name, &raw_size);
            conv = load_game(name, (int)(k * 32 + n), &size);
            if (raw == NULL || conv == NULL) {
                missing++;
                free(raw);
                if (conv != NULL) {
                    game_free(conv);
                }
                continue;
            }
            if (raw_size != PORT_LSC_SIZE || size != (s32)PORT_LSC_SIZE) {
                wrong_size++;
            } else {
                check_script(name, conv, raw, &t);
                files++;
            }
            free(raw);
            game_free(conv);
        }
    }
    for (op = 0; op < 256; op++) {
        if (t.per_op[op] != 0) {
            used++;
        }
    }
    printf("[files] %u scripts: %u commands (%u opcodes used, %u skipped, %u markers, %u without arguments, %u two-record), %u 16-bit command fields, %u header values, %u violation(s)\n",
           t.scripts, t.commands, used, t.skipped, t.markers, t.noargs, t.two_record, t.fields, t.header_values, violations);
    check(missing == 0 && wrong_size == 0 && files == 56, "all 56 mission scripts (y01..y23, s01..s22, j01..j11) load through the game's loader, 0x4130 bytes each");
    check(violations == 0, "mission scripts: every message id, jump target, unit/base/flag index and kind/opcode is valid after conversion");
    {
        printf("[files] opcode table rows no script of the disc uses:");
        for (op = 0; op < port_script_op_count(); op++) {
            if (t.per_op[port_script_op_at(op)->op] == 0) {
                printf(" %u", port_script_op_at(op)->op);
            }
        }
        printf("\n");
    }
}

static void test_maps(void)
{
    unsigned bad_files = 0;
    unsigned worlds = 0;
    unsigned terrains = 0;
    float lo = 1e9f;
    float hi = -1e9f;
    int n;

    for (n = 0; n < 26; n++) {
        char name[32];
        size_t raw_size = 0;
        s32 size = 0;
        uint8_t* raw;
        uint8_t* conv;
        unsigned i;

        snprintf(name, sizeof(name), "map%03d_map_%03d.dat", n, n);
        raw = read_raw(name, &raw_size);
        conv = load_game(name, 0x100 + n, &size);
        if (raw == NULL || conv == NULL || raw_size != PORT_TERRAIN_SIZE || size != (s32)PORT_TERRAIN_SIZE) {
            bad_files++;
        } else {
            int ok = 1;

            for (i = 0; i < 91 * 91; i++) {
                float f;
                uint32_t bits = be32(raw + 4 * i);
                float want;

                memcpy(&want, &bits, 4);
                memcpy(&f, conv + 4 * i, 4);
                if (memcmp(&f, &want, 4) != 0 || !isfinite(f) || f < -1000.0f || f > 1000.0f) {
                    ok = 0;
                    break;
                }
                lo = f < lo ? f : lo;
                hi = f > hi ? f : hi;
            }
            if (memcmp(raw + PORT_TERRAIN_HEIGHT_BYTES, conv + PORT_TERRAIN_HEIGHT_BYTES, PORT_TERRAIN_SIZE - PORT_TERRAIN_HEIGHT_BYTES) != 0) {
                ok = 0;
            }
            if (!ok) {
                bad_files++;
                printf("[files] %s: heights or ids differ\n", name);
            }
            terrains++;
        }
        free(raw);
        if (conv != NULL) {
            game_free(conv);
        }

        snprintf(name, sizeof(name), "map%03dW.dat", n);
        raw = read_raw(name, &raw_size);
        conv = load_game(name, 0x200 + n, &size);
        if (raw == NULL || conv == NULL || raw_size != PORT_WORLD_SIZE || size != (s32)PORT_WORLD_SIZE) {
            bad_files++;
        } else {
            int ok = 1;

            for (i = 0; i < PORT_WORLD_SIZE / 4; i++) {
                float f;
                uint32_t bits = be32(raw + 4 * i);
                float want;

                memcpy(&want, &bits, 4);
                memcpy(&f, conv + 4 * i, 4);
                if (memcmp(&f, &want, 4) != 0 || !isfinite(f) || f < -2000.0f || f > 2000.0f) {
                    ok = 0;
                    break;
                }
            }
            if (!ok) {
                bad_files++;
                printf("[files] %s: values differ\n", name);
            }
            worlds++;
        }
        free(raw);
        if (conv != NULL) {
            game_free(conv);
        }
    }
    printf("[files] %u terrain files: heights %.2f to %.2f; %u world map files\n", terrains, lo, hi, worlds);
    check(bad_files == 0 && terrains == 26 && worlds == 26,
          "26 terrain files (91 x 91 finite f32 heights equal the raw big-endian values, ids and tail untouched) and 26 world map files load and convert");
}

int port_selftest_files(void)
{
    failures = 0;
    test_classify();
    test_synthetic();
    test_scripts();
    test_maps();
    return failures;
}
