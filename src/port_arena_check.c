/*
 * Arena values that hang or crash a battle (port_arena_check.h). Every limit here is read from the game's code:
 *   - arena_def_get (src/game/card_data.c): arenas 0..19, NULL past them, which battle_build_arena (battle.c) reads through;
 *   - battle_cam_setup (battle.c): the cursor starts at column 3 (2 in arenas 0xE, 0x11, 0x12) of row 1, then takes 0..9 steps
 *     along row 1 and 0..2 steps across the rows; battle_cam_cursor_step (battle.c) loops until cursor_mask[row] has the column's
 *     bit (columns 0..9, rows 0..2), and for cursors 1 and 2 until cursor_mask_b / _c has the position's bit (positions 0..4, start 0);
 *   - map_terrain_at (map.c): the cell id is the arena, 0x11 reads as 3; 0x63 is the wall (move_blocked);
 *   - map_script_step (map.c), opcode 33: the arena is CB_066c(0xB) unless it is 0xFF.
 */
#include "port_arena_check.h"

#include <stdio.h>
#include <string.h>

#include <dolphin/dvd.h>
#include <game/card_data.h>
#include <game/scene_def.h>

#include "file_convert.h"
#include "port_arenas.h"
#include "port_data_tables.h"
#include "port_dol_data.h"
#include "script_layout.h"

#define SCRIPT_CMD_OFF 0x130u /* the first command of a MissionScript (map_types.h) */
#define SCRIPT_CMDS 0x400

int port_arena_start_column(int arena)
{
    return arena == 0xE || arena == 0x11 || arena == 0x12 ? 2 : 3;
}

int port_arena_masks_ok(int arena, const uint16_t masks[PORT_ARENA_MASKS], char* why, size_t why_size)
{
    int start = port_arena_start_column(arena);

    if ((masks[1] & 0x3FF) == 0) {
        /* the steps along the start row search row 1 only */
        snprintf(why, why_size, "cursor_mask.1 allows no position 0 to 9, so the camera's cursor search never ends");
        return 0;
    }
    if (((masks[0] | masks[1] | masks[2]) & (1u << start)) == 0) {
        /* no step along the row (1 time in 10): the steps across the rows keep the start column and need a row that allows it */
        snprintf(why, why_size, "no row of cursor_mask allows the start position %d, so the camera's cursor search can never end", start);
        return 0;
    }
    if ((masks[3] & 0x1F) == 0 || (masks[4] & 0x1F) == 0) {
        snprintf(why, why_size, "%s allows no position 0 to 4, so moving that camera cursor never ends", (masks[3] & 0x1F) == 0 ? "cursor_mask_b" : "cursor_mask_c");
        return 0;
    }
    (void)arena;
    return 1;
}

int port_arena_disc_masks(int arena, uint16_t masks[PORT_ARENA_MASKS])
{
    const ArenaDef* t = (const ArenaDef*)port_doldata_table(PDT_ARENA);

    if (t == NULL || arena < 0 || arena >= PORT_ARENA_COUNT) {
        return 0;
    }
    masks[0] = t[arena].cursor_mask[0];
    masks[1] = t[arena].cursor_mask[1];
    masks[2] = t[arena].cursor_mask[2];
    masks[3] = t[arena].cursor_mask_b;
    masks[4] = t[arena].cursor_mask_c;
    return 1;
}

/* ---- the table a check judges by ------------------------------------------------------------------------------------------------ */

static PortArenaView g_view;
static int g_view_on;

void port_arena_view_disc(PortArenaView* v)
{
    int a;

    memset(v, 0, sizeof(*v));
    for (a = 0; a < PORT_ARENA_IDS; a++) {
        v->like[a] = (uint8_t)a;
    }
    for (a = 0; a < PORT_ARENA_COUNT && a < PORT_ARENA_IDS; a++) {
        v->exists[a] = 1;
        port_arena_disc_masks(a, v->masks[a]);
    }
}

void port_arena_view_begin(const PortArenaView* v)
{
    g_view = *v;
    g_view_on = 1;
}

void port_arena_view_end(void)
{
    g_view_on = 0;
}

