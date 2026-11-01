/*
 * New map stages on the PC: the stage table entries. See port_stages.h and port/docs/new-maps.md.
 *
 * Nothing here changes how the game reads a stage: map_build_bases still reads map_stage_nodes[stage], model_load_scene still reads
 * Model/LOCAL%02d.MRG and cuts it with g_stage_scene_offsets[stage], stage_def_get still indexes the stage table. This file only fills
 * those places for the ids the mods define, and puts them back.
 */
#include "port_stages.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <game/map.h>
#include <game/marshal.h>
#include <game/scene_def.h>
#include <dolphin/dvd.h>

#include "file_convert.h"
#include "port_props.h"
#include "port_text.h"

extern StageTable stage_table;              /* port_data_tables.c: the game's stage table (the disc's, then the mods') */
extern uint32_t* g_stage_scene_offsets[30]; /* model.c: per stage, the 21 offsets of Model/LOCALnn.MRG */
extern uint32_t* g_arena_scene_offsets[20]; /* model.c: per arena, the 21 offsets of Model/BATTLEnn.MRG */

#define FIRST_SAVED 23 /* rows and offset tables 23..29 are saved and put back */
#define N_SAVED (MAP_STAGE_NODE_ROWS - FIRST_SAVED)

static int g_saved;
static MapStageNode g_rows[N_SAVED][8];
static uint32_t g_offsets[N_SAVED][PORT_STAGE_PIECES + 1];
static unsigned char g_defined[MAP_STAGE_NODE_ROWS];

typedef char assert_stage_ids[(PORT_STAGE_NEW_LAST < MAP_STAGE_NODE_ROWS && (PORT_STAGE_NEW_LAST + 1) * sizeof(StageDef) <= sizeof(StageTable)) ? 1 : -1];

static void save_originals(void)
{
    int i, k;

    if (g_saved) {
        return;
    }
    g_saved = 1;
    for (i = 0; i < N_SAVED; i++) {
        int id = FIRST_SAVED + i;

        if (id < 25) {
            memcpy(g_rows[i], map_stage_nodes[id], sizeof(g_rows[i])); /* the retail rows of stages 23 and 24 (no base) */
        } else {
            for (k = 0; k < 8; k++) { /* past the console's table: the same "no base" rows as 23 and 24 */
                memset(&g_rows[i][k], 0, sizeof(MapStageNode));
                g_rows[i][k].radius = 10;
                g_rows[i][k].type = 0xFF;
            }
        }
        memcpy(g_offsets[i], g_stage_scene_offsets[id], sizeof(g_offsets[i]));
    }
}

void port_stages_reset(void)
{
    int i;

    save_originals();
    for (i = 0; i < N_SAVED; i++) {
        memcpy(map_stage_nodes[FIRST_SAVED + i], g_rows[i], sizeof(g_rows[i]));
        memcpy(g_stage_scene_offsets[FIRST_SAVED + i], g_offsets[i], sizeof(g_offsets[i]));
    }
    memset(g_defined, 0, sizeof(g_defined));
}

/* The disc's offset table of a stage or arena: the saved copy for the ids a mod may take over. */
static const uint32_t* disc_offsets(int battle, int n)
{
    save_originals();
    if (battle) {
        return port_props_disc_offsets(1, n); /* arenas 0-18: props may lay a retail archive out anew (port_props.h) */
    }
    return n >= FIRST_SAVED ? g_offsets[n - FIRST_SAVED] : port_props_disc_offsets(0, n);
}

int port_stages_parse_ref(const char* text, char* path, size_t path_size, uint32_t* off, uint32_t* size, char* why, size_t why_size)
{
    int battle, n, piece, used = 0;
    const uint32_t* t;

    if (strncmp(text, "local:", 6) == 0) {
        battle = 0;
    } else if (strncmp(text, "battle:", 7) == 0) {
        battle = 1;
    } else {
        snprintf(why, why_size, "\"%s\" is neither a file of the mod nor a reference (local:<stage>:<piece> or battle:<arena>:<piece>)", text);
        return 0;
    }
    if (sscanf(text + (battle ? 7 : 6), "%d:%d%n", &n, &piece, &used) != 2 || text[(battle ? 7 : 6) + used] != '\0') {
        snprintf(why, why_size, "\"%s\": a reference is %s:<%s>:<piece>, both numbers decimal", text, battle ? "battle" : "local",
                 battle ? "arena" : "stage");
        return 0;
    }
    if (n < 0 || n > (battle ? 18 : PORT_STAGE_DONOR_LAST) || piece < 0 || piece >= PORT_STAGE_PIECES) {
        snprintf(why, why_size, "\"%s\": the %s is 0 to %d and the piece 0 to %d", text, battle ? "arena" : "stage", battle ? 18 : PORT_STAGE_DONOR_LAST,
                 PORT_STAGE_PIECES - 1);
        return 0;
    }
    t = disc_offsets(battle, n);
    if (t[piece + 1] <= t[piece]) {
        snprintf(why, why_size, "\"%s\": piece %d of Model/%s%02d.MRG is empty on the disc", text, piece, battle ? "BATTLE" : "LOCAL", n);
        return 0;
    }
    snprintf(path, path_size, "Model/%s%02d.MRG", battle ? "BATTLE" : "LOCAL", n);
    *off = t[piece];
    *size = t[piece + 1] - t[piece];
    return 1;
}

