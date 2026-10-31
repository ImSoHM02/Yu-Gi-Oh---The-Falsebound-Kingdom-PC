/*
 * New battle arenas on the PC: the arena table entries. See port_arenas.h and port/docs/new-arenas.md.
 *
 * Nothing here changes how the game reads an arena: battle_build_arena still reads arena_def_get(arena), model_load_scene still reads
 * Model/BATTLE%02d.MRG and cuts it with g_arena_scene_offsets[arena]. This file only fills those places for the ids the mods define,
 * and puts them back.
 */
#include "port_arenas.h"

#include <stdio.h>
#include <string.h>

#include <game/scene_def.h>

#include "port_data_tables.h"

extern uint32_t* g_arena_scene_offsets[20]; /* model.c: per arena, the 21 offsets of Model/BATTLEnn.MRG */

#define N_NEW (PORT_ARENA_NEW_LAST - PORT_ARENA_DISC_COUNT + 1) /* arenas past the disc's table: 20..49 */

static int g_saved;
static uint32_t g_offsets19[PORT_ARENA_PIECES + 1]; /* arena 19's offset table as compiled */
static unsigned char g_defined[PORT_ARENA_IDS];
static unsigned char g_like[PORT_ARENA_IDS];
static ArenaDef g_new_defs[N_NEW];                           /* the ArenaDefs of arenas 20..49 */
static uint32_t g_new_offsets[N_NEW][PORT_ARENA_PIECES + 1]; /* their offset tables */

static void save_originals(void)
{
    if (g_saved) {
        return;
    }
    g_saved = 1;
    memcpy(g_offsets19, g_arena_scene_offsets[19], sizeof(g_offsets19));
}

uint32_t* port_arena_scene_offsets(int index)
{
    if (index >= 0 && index < PORT_ARENA_DISC_COUNT) {
        return g_arena_scene_offsets[index];
    }
    if (index >= PORT_ARENA_DISC_COUNT && index <= PORT_ARENA_NEW_LAST) {
        return g_new_offsets[index - PORT_ARENA_DISC_COUNT];
    }
    return NULL;
}

void port_arenas_reset(void)
{
    int i, k;

    save_originals();
    memcpy(g_arena_scene_offsets[19], g_offsets19, sizeof(g_offsets19));
    memset(g_defined, 0, sizeof(g_defined));
    memset(g_new_defs, 0, sizeof(g_new_defs));
    memset(g_new_offsets, 0, sizeof(g_new_offsets));
    for (i = 0; i < N_NEW; i++) {
        for (k = 0; k < PORT_ARENA_PIECES; k++) {
            g_new_defs[i].place[k].model_id = MODEL_ID_NONE;
        }
    }
    for (i = 0; i < PORT_ARENA_IDS; i++) {
        g_like[i] = (unsigned char)i;
    }
}

void* port_arena_def(int id)
{
    if (id < PORT_ARENA_NEW_FIRST || id > PORT_ARENA_NEW_LAST) {
        return NULL;
    }
    if (id < PORT_ARENA_DISC_COUNT) {
        return (ArenaDef*)port_data_arena_defs() + id; /* 19: the arena table's own (empty) record */
    }
    return &g_new_defs[id - PORT_ARENA_DISC_COUNT];
}

const void* port_new_arena_def(int id)
{
    return id >= PORT_ARENA_DISC_COUNT && port_arena_defined(id) ? port_arena_def(id) : NULL;
}

int port_arena_like(int id)
{
    return id >= PORT_ARENA_NEW_FIRST && id <= PORT_ARENA_NEW_LAST && g_defined[id] ? g_like[id] : id;
}

int port_arena_defined(int id)
{
    return id >= 0 && id < PORT_ARENA_IDS && g_defined[id];
}

int port_arena_piece_model_id(int id, int piece)
{
    return 100 * id + piece;
}

void port_arenas_define(const PortNewArenaPlan* p)
{
    ArenaDef* ad = (ArenaDef*)port_arena_def(p->id);
    uint32_t* offsets = port_arena_scene_offsets(p->id);
    int i, pieces = 0;

    if (ad == NULL || offsets == NULL) {
        return;
    }
    save_originals();
    if (p->donor >= 0 && p->donor <= PORT_ARENA_DONOR_LAST) {
        memcpy(ad, (const ArenaDef*)port_data_arena_defs() + p->donor, sizeof(ArenaDef));
    } else {
        memset(ad, 0, sizeof(*ad));
        for (i = 0; i < PORT_ARENA_PIECES; i++) {
            ad->place[i].model_id = MODEL_ID_NONE;
        }
    }
    for (i = 0; i < PORT_ARENA_PIECES; i++) {
        ModelPlacement* pl = &ad->place[i];
        int had = pl->model_id != MODEL_ID_NONE;

        if (p->piece[i].kind == PORT_PIECE_NONE) {
            pl->model_id = MODEL_ID_NONE; /* nothing in the archive for it: the slot stays empty */
            continue;
        }
        pieces++;
        /* the arena's own model ids (100 * arena + piece, as the retail arenas): never the donor's, so the scenery is reloaded */
        pl->model_id = (uint16_t)port_arena_piece_model_id(p->id, i);
        if (!had) {
            /* a placement the donor did not use: shown in the three times of day, with fog (the usual retail flags) */
            pl->flags_e = 0x2B;
            pl->flags_f = 0xC0;
        }
    }
    memcpy(offsets, p->offsets, sizeof(p->offsets));
    g_defined[p->id] = 1;
    g_like[p->id] = (unsigned char)(p->like >= 0 && p->like < PORT_ARENA_DISC_COUNT ? p->like : 19);
    printf("[mods] new arena %d (\"%s\"): %s, behaves like arena %d, %d scenery piece(s), Model/BATTLE%02d.MRG 0x%X bytes\n", p->id,
           p->mod_name, p->donor >= 0 ? "starts as a copy of a retail arena" : "starts empty", g_like[p->id], pieces, p->id,
           (unsigned)p->offsets[PORT_ARENA_PIECES]);
}
