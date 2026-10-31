/*
 * Self test of new map stages (port_stages.h, port/docs/new-maps.md): the state without mods (the PC's extra base rows hold no base, the
 * offset tables of the free ids are empty), `[new_stage.<id>]` entries and their refusals, scenery references, and a synthetic mod that
 * defines stage 27 from a file of its own and two references to the disc, installed through the mod loader: the stage's records, its
 * table entries, the game's own scene loader cutting Model/LOCAL27.MRG into the slots, the minimap record read by the game's asset
 * loader, and everything back after the mod is removed. Synthetic mods in a scratch folder only. Called from port_selftest.c.
 */
#include "port_loop.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_iostream.h>
#include <dolphin/dvd.h>
#include <game/asset_path.h>
#include <game/map.h>
#include <game/model.h>
#include <game/scene_def.h>

#include "port_data_tables.h"
#include "port_mods.h"
#include "port_mods_fs.h"
#include "port_stages.h"
#include "port_toml.h"

extern uint32_t* g_stage_scene_offsets[30]; /* model.c */
const StageDef* stage_def_get(int id);      /* card_data.c */

static int failures;
static char g_tmp[560];

static void check(int ok, const char* what)
{
    printf("[selftest] %s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) {
        failures++;
    }
}

static void put_raw(const char* rel, const void* data, size_t n)
{
    char path[900];
    char* p;
    SDL_IOStream* io;

    snprintf(path, sizeof(path), "%s/%s", g_tmp, rel);
    for (p = path + strlen(g_tmp) + 1; *p != '\0'; p++) {
        if (*p == '/') {
            *p = '\0';
            SDL_CreateDirectory(path);
            *p = '/';
        }
    }
    io = SDL_IOFromFile(path, "wb");
    if (io != NULL) {
        if (n > 0) {
            SDL_WriteIO(io, data, n);
        }
        SDL_CloseIO(io);
    }
}

static void put_text(const char* rel, const char* text)
{
    put_raw(rel, text, strlen(text));
}

/* One entry through the resolver (as a mod file's line would go): 1 when accepted. */
static int resolve(const char* section, const char* key, int64_t ival, const char* sval, char* err, size_t err_size)
{
    PortDataEditList l;
    PortTomlValue v;
    int ok;

    memset(&l, 0, sizeof(l));
    memset(&v, 0, sizeof(v));
    if (sval != NULL) {
        v.kind = PTOML_STR;
        v.s = (char*)sval;
    } else {
        v.kind = PTOML_INT;
        v.i = ival;
    }
    ok = port_data_resolve(section, key, &v, &l, err, err_size);
    port_data_edits_free(&l);
    return ok;
}

static int rows_empty(int id)
{
    int k;

    for (k = 0; k < 8; k++) {
        if (map_stage_nodes[id][k].type != 0xFF) {
            return 0;
        }
    }
    return 1;
}

static int offsets_zero(int id)
{
    int k;

    for (k = 0; k <= PORT_STAGE_PIECES; k++) {
        if (g_stage_scene_offsets[id][k] != 0) {
            return 0;
        }
    }
    return 1;
}

static void test_retail(const char* when)
{
    char what[200];
    int id, ok = 1;

    for (id = 23; id < MAP_STAGE_NODE_ROWS; id++) {
        ok &= rows_empty(id) && !port_stage_defined(id);
    }
    snprintf(what, sizeof(what), "stages, %s: the base rows of stages 23 to 29 hold no base (25 to 29 are the PC's rows past the console's table)", when);
    check(ok, what);
    snprintf(what, sizeof(what), "stages, %s: the scenery offset tables of 27 to 29 are empty and 23's is the disc's (piece 19 ends at 0x617A0)", when);
    check(offsets_zero(27) && offsets_zero(28) && offsets_zero(29) && g_stage_scene_offsets[23][20] == 0x617A0, what);
    snprintf(what, sizeof(what), "stages, %s: stage_def_get(27) is the blank record (its first placement is no model)", when);
    check(stage_def_get(27) != NULL && stage_def_get(27)->place[0].model_id == MODEL_ID_NONE, what);
}