void* port_stage_def(int id)
{
    if (id < PORT_STAGE_NEW_FIRST || id > PORT_STAGE_NEW_LAST) {
        return NULL;
    }
    return (uint8_t*)&stage_table + (size_t)id * sizeof(StageDef); /* as stage_def_get: 27 and 28 lie in the blank records */
}

void* port_stage_nodes(int id)
{
    if (id < PORT_STAGE_NEW_FIRST || id > PORT_STAGE_NEW_LAST) {
        return NULL;
    }
    return map_stage_nodes[id];
}

int port_stage_defined(int id)
{
    return id >= 0 && id < MAP_STAGE_NODE_ROWS && g_defined[id];
}

void port_stages_check_missions(void)
{
    extern const MissionDef* mission_defs[3]; /* port_data_tables.c */
    extern u8 mission_counts[3];
    int st, m;

    for (st = 0; st < 3; st++) {
        for (m = 0; mission_defs[st] != NULL && m < mission_counts[st]; m++) {
            int id = mission_defs[st][m].stage;

            if (id > PORT_STAGE_DONOR_LAST && !port_stage_defined(id)) {
                printf("[mods] mission %c%02d is played on stage %d, which no installed mod defines ([new_stage.%d]): the map has no bases and "
                       "no scenery\n",
                       "ysj"[st], m + 1, id, id);
            }
        }
    }
}

/* ---- retail stages by reference (`vanilla`) ---------------------------------------------------------------------------------- */

#define WORLD_MAX 4096
static uint8_t g_disc_terrain[PORT_STAGE_VANILLA_LAST + 1][PORT_TERRAIN_SIZE];
static uint8_t g_disc_world[PORT_STAGE_VANILLA_LAST + 1][WORLD_MAX];
static uint32_t g_disc_world_size[PORT_STAGE_VANILLA_LAST + 1];
static unsigned char g_disc_has_terrain[PORT_STAGE_VANILLA_LAST + 1];
static int g_disc_snap;

static int read_whole(const char* name, uint8_t* dst, uint32_t max, uint32_t* got)
{
    DVDFileInfo fi;
    int ok = 0;

    if (!DVDOpen(name, &fi)) {
        return 0;
    }
    if (fi.length > 0 && fi.length <= max && DVDReadPrio(&fi, dst, (s32)fi.length, 0, 2) == (s32)fi.length) {
        *got = fi.length;
        ok = 1;
    }
    DVDClose(&fi);
    return ok;
}

void port_stages_snapshot_disc(void)
{
    int s;

    if (g_disc_snap) {
        return;
    }
    for (s = 0; s <= PORT_STAGE_VANILLA_LAST; s++) {
        char name[32];
        uint32_t n = 0;

        snprintf(name, sizeof(name), "map%03d_map_%03d.dat", s, s);
        if (read_whole(name, g_disc_terrain[s], PORT_TERRAIN_SIZE, &n) && n == PORT_TERRAIN_SIZE) {
            g_disc_has_terrain[s] = 1;
            g_disc_snap = 1; /* a disc without any terrain file (none open yet) is asked again next time */
        }
        snprintf(name, sizeof(name), "MAP%03dW.DAT", s);
        if (read_whole(name, g_disc_world[s], WORLD_MAX, &n)) {
            g_disc_world_size[s] = n;
        }
    }
}

const uint8_t* port_stages_disc_terrain(int stage)
{
    port_stages_snapshot_disc();
    return stage >= 0 && stage <= PORT_STAGE_VANILLA_LAST && g_disc_has_terrain[stage] ? g_disc_terrain[stage] : NULL;
}

const uint8_t* port_stages_disc_world(int stage, uint32_t* size)
{
    port_stages_snapshot_disc();
    if (stage < 0 || stage > PORT_STAGE_VANILLA_LAST || g_disc_world_size[stage] == 0) {
        return NULL;
    }
    *size = g_disc_world_size[stage];
    return g_disc_world[stage];
}

