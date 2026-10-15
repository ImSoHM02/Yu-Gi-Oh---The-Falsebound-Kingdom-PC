/*
 * Model viewer and extractor: the catalogue of the disc's archives.
 *
 * The layouts are the game's own (the same table the port's mod loader uses, port/src/port_mods_layouts.c; docs/game-engine.md
 * section 5.1): MONSTER.MRG is 187 records of 0x80000 bytes, the other model archives are cut by offset tables in the DOL's
 * data (lbl_8018CD94 SCENE.MRG, lbl_8018B69C BATTLEnn.MRG, lbl_8018C0C4 LOCALnn.MRG), the texture archives are cut by a fixed
 * stride or by offset tables (lbl_8018ADE0 SYSTEM, lbl_8018AE00 EVENT, lbl_8018AE28 EFFECT). The addresses are those of the
 * USA main.dol (GYFEA4).
 */
#include "mv_core.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ADDR_SCENE_TABLE 0x8018CD94u  /* u32[25] */
#define ADDR_BATTLE_TABLES 0x8018B69Cu /* u32*[20] -> u32[21] */
#define ADDR_LOCAL_TABLES 0x8018C0C4u  /* u32*[30] -> u32[21] */
#define ADDR_SYSTEM_TABLE 0x8018ADE0u  /* u32[8] */
#define ADDR_EVENT_TABLE 0x8018AE00u   /* u32[10] */
#define ADDR_EFFECT_TABLE 0x8018AE28u  /* u32[2] */

#define MONSTER_RECORDS 187
#define MSG_MONSTER_NAME 0xB7 /* message id of monster `id`'s name: id + 0xB7 */

typedef struct Adder {
    MvCatalog* c;
    int cap;
} Adder;

static void push(Adder* a, int kind, int group, int id, const char* path, uint32_t off, uint32_t size, const char* label)
{
    MvEntry* e;

    if (a->c->n == a->cap) {
        a->cap = a->cap != 0 ? a->cap * 2 : 512;
        a->c->e = (MvEntry*)realloc(a->c->e, (size_t)a->cap * sizeof(MvEntry));
    }
    e = &a->c->e[a->c->n++];
    memset(e, 0, sizeof(*e));
    e->kind = kind;
    e->group = group;
    e->id = id;
    snprintf(e->path, sizeof(e->path), "%s", path);
    e->offset = off;
    e->size = size;
    snprintf(e->label, sizeof(e->label), "%s", label);
}

static int add_group(MvCatalog* c, const char* name)
{
    c->group_name[c->n_groups] = name;
    return c->n_groups++;
}

/* Members cut by a table of n + 1 offsets that start at `tab` (a pointer in the DOL's address space). */
static void table_members(MvDisc* d, Adder* a, int group, const char* path, uint32_t tab, int n, int kind, const char* what, int id_base)
{
    int i;
    int64_t fsize = mv_disc_file_size(d, path);

    if (fsize <= 0) {
        return;
    }
    for (i = 0; i < n; i++) {
        uint32_t s = mv_dol_u32(d, tab + 4u * (uint32_t)i);
        uint32_t e = mv_dol_u32(d, tab + 4u * (uint32_t)(i + 1));
        char label[96];

        if (e <= s || (int64_t)e > fsize) {
            continue;
        }
        snprintf(label, sizeof(label), "%s %02d", what, i);
        push(a, kind, group, id_base + i, path, s, e - s, label);
    }
}