static void test_entries(void)
{
    char err[300];
    char path[32];
    uint32_t off = 0, size = 0;

    check(resolve("new_stage.27", "donor", 5, NULL, err, sizeof(err)) && resolve("new_stage.28", "scenery.19", 0, "local:0:19", err, sizeof(err)) &&
              resolve("new_stage.27", "base.3.type", 6, NULL, err, sizeof(err)) && resolve("new_stage.23", "place.4.flags_e", 0x2B, NULL, err, sizeof(err)) &&
              resolve("new_stage.27", "env.1.fog_type", 2, NULL, err, sizeof(err)),
          "entries: donor, scenery, base, place and env members of [new_stage.23..28] resolve");
    check(!resolve("new_stage.22", "donor", 0, NULL, err, sizeof(err)) && strstr(err, "23 to 28") != NULL &&
              !resolve("new_stage.29", "donor", 0, NULL, err, sizeof(err)),
          "entries: a new stage id outside 23..28 is refused (22 is a retail stage, 29 would end past the stage table)");
    check(!resolve("new_stage.27", "donor", 27, NULL, err, sizeof(err)) && !resolve("new_stage.27", "scenery.20", 0, "a.dat", err, sizeof(err)) &&
              !resolve("new_stage.27", "base.8.x", 1, NULL, err, sizeof(err)) && !resolve("new_stage.27", "base.0.bogus", 1, NULL, err, sizeof(err)) &&
              !resolve("new_stage.27", "scenery.3", 7, NULL, err, sizeof(err)),
          "entries: a donor that is no retail stage, a piece past 19, a base past 7, an unknown base member and a scenery number are refused");
    check(resolve("mission.0.0", "stage", 28, NULL, err, sizeof(err)) && !resolve("mission.0.0", "stage", 29, NULL, err, sizeof(err)),
          "entries: a mission may name stages 0 to 28 (27 and 28 are the new stages)");
    check(port_stages_parse_ref("local:0:19", path, sizeof(path), &off, &size, err, sizeof(err)) && strcmp(path, "Model/LOCAL00.MRG") == 0 &&
              off == g_stage_scene_offsets[0][19] && size == g_stage_scene_offsets[0][20] - g_stage_scene_offsets[0][19],
          "references: local:0:19 is piece 19 of Model/LOCAL00.MRG at the disc's offsets");
    check(port_stages_parse_ref("battle:2:1", path, sizeof(path), &off, &size, err, sizeof(err)) && strcmp(path, "Model/BATTLE02.MRG") == 0,
          "references: battle:2:1 is piece 1 of Model/BATTLE02.MRG");
    check(!port_stages_parse_ref("local:23:0", path, sizeof(path), &off, &size, err, sizeof(err)) && strstr(err, "empty") != NULL &&
              !port_stages_parse_ref("local:27:0", path, sizeof(path), &off, &size, err, sizeof(err)) &&
              !port_stages_parse_ref("local:0:x", path, sizeof(path), &off, &size, err, sizeof(err)) &&
              !port_stages_parse_ref("model:0:1", path, sizeof(path), &off, &size, err, sizeof(err)),
          "references: an empty disc piece (stage 23 piece 0), a stage past 26, a bad number and an unknown archive are refused");
}