void port_arena_view_borrow(PortArenaView* v, const uint8_t* touch, const PortArenaView* req)
{
    int a;

    if (req == NULL) {
        return;
    }
    for (a = PORT_ARENA_NEW_FIRST; a < PORT_ARENA_IDS; a++) {
        if (req->borrowed[a] && !(touch != NULL && touch[a])) {
            v->exists[a] = 1;
            v->like[a] = req->like[a];
            memcpy(v->masks[a], req->masks[a], sizeof(v->masks[a]));
            v->borrowed[a] = req->borrowed[a];
        }
    }
}

/* ---- arenas of required mods: what a check used, and the hints of a refusal ---------------------------------------------- */

typedef char port_arena_ids_fit_a_mask[PORT_ARENA_IDS <= 64 ? 1 : -1]; /* g_borrow_used has one bit per arena id */

static uint64_t g_borrow_used;
static char g_hint[PORT_ARENA_IDS][240];
static char g_last_hint[240];

void port_arena_borrow_reset(void)
{
    g_borrow_used = 0;
    g_last_hint[0] = '\0';
}

uint64_t port_arena_borrow_take(void)
{
    uint64_t v = g_borrow_used;

    g_borrow_used = 0;
    return v;
}

void port_arena_hint_set(int arena, const char* text)
{
    if (arena >= 0 && arena < PORT_ARENA_IDS) {
        snprintf(g_hint[arena], sizeof(g_hint[arena]), "%s", text != NULL ? text : "");
    }
}

void port_arena_hints_clear(void)
{
    memset(g_hint, 0, sizeof(g_hint));
    g_last_hint[0] = '\0';
}

const char* port_arena_last_hint(void)
{
    return g_last_hint;
}

/* A refusal of `arena`: the scanned mod's hint for it, if any, goes after the reason. Returns 0. */
static int refuse_with_hint(int arena, char* why, size_t why_size)
{
    if (arena >= 0 && arena < PORT_ARENA_IDS && g_hint[arena][0] != '\0') {
        size_t n = strlen(why);

        snprintf(g_last_hint, sizeof(g_last_hint), "%s", g_hint[arena]);
        if (n < why_size) {
            snprintf(why + n, why_size - n, "; %s", g_hint[arena]);
        }
    }
    return 0;
}

/* The live table: the disc's arenas as the installed mods left them, and the new arenas they define. */
static int live_arena(int arena, uint16_t m[PORT_ARENA_MASKS])
{
    const ArenaDef* d;

    if (arena < PORT_ARENA_COUNT) {
        d = (const ArenaDef*)port_data_arena_defs() + arena;
    } else if (port_arena_defined(arena)) {
        d = (const ArenaDef*)port_arena_def(arena);
    } else {
        return 0;
    }
    m[0] = d->cursor_mask[0];
    m[1] = d->cursor_mask[1];
    m[2] = d->cursor_mask[2];
    m[3] = d->cursor_mask_b;
    m[4] = d->cursor_mask_c;
    return 1;
}

int port_arena_usable(int arena, char* why, size_t why_size)
{
    uint16_t m[PORT_ARENA_MASKS];
    int exists, like;

    if (arena < 0 || arena >= PORT_ARENA_IDS) {
        if (PORT_ARENA_IDS > PORT_ARENA_COUNT) {
            snprintf(why, why_size, "the game has arenas 0 to 19 and the mods' new arenas %d to %d only, so a battle in arena %d would crash",
                     PORT_ARENA_COUNT, PORT_ARENA_IDS - 1, arena);
        } else {
            snprintf(why, why_size, "the game has arenas 0 to 19 only, so a battle in arena %d would crash", arena);
        }
        return 0;
    }
    if (g_view_on) {
        exists = g_view.exists[arena];
        like = g_view.like[arena];
        memcpy(m, g_view.masks[arena], sizeof(m));
    } else {
        if (port_doldata_table(PDT_ARENA) == NULL) {
            return arena < PORT_ARENA_COUNT; /* no disc table (tools, a failed start): only the range is known */
        }
        exists = live_arena(arena, m);
        like = port_arena_like(arena);
    }
    if (!exists) {
        snprintf(why, why_size, "arena %d is not defined (%s), so a battle in it would crash", arena,
                 g_view_on ? "the mod has no [new_arena] entry for it" : "no installed mod has a [new_arena] entry for it");
        return refuse_with_hint(arena, why, why_size);
    }
    if (!port_arena_masks_ok(like, m, why, why_size)) {
        char inner[300];

        snprintf(inner, sizeof(inner), "%s", why);
        snprintf(why, why_size, "arena %d would hang the battle: %s", arena, inner);
        return refuse_with_hint(arena, why, why_size);
    }
    if (g_view_on && g_view.borrowed[arena]) {
        g_borrow_used |= (uint64_t)1 << arena; /* the arena of a required mod */
    }
    return 1;
}