MvCatalog* mv_catalog_build(MvDisc* d)
{
    MvCatalog* c = (MvCatalog*)calloc(1, sizeof(*c));
    Adder a = { c, 0 };
    int g_mon, g_scene, g_battle, g_local, g_sys, g_pic, g_mini, g_evt, g_eff, g_gen, g_base;
    int i, k;
    int64_t fsize;
    char path[40], label[96], name[96];

    if (c == NULL) {
        return NULL;
    }
    g_mon = add_group(c, "Monsters (Model/MONSTER.MRG)");
    g_scene = add_group(c, "Event scenes (Model/SCENE.MRG)");
    g_battle = add_group(c, "Battle arena scenery (Model/BATTLEnn.MRG)");
    g_local = add_group(c, "Map stage scenery (Model/LOCALnn.MRG)");
    g_sys = add_group(c, "Textures: system (Texture/SYSTEM.MRG)");
    g_pic = add_group(c, "Textures: monster pictures (Texture/PICTURE.MRG)");
    g_mini = add_group(c, "Textures: minimaps (Texture/MINIMAP.MRG)");
    g_evt = add_group(c, "Textures: event pictures (Texture/EVENT.MRG)");
    g_eff = add_group(c, "Textures: battle effects (Texture/EFFECT.MRG)");
    g_gen = add_group(c, "Textures: general (Texture/GENERAL.MRG)");
    g_base = add_group(c, "Textures: bases (Texture/BASE.MRG)");

    fsize = mv_disc_file_size(d, "Model/MONSTER.MRG");
    for (i = 0; i < MONSTER_RECORDS && (int64_t)(i + 1) * 0x80000 <= fsize; i++) {
        if (!mv_text_message(d, MSG_MONSTER_NAME + i, name, sizeof(name)) || name[0] == '\0') {
            snprintf(name, sizeof(name), "(no name)");
        }
        snprintf(label, sizeof(label), "%03d (0x%02X)  %s", i, i, name);
        push(&a, MV_KIND_MODEL, g_mon, i, "Model/MONSTER.MRG", (uint32_t)i << 19, 0x80000, label);
    }
    table_members(d, &a, g_scene, "Model/SCENE.MRG", ADDR_SCENE_TABLE, 24, MV_KIND_MODEL, "Event scene model", 0);
    for (k = 0; k < 20; k++) {
        snprintf(path, sizeof(path), "Model/BATTLE%02d.MRG", k);
        snprintf(label, sizeof(label), "Arena %02d piece", k);
        table_members(d, &a, g_battle, path, mv_dol_u32(d, ADDR_BATTLE_TABLES + 4u * (uint32_t)k), 20, MV_KIND_MODEL, label, k * 100);
    }
    for (k = 0; k < 30; k++) {
        snprintf(path, sizeof(path), "Model/LOCAL%02d.MRG", k);
        snprintf(label, sizeof(label), "Stage %02d piece", k);
        table_members(d, &a, g_local, path, mv_dol_u32(d, ADDR_LOCAL_TABLES + 4u * (uint32_t)k), 20, MV_KIND_MODEL, label, k * 100);
    }

    table_members(d, &a, g_sys, "Texture/SYSTEM.MRG", ADDR_SYSTEM_TABLE, 7, MV_KIND_TPL, "System texture", 0);
    {
        static const char* sys_names[7] = { "icon", "loc_eff", "worldmap", "build", "loading", "title", "demo" };

        for (i = 0; i < c->n; i++) {
            if (c->e[i].group == g_sys && c->e[i].id >= 0 && c->e[i].id < 7) {
                snprintf(c->e[i].label, sizeof(c->e[i].label), "%d  %s", c->e[i].id, sys_names[c->e[i].id]);
            }
        }
    }
    fsize = mv_disc_file_size(d, "Texture/PICTURE.MRG");
    for (i = 0; i < 188 && (int64_t)(i + 1) * 0x1240 <= fsize; i++) {
        if (i < MONSTER_RECORDS && mv_text_message(d, MSG_MONSTER_NAME + i, name, sizeof(name)) && name[0] != '\0') {
            snprintf(label, sizeof(label), "%03d (0x%02X)  %s", i, i, name);
        } else {
            snprintf(label, sizeof(label), "%03d (0x%02X)  %s", i, i, i == 0xBB ? "(blank card)" : "");
        }
        push(&a, MV_KIND_TPL, g_pic, i, "Texture/PICTURE.MRG", (uint32_t)i * 0x1240, 0x1240, label);
    }
    fsize = mv_disc_file_size(d, "Texture/MINIMAP.MRG");
    for (i = 0; i < 23 && (int64_t)(i + 1) * 0x1240 <= fsize; i++) {
        snprintf(label, sizeof(label), "Minimap of stage %02d", i);
        push(&a, MV_KIND_TPL, g_mini, i, "Texture/MINIMAP.MRG", (uint32_t)i * 0x1240, 0x1240, label);
    }
    table_members(d, &a, g_evt, "Texture/EVENT.MRG", ADDR_EVENT_TABLE, 9, MV_KIND_TPL, "Event picture", 0);
    table_members(d, &a, g_eff, "Texture/EFFECT.MRG", ADDR_EFFECT_TABLE, 1, MV_KIND_TPL, "Effect texture", 0);
    fsize = mv_disc_file_size(d, "Texture/GENERAL.MRG");
    for (i = 0; i < 57 && (int64_t)(i + 1) * 0x1840 <= fsize; i++) {
        snprintf(label, sizeof(label), "General texture %02d", i);
        push(&a, MV_KIND_TPL, g_gen, i, "Texture/GENERAL.MRG", (uint32_t)i * 0x1840, 0x1840, label);
    }
    fsize = mv_disc_file_size(d, "Texture/BASE.MRG");
    for (i = 0; i < 18 && (int64_t)(i + 1) * 0x1840 <= fsize; i++) {
        snprintf(label, sizeof(label), "Base texture %02d", i);
        push(&a, MV_KIND_TPL, g_base, i, "Texture/BASE.MRG", (uint32_t)i * 0x1840, 0x1840, label);
    }
    return c;
}

void mv_catalog_free(MvCatalog* c)
{
    if (c != NULL) {
        free(c->e);
        free(c);
    }
}