static void test_mod(void)
{
    uint8_t hsd[512], tpl[256];
    size_t hsd_n = port_selftest_synth_hsd(hsd, sizeof(hsd));
    size_t tpl_n = port_selftest_synth_tpl(tpl, sizeof(tpl));
    const uint32_t* t0 = g_stage_scene_offsets[0];
    uint32_t r0 = (uint32_t)((hsd_n + 31) & ~(size_t)31);
    uint32_t r9 = ((t0[10] - t0[9]) + 31u) & ~31u;
    uint32_t r19 = ((t0[20] - t0[19]) + 31u) & ~31u;
    char path[600];
    PortModScan* scan;
    PortModIndex* idx;
    PortModUi ui;
    const StageDef* sd;
    int i, parsed = 0, n_slots = 0;

    put_text("st/newmap/data/stage.toml",
            "[new_stage.27]\n"
            "donor = 0\n"
            "scenery.0 = \"pieces/ground.dat\"\n"
            "scenery.9 = \"local:0:9\"\n"
            "scenery.19 = \"local:0:19\"\n"
            "base.0.x = 100.0\n"
            "base.0.type = 3\n"
            "place.9.flags_f = 0\n");
    put_raw("st/newmap/pieces/ground.dat", hsd, hsd_n);
    put_raw("st/newmap/files/Texture/MINIMAP.MRG/027.tpl", tpl, tpl_n);
    put_text("st/bad/data/stage.toml",
            "[new_stage.27]\n"
            "scenery.1 = \"pieces/missing.dat\"\n"
            "scenery.2 = \"local:23:0\"\n");
    snprintf(path, sizeof(path), "%s/st", g_tmp);
    scan = port_mods_scan(path);
    check(port_mods_scan_count(scan) == 2, "mod: two synthetic stage mods found");
    for (i = 0; i < port_mods_scan_count(scan); i++) {
        port_mods_scan_get(scan, i, &ui);
        if (strcmp(ui.name, "newmap") == 0) {
            char text[300];
            int lv, k, minimap_line = 0, stale_line = 0;

            check(ui.refused == 0 && ui.records == 1, "mod: the stage's own piece (an HSD archive) and the minimap record pass the scan");
            for (k = 0; port_mods_scan_message(scan, i, k, &lv, text, sizeof(text)); k++) {
                minimap_line |= strstr(text, "MINIMAP.MRG/027.tpl") != NULL && strstr(text, "the minimap of stage 27") != NULL;
                stale_line |= strstr(text, "MINIMAP.MRG") != NULL && strstr(text, "may not reach") != NULL;
            }
            check(minimap_line && !stale_line, "mod: the Mods tab names record 27 of MINIMAP.MRG as stage 27's minimap (no 'range checks may not reach it' line)");
        } else {
            check(ui.refused == 2, "mod: a missing piece file and an empty disc piece are refused");
        }
    }
    idx = port_mods_resolve(scan, "newmap", "bad", 1);
    port_mods_install(idx);
    sd = stage_def_get(27);
    check(port_stage_defined(27) && sd != NULL && sd->place[0].model_id == 7700 && sd->place[9].model_id == 7709 && sd->place[19].model_id == 7719 &&
              sd->place[1].model_id == MODEL_ID_NONE && sd->place[9].flags_f == 0,
          "install: stage 27's placements get the stage's own model ids (5000 + 100 * 27 + piece) for its pieces, none for the others, then the mod's edits");
    check(sd != NULL && memcmp(sd->env, stage_def_get(0)->env, sizeof(sd->env)) == 0, "install: its lights and fog are the donor's (stage 0)");
    check(map_stage_nodes[27][0].x == 100.0f && map_stage_nodes[27][0].type == 3 && map_stage_nodes[27][1].x == map_stage_nodes[0][1].x &&
              map_stage_nodes[27][1].type == map_stage_nodes[0][1].type,
          "install: its base row is the donor's with the mod's base edits");
    check(g_stage_scene_offsets[27][0] == 0 && g_stage_scene_offsets[27][1] == r0 && g_stage_scene_offsets[27][9] == r0 &&
              g_stage_scene_offsets[27][10] == r0 + r9 && g_stage_scene_offsets[27][19] == r0 + r9 && g_stage_scene_offsets[27][20] == r0 + r9 + r19,
          "install: its offset table puts the pieces one after the other on 32-byte boundaries");
    check(port_mods_virtual_length("Model/LOCAL27.MRG", 0) == (int32_t)(r0 + r9 + r19) && port_mods_live_record_mod("Model/LOCAL27.MRG", 19) != NULL,
          "install: the empty Model/LOCAL27.MRG of the disc is as long as the pieces need, and they are records of the mod");
    {
        /* the game's own scene loader cuts the archive into the slots */
        for (i = 0x14; i < 0x28; i++) {
            if (g_model_slots[i] == NULL) {
                model_create(i);
            }
        }
        check(model_load_scene(1, 27, 1) == 1, "loader: model_load_scene(LOCAL, 27) queues Model/LOCAL27.MRG");
        port_dvd_pump();
        for (i = 0x14; i < 0x28; i++) {
            ModelSlot* m = g_model_slots[i];

            if (m != NULL && !m->loading && m->state >= 0 && m->jobj != NULL) {
                parsed |= 1 << (i - 0x14);
                n_slots++;
            }
        }
        check(parsed == ((1 << 0) | (1 << 9) | (1 << 19)) && n_slots == 3,
              "loader: model_scene_load_done parses exactly the three pieces: the mod's archive into slot 0x14 and the disc's pieces 9 and 19 of "
              "stage 0 into 0x1D and 0x27");
    }
    {
        /* a reference reads the disc's bytes: piece 19 of the record equals piece 19 of LOCAL00.MRG */
        DVDFileInfo a, b;
        uint8_t* x = (uint8_t*)malloc(r19 + 64);
        uint8_t* y = (uint8_t*)malloc(r19 + 64);
        int same = 0;

        if (x != NULL && y != NULL && DVDOpen("Model/LOCAL27.MRG", &a)) {
            if (DVDOpen("Model/LOCAL00.MRG", &b)) {
                uint32_t n = t0[20] - t0[19];

                memset(x, 0, r19);
                memset(y, 0, r19);
                if (DVDReadPrio(&b, y, (s32)n, (s32)t0[19], 2) > 0) {
                    port_mods_patch_read("Model/LOCAL27.MRG", (int32_t)(r0 + r9), x, (int32_t)n);
                    same = memcmp(x, y, n) == 0;
                }
                DVDClose(&b);
            }
            DVDClose(&a);
        }
        check(same, "records: the reference local:0:19 serves the bytes of piece 19 of the disc's Model/LOCAL00.MRG");
        free(x);
        free(y);
    }
    {
        AssetEntry* e;

        asset_release(2, 0);
        check(asset_load(2, 0, 27) == 1, "minimap: asset_load(2, 0, 27) reads the mod's appended record 27 of Texture/MINIMAP.MRG");
        port_dvd_pump();
        e = asset_find(2, 0);
        check(e != NULL && e->palette != NULL && e->palette != ASSET_LOADING, "minimap: the record is registered as the stage's minimap");
        asset_release(2, 0);
        check(asset_load(2, 0, 28) == 0, "minimap: a stage of 23 or more without a record loads nothing (as the game's own asset_load)");
    }
    port_mods_install(NULL);
    port_mods_scan_free(scan);
    check(!port_stage_defined(27) && offsets_zero(27) && rows_empty(27) && stage_def_get(27)->place[0].model_id == MODEL_ID_NONE &&
              port_mods_virtual_length("Model/LOCAL27.MRG", 0) == 0,
          "uninstall: stage 27 is back to the disc's (no base, no scenery, the blank record, a 0-byte file)");
    check(asset_load(2, 0, 27) == 0, "uninstall: no minimap for stage 27 any more");
}

int port_selftest_stages(void)
{
    char tmp[300];

    failures = 0;
    if (!port_fs_temp_dir(tmp, sizeof(tmp))) {
        check(0, "stages: no temp folder");
        return failures;
    }
    snprintf(g_tmp, sizeof(g_tmp), "%syugioh_fk_stages_%u", tmp, (unsigned)(time(NULL) ^ (unsigned)clock()));
    port_fs_remove_tree(g_tmp);
    SDL_CreateDirectory(g_tmp);
    port_mods_install(NULL);

    test_retail("no mods");
    test_entries();
    test_mod();
    test_retail("after the mod");

    port_mods_install(NULL);
    port_fs_remove_tree(g_tmp);
    printf("[selftest] stages: %d failure(s)\n", failures);
    return failures;
}
