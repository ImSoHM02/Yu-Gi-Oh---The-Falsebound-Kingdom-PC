/*
 * Host-layout conversion of mission scripts, terrain files and world map files. See file_convert.h and
 * port/docs/file-conversion.md.
 */
#include "file_convert.h"

#include <ctype.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include <game/map_types.h>

#include "script_layout.h"

/* ---- in-place swaps ---------------------------------------------------------------------------------------------- */

/* The file stores big-endian values; the host value is written back with the host's own byte order, so on a big-endian
 * host these are no-ops. */
static uint16_t rd16(const uint8_t* p)
{
    return (uint16_t)(((unsigned)p[0] << 8) | p[1]);
}

static uint32_t rd32(const uint8_t* p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static void conv16(uint8_t* p)
{
    uint16_t v = rd16(p);

    memcpy(p, &v, sizeof(v));
}

static void conv32(uint8_t* p)
{
    uint32_t v = rd32(p);

    memcpy(p, &v, sizeof(v));
}

/* ---- mission scripts ----------------------------------------------------------------------------------------------- */

/* The offsets come from the game's own struct (pointer-free, so the same on every host). */
#define SCRIPT_WIN_MSG offsetof(MissionScript, win_msg)
#define SCRIPT_LOSE_MSG offsetof(MissionScript, lose_msg)
#define SCRIPT_PLACEMENT offsetof(MissionScript, placement)
#define SCRIPT_ENTRY_A offsetof(MissionScript, pad128) /* u16 read by the hub as *(u16*)&pad128[0] */
#define SCRIPT_START_CMD offsetof(MissionScript, start_cmd) /* = *(u16*)&pad128[2] */
#define SCRIPT_CMD offsetof(MissionScript, cmd)

_Static_assert(sizeof(MissionScript) == PORT_LSC_SIZE, "MissionScript is the size of the .lsc file");
_Static_assert(sizeof(ScriptPlacement) == 8 && offsetof(ScriptPlacement, x) == 4 && offsetof(ScriptPlacement, z) == 6,
               "placement record: s16 x at +4, s16 z at +6");
_Static_assert(sizeof(ScriptCmd) == 0x10, "command record is 16 bytes");
_Static_assert(SCRIPT_ENTRY_A + 2 == SCRIPT_START_CMD, "the two entry points are adjacent u16s");

unsigned port_script_convert(uint8_t* s)
{
    unsigned n = 0;
    unsigned i;

    /* Header: the victory and defeat conditions' message ids, the two entry points, the unit start positions. */
    for (i = 0; i < 3; i++) {
        conv16(s + SCRIPT_WIN_MSG + 2 * i);
        conv16(s + SCRIPT_LOSE_MSG + 2 * i);
        n += 2;
    }
    for (i = 0; i < MAP_SIDES * MAP_UNITS_PER_SIDE; i++) {
        uint8_t* pl = s + SCRIPT_PLACEMENT + i * sizeof(ScriptPlacement);

        conv16(pl + offsetof(ScriptPlacement, x));
        conv16(pl + offsetof(ScriptPlacement, z));
        n += 2;
    }
    conv16(s + SCRIPT_ENTRY_A);
    conv16(s + SCRIPT_START_CMD);
    n += 2;

    /* Commands. Walked in order so that the second record of a two-record command (opcode 41) is skipped: its bytes
     * are data and must not be taken for a command. */
    for (i = 0; i < 0x400;) {
        uint8_t* c = s + SCRIPT_CMD + i * sizeof(ScriptCmd);
        unsigned kind = c[0];
        unsigned step = 1;

        if (kind == PORT_SCRIPT_KIND_MARKER) {
            conv16(c + PORT_SCRIPT_MARKER_MODE_OFF);
            n++;
        } else if (kind == 0) {
            const PortScriptOp* op = port_script_op(c[1]);

            if (op != NULL) {
                unsigned f;

                for (f = 0; f < op->nfields; f++) {
                    const PortScriptField* fld = &op->fields[f];

                    if (fld->width != SW_B) {
                        conv16(c + fld->off);
                        n++;
                    }
                }
                step += op->extra_cmds;
            }
        }
        i += step;
    }
    return n;
}

/* ---- terrain and world map files ------------------------------------------------------------------------------------ */

static unsigned convert_words(uint8_t* p, size_t bytes)
{
    size_t i;

    for (i = 0; i + 4 <= bytes; i += 4) {
        conv32(p + i);
    }
    return (unsigned)(bytes / 4);
}

/* ---- classification and entry point --------------------------------------------------------------------------------- */

/* True when the string starts with `lit` (given in lower case), ignoring case. */
static int has_prefix_i(const char* s, const char* lit)
{
    for (; *lit != '\0'; s++, lit++) {
        if (tolower((unsigned char)*s) != (unsigned char)*lit) {
            return 0;
        }
    }
    return 1;
}

static int digits(const char* p, int n)
{
    int i;

    for (i = 0; i < n; i++) {
        if (p[i] < '0' || p[i] > '9') {
            return 0;
        }
    }
    return 1;
}

PortFileKind port_file_classify(const char* path)
{
    const char* base = path;
    const char* p;
    size_t len;

    if (path == NULL) {
        return PORT_FILE_OTHER;
    }
    for (p = path; *p != '\0'; p++) {
        if (*p == '/' || *p == '\\' || *p == ':') {
            base = p + 1;
        }
    }
    len = strlen(base);
    if (len >= 5 && has_prefix_i(base + len - 4, ".lsc")) {
        return PORT_FILE_MISSION_SCRIPT;
    }
    /* mapNNN_map_NNN.dat (18 characters) and mapNNNW.dat (11 characters). */
    if (len == 18 && has_prefix_i(base, "map") && digits(base + 3, 3) && has_prefix_i(base + 6, "_map_") && digits(base + 11, 3)
        && has_prefix_i(base + 14, ".dat")) {
        return PORT_FILE_MAP_TERRAIN;
    }
    if (len == 11 && has_prefix_i(base, "map") && digits(base + 3, 3) && has_prefix_i(base + 6, "w.dat")) {
        return PORT_FILE_MAP_WORLD;
    }
    return PORT_FILE_OTHER;
}

PortFileKind port_file_convert(const char* path, void* data, size_t size, unsigned* fields)
{
    PortFileKind kind = port_file_classify(path);
    uint8_t* p = (uint8_t*)data;
    unsigned n = 0;

    switch (kind) {
    case PORT_FILE_MISSION_SCRIPT:
        if (size != PORT_LSC_SIZE) {
            printf("[file] \"%s\": %zu bytes, a mission script has %u: left as read\n", path, size, PORT_LSC_SIZE);
            return PORT_FILE_OTHER;
        }
        n = port_script_convert(p);
        break;
    case PORT_FILE_MAP_TERRAIN:
        if (size != PORT_TERRAIN_SIZE) {
            printf("[file] \"%s\": %zu bytes, a terrain file has %u: left as read\n", path, size, PORT_TERRAIN_SIZE);
            return PORT_FILE_OTHER;
        }
        n = convert_words(p, PORT_TERRAIN_HEIGHT_BYTES);
        break;
    case PORT_FILE_MAP_WORLD:
        if (size != PORT_WORLD_SIZE) {
            printf("[file] \"%s\": %zu bytes, a world map file has %u: left as read\n", path, size, PORT_WORLD_SIZE);
            return PORT_FILE_OTHER;
        }
        n = convert_words(p, size);
        break;
    default:
        return PORT_FILE_OTHER;
    }
    if (fields != NULL) {
        *fields = n;
    }
    return kind;
}