int port_arena_terrain_id_ok(int id, char* why, size_t why_size)
{
    if (id == PORT_TERRAIN_WALL) {
        return 1;
    }
    if (id == 0x11) {
        return port_arena_usable(3, why, why_size); /* map_terrain_at reads it as 3 */
    }
    return port_arena_usable(id, why, why_size);
}

int port_arena_check_terrain(const uint8_t* ids, const uint8_t* disc, int* x, int* z, int* id, char* why, size_t why_size)
{
    uint8_t ok[256];
    int seen[256] = { 0 };
    int bad = 0, i;

    for (i = 0; i < PORT_TERRAIN_CELLS * PORT_TERRAIN_CELLS; i++) {
        int v = ids[i];

        if (disc != NULL && disc[i] == v) {
            continue; /* the disc's own value */
        }
        if (!seen[v]) {
            char w[300];

            seen[v] = 1;
            ok[v] = (uint8_t)port_arena_terrain_id_ok(v, w, sizeof(w));
        }
        if (!ok[v]) {
            if (bad == 0) {
                *x = i % PORT_TERRAIN_CELLS;
                *z = i / PORT_TERRAIN_CELLS;
                *id = v;
                port_arena_terrain_id_ok(v, why, why_size);
            }
            bad++;
        }
    }
    return bad;
}

/* ---- the disc's terrain grids ------------------------------------------------------------------------------------------------ */

#define DISC_STAGES 30
static uint8_t g_disc_ids[DISC_STAGES][PORT_TERRAIN_CELLS * PORT_TERRAIN_CELLS];
static uint8_t g_disc_has[DISC_STAGES];
static int g_disc_read;

void port_arena_snapshot_disc_terrain(void)
{
    static uint8_t buf[PORT_TERRAIN_SIZE + 32];
    int s;

    if (g_disc_read) {
        return;
    }
    for (s = 0; s < DISC_STAGES; s++) {
        DVDFileInfo fi;
        char name[32];

        snprintf(name, sizeof(name), "map%03d_map_%03d.dat", s, s);
        if (!DVDOpen(name, &fi)) {
            continue;
        }
        if (fi.length == PORT_TERRAIN_SIZE && DVDReadPrio(&fi, buf, (s32)PORT_TERRAIN_SIZE, 0, 2) == (s32)PORT_TERRAIN_SIZE) {
            memcpy(g_disc_ids[s], buf + PORT_TERRAIN_IDS_OFF, sizeof(g_disc_ids[s]));
            g_disc_has[s] = 1;
            g_disc_read = 1; /* a disc without any terrain file (none open yet) is asked again next time */
        }
        DVDClose(&fi);
    }
}

const uint8_t* port_arena_disc_terrain(int stage)
{
    port_arena_snapshot_disc_terrain();
    return stage >= 0 && stage < DISC_STAGES && g_disc_has[stage] ? g_disc_ids[stage] : NULL;
}

/* ---- mission scripts ----------------------------------------------------------------------------------------------------------- */