static void put_be32(uint8_t* p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

int port_stages_patch_terrain(uint8_t* terrain, const PortNewStagePlan* p)
{
    int i, r, c, n = 0;

    for (i = 0; i < p->n_cells; i++) {
        const PortTerrainPatch* e = &p->cells[i];

        for (r = e->r0; r <= e->r1 && r < 90; r++) {
            for (c = e->c0; c <= e->c1 && c < 90; c++) {
                terrain[0x8164 + r * 90 + c] = (uint8_t)e->value; /* the id grid: row z, column x (handbook 4.6) */
                n++;
            }
        }
    }
    for (i = 0; i < p->n_heights; i++) {
        const PortTerrainPatch* e = &p->heights[i];
        uint32_t bits;

        memcpy(&bits, &e->value, 4);
        for (r = e->r0; r <= e->r1 && r < 91; r++) {
            for (c = e->c0; c <= e->c1 && c < 91; c++) {
                put_be32(terrain + r * 0x16C + c * 4, bits); /* 91 x 91 big-endian heights, row stride 0x16C */
                n++;
            }
        }
    }
    return n;
}

void port_stages_define(const PortNewStagePlan* p)
{
    StageDef* sd = (StageDef*)port_stage_def(p->id);
    int i, pieces = 0;

    if (sd == NULL) {
        return;
    }
    save_originals();
    if (p->donor >= 0 && p->donor <= PORT_STAGE_DONOR_LAST) {
        memcpy(sd, &stage_table.stage[p->donor], sizeof(StageDef));
        if (p->donor < FIRST_SAVED) {
            memcpy(map_stage_nodes[p->id], map_stage_nodes[p->donor], sizeof(map_stage_nodes[0]));
        } else {
            memcpy(map_stage_nodes[p->id], g_rows[p->donor - FIRST_SAVED], sizeof(map_stage_nodes[0]));
        }
    } else {
        memset(sd, 0, sizeof(*sd));
        memcpy(map_stage_nodes[p->id], g_rows[0], sizeof(map_stage_nodes[0])); /* stage 23's row: no base */
    }
    for (i = 0; i < PORT_STAGE_PIECES; i++) {
        ModelPlacement* pl = &sd->place[i];
        int had = pl->model_id != MODEL_ID_NONE;

        if (p->piece[i].kind == PORT_PIECE_NONE) {
            pl->model_id = MODEL_ID_NONE; /* nothing in the archive for it: the slot stays empty */
            continue;
        }
        pieces++;
        /* the stage's own model ids (5000 + 100 * stage + piece, as the retail stages): model_load_scene reloads the scenery only when an
         * id differs from what the slots hold, so a new stage never shares the ids of the stage it was copied from */
        pl->model_id = (uint16_t)(5000 + 100 * p->id + i);
        if (!had) {
            /* a placement the donor did not use: shown in the three times of day, with fog (the usual retail flags) */
            pl->flags_e = 0x2B;
            pl->flags_f = 0xC0;
        }
    }
    memcpy(g_stage_scene_offsets[p->id], p->offsets, sizeof(p->offsets));
    g_defined[p->id] = 1;
    if (p->vanilla >= 0 && p->vanilla <= PORT_STAGE_VANILLA_LAST) {
        int node;

        /* the retail stage's base names and descriptions (a mod's base.<n>.name / .desc, applied after this, replaces them) */
        for (node = 0; node < 8; node++) {
            port_text_alias(port_stage_base_msg_id(p->id, node, 0), p->vanilla * 8 + 0x856 + node);
            port_text_alias(port_stage_base_msg_id(p->id, node, 1), p->vanilla * 8 + 0x90E + node);
        }
        printf("[mods] new stage %d (\"%s\"): starts as retail stage %d by reference (its terrain%s, world file, scenery, bases and base texts), "
               "%d scenery piece(s), Model/LOCAL%02d.MRG 0x%X bytes\n",
               p->id, p->mod_name, p->vanilla, p->n_cells || p->n_heights ? " with the mod's patch" : "", pieces, p->id,
               (unsigned)p->offsets[PORT_STAGE_PIECES]);
        return;
    }
    printf("[mods] new stage %d (\"%s\"): %s, %d scenery piece(s), Model/LOCAL%02d.MRG 0x%X bytes\n", p->id, p->mod_name,
           p->donor >= 0 ? "starts as a copy of a retail stage" : "starts empty", pieces, p->id, (unsigned)p->offsets[PORT_STAGE_PIECES]);
}

int port_stage_base_msg_id(int stage, int node, int desc)
{
    if (stage < PORT_STAGE_NEW_FIRST || stage > PORT_STAGE_NEW_LAST || node < 0 || node >= 8) {
        return -1;
    }
    return PORT_MSG_STAGE_BASE_FIRST + (stage - PORT_STAGE_NEW_FIRST) * 16 + (desc ? 8 : 0) + node;
}

int port_stage_base_msg(int stage, int node, int desc)
{
    int id = port_stage_base_msg_id(stage, node, desc);

    if (id >= 0) {
        return id;
    }
    if (stage >= PORT_STAGE_NEW_FIRST && stage <= PORT_STAGE_NEW_LAST) {
        return 1; /* not a base 0-7 of a new stage: the space message */
    }
    return stage * 8 + (desc ? 0x90E : 0x856) + node; /* the game's own formula (map.c) */
}