int port_arena_check_script(const uint8_t* lsc, size_t size, char* why, size_t why_size)
{
    int bad = 0, i = 0;

    if (size < SCRIPT_CMD_OFF + SCRIPT_CMDS * 16u) {
        return 0;
    }
    while (i < SCRIPT_CMDS) {
        const uint8_t* c = lsc + SCRIPT_CMD_OFF + (size_t)i * 16u;
        int step = 1;

        if (c[0] == 0) {
            const PortScriptOp* op = port_script_op(c[1]);

            if (op != NULL) {
                step += op->extra_cmds;
            }
            if (c[1] == PORT_ENGAGE_OP && c[PORT_ENGAGE_ARENA_OFF] != PORT_ENGAGE_TERRAIN) {
                char w[300];

                if (!port_arena_usable(c[PORT_ENGAGE_ARENA_OFF], w, sizeof(w))) {
                    if (bad == 0) {
                        snprintf(why, why_size, "command %d (offset 0x%X), an engagement at a point (opcode 33), names arena %d: %s (byte 11 takes 0xFF for the terrain's arena, or an arena that can hold a battle)",
                                 i, (unsigned)(SCRIPT_CMD_OFF + (unsigned)i * 16u), c[PORT_ENGAGE_ARENA_OFF], w);
                    }
                    bad++;
                }
            }
        }
        i += step;
    }
    return bad;
}

/* ---- arena table edits ---------------------------------------------------------------------------------------------------------- */

int port_arena_mask_target(const void* target, int* which)
{
    const uint8_t* p = (const uint8_t*)target;
    const uint8_t* base = (const uint8_t*)arena_defs;
    size_t off, in;
    int arena = -1, a;

    if (p >= base && p < base + sizeof(ArenaDef) * ARENA_DEF_COUNT) {
        off = (size_t)(p - base);
        arena = (int)(off / sizeof(ArenaDef));
        in = off % sizeof(ArenaDef);
    } else {
        for (a = PORT_ARENA_COUNT; a <= PORT_ARENA_NEW_LAST; a++) { /* the new arenas' own records (port_arenas.c) */
            const uint8_t* d = (const uint8_t*)port_arena_def(a);

            if (d != NULL && p >= d && p < d + sizeof(ArenaDef)) {
                arena = a;
                in = (size_t)(p - d);
                break;
            }
        }
        if (arena < 0) {
            return -1;
        }
    }
    if (in < offsetof(ArenaDef, cursor_mask) || in >= offsetof(ArenaDef, cursor_mask_c) + sizeof(u16)) {
        return -1;
    }
    *which = (int)((in - offsetof(ArenaDef, cursor_mask)) / sizeof(u16));
    return arena;
}

int port_arena_fix_installed(const uint16_t (*fallback)[PORT_ARENA_MASKS], const uint8_t* has)
{
    int a, fixed = 0;

    for (a = 0; a < PORT_ARENA_IDS; a++) {
        uint16_t m[PORT_ARENA_MASKS], d[PORT_ARENA_MASKS];
        char why[300], tmp[300];
        ArenaDef* live;
        const char* what;

        if (a < PORT_ARENA_COUNT) {
            live = (ArenaDef*)port_data_arena_defs() + a; /* not a cast of the const `arena_defs`: clang drops stores through that */
        } else if (port_arena_defined(a)) {
            live = (ArenaDef*)port_arena_def(a);
        } else {
            continue;
        }
        m[0] = live->cursor_mask[0];
        m[1] = live->cursor_mask[1];
        m[2] = live->cursor_mask[2];
        m[3] = live->cursor_mask_b;
        m[4] = live->cursor_mask_c;
        if (port_arena_masks_ok(port_arena_like(a), m, why, sizeof(why))) {
            continue;
        }
        if (fallback != NULL && has != NULL && has[a] && port_arena_masks_ok(port_arena_like(a), fallback[a], tmp, sizeof(tmp))) {
            memcpy(d, fallback[a], sizeof(d));
            what = "the masks of the last mod that gives it its camera";
        } else if (a < PORT_ARENA_COUNT && port_arena_disc_masks(a, d) && memcmp(m, d, sizeof(m)) != 0) {
            what = "the disc's masks";
        } else {
            continue; /* the disc's own masks (arena 19), or nothing to go back to: no value that names the arena was accepted */
        }
        printf("[mods] arena %d: the cursor masks the installed mods give it together are refused: %s; the arena keeps %s\n", a, why, what);
        live->cursor_mask[0] = d[0];
        live->cursor_mask[1] = d[1];
        live->cursor_mask[2] = d[2];
        live->cursor_mask_b = d[3];
        live->cursor_mask_c = d[4];
        fixed++;
    }
    return fixed;
}
