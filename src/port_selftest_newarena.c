/*
 * Self test of new battle arenas (port_arenas.h, port/docs/new-arenas.md): the [new_arena.<id>] entries and their refusals, the mod's own
 * view of the arena table (a mod that repairs arena 19 may name it in its terrain, scripts and duels; one that does not may not), a
 * synthetic arena 19 through the mod loader and the game's own scene loader, the fallback of masks that hang only in the combination of
 * several mods, and the way back to the disc's state. Synthetic mods in a scratch folder only. Called from port_selftest.c.
 */
#include "port_loop.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_iostream.h>
#include <dolphin/dvd.h>
#include <game/card_data.h>
#include <game/model.h>
#include <game/scene_def.h>

#include "file_convert.h"
#include "port_arena_check.h"
#include "port_arenas.h"
#include "port_data_tables.h"
#include "port_mods.h"
#include "port_mods_fs.h"
#include "port_toml.h"

extern uint32_t* g_arena_scene_offsets[20]; /* model.c */

static int failures;
static char g_tmp[560];

#define CMD(i) (lsc + 0x130 + (i) * 16)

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

static int msg_has(const PortModScan* scan, int pos, const char* needle)
{
    PortModUi ui;
    char text[700];
    int i, level;

    port_mods_scan_get(scan, pos, &ui);
    for (i = 0; i < ui.messages; i++) {
        if (port_mods_scan_message(scan, pos, i, &level, text, sizeof(text)) && level == 2 && strstr(text, needle) != NULL) {
            printf("[selftest]   %s: %s\n", ui.name, text);
            return 1;
        }
    }
    return 0;
}

static int find_mod(const PortModScan* scan, const char* name, PortModUi* ui)
{
    int i;

    for (i = 0; i < port_mods_scan_count(scan); i++) {
        port_mods_scan_get(scan, i, ui);
        if (strcmp(ui->name, name) == 0) {
            return i;
        }
    }
    return -1;
}

static const ArenaDef* live_arena(int id)
{
    return id < 20 ? (const ArenaDef*)port_data_arena_defs() + id : (const ArenaDef*)port_arena_def(id);
}

static void masks_of(const ArenaDef* a, uint16_t m[PORT_ARENA_MASKS])
{
    m[0] = a->cursor_mask[0];
    m[1] = a->cursor_mask[1];
    m[2] = a->cursor_mask[2];
    m[3] = a->cursor_mask_b;
    m[4] = a->cursor_mask_c;
}

/* One entry through the resolver: 1 when it resolves, with the first edit in *out (its text freed). */
static int resolve1(const char* table, const char* key, const char* toml_value, PortDataEdit* out, char* err, size_t err_size)
{
    char text[200];
    PortToml doc;
    PortDataEditList l;
    int ok;

    memset(&l, 0, sizeof(l));
    memset(out, 0, sizeof(*out));
    snprintf(text, sizeof(text), "[%s]\n%s = %s\n", table, key, toml_value);
    if (!port_toml_parse(text, strlen(text), &doc, err, err_size) || doc.n_entries < 1) {
        return 0;
    }
    ok = port_data_resolve(doc.entries[doc.n_entries - 1].table, doc.entries[doc.n_entries - 1].key, &doc.entries[doc.n_entries - 1].value, &l, err,
                           err_size);
    if (ok && l.n > 0) {
        *out = l.v[0];
        out->text = NULL;
        out->codes = NULL;
        out->blob = NULL;
    }
    port_data_edits_free(&l);
    port_toml_free(&doc);
    return ok;
}

static void test_format(void)
{
    PortDataEdit e;
    char err[400];
    const uint8_t* a19 = (const uint8_t*)port_data_arena_defs() + 19 * sizeof(ArenaDef);

    check(resolve1("new_arena.19", "donor", "1", &e, err, sizeof(err)) && e.kind == PORT_EDIT_NEWARENA && e.arena_id == 19 &&
              e.arena_attr == PORT_NEWARENA_ATTR_DONOR && e.ivalue == 1,
          "format: [new_arena.19] donor = 1 is a new arena's donor");
    check(resolve1("new_arena.19", "scenery.3", "\"battle:1:0\"", &e, err, sizeof(err)) && e.kind == PORT_EDIT_NEWARENA &&
              e.arena_attr == PORT_NEWARENA_ATTR_SCENERY && e.arena_piece == 3 && strcmp(e.key, "new_arena.19.scenery.3") == 0,
          "format: scenery.3 = \"battle:1:0\" is the piece of placement 3");
    check(resolve1("new_arena.19", "env.2.fog_end", "900.0", &e, err, sizeof(err)) && e.kind == PORT_EDIT_FIELD && e.arena_id == 19 &&
              (const uint8_t*)e.target >= a19 && (const uint8_t*)e.target < a19 + sizeof(ArenaDef),
          "format: a member (env.2.fog_end) writes arena 19's own record");
    check(!resolve1("new_arena.19", "donor", "19", &e, err, sizeof(err)) && strstr(err, "0 to 18") != NULL,
          "format: a donor must be a retail arena that holds a battle (0 to 18)");
    check(!resolve1("new_arena.19", "scenery.20", "\"x.dat\"", &e, err, sizeof(err)) && strstr(err, "0 to 19") != NULL,
          "format: a scenery placement is 0 to 19");
    check(!resolve1("new_arena.18", "donor", "1", &e, err, sizeof(err)) && strstr(err, "[new_arena.<id>]") != NULL,
          "format: a retail arena that holds a battle (18) is not a new arena id");
    check(!resolve1("new_arena.99", "donor", "1", &e, err, sizeof(err)), "format: an id past the new arenas is refused");
}

static void test_mods(void)
{
    static uint8_t lsc[PORT_LSC_SIZE];
    char path[700];
    uint8_t* t = (uint8_t*)calloc(1, PORT_TERRAIN_SIZE);
    PortModScan* scan;
    PortModUi ui;
    int pos, i;
    const uint32_t r0 = (g_arena_scene_offsets[1][1] - g_arena_scene_offsets[1][0] + 31u) & ~31u;
    const uint32_t r1 = (g_arena_scene_offsets[1][2] - g_arena_scene_offsets[1][1] + 31u) & ~31u;

    /* a terrain whose only battle ground is arena 19 (and the wall), and a script engagement that names it */
    t[PORT_TERRAIN_IDS_OFF + 12 * 90 + 40] = 19;
    t[PORT_TERRAIN_IDS_OFF + 13 * 90 + 40] = 0x63;
    memset(lsc, 0, sizeof(lsc));
    CMD(3)[1] = 33;
    CMD(3)[11] = 19;

    /* fix19: takes arena 19 over (donor 1, two pieces by reference, the night's fog) and names it everywhere; the duel's file sorts
     * before the arena's, so the arena must be known before the entries are checked */
    put_text("na/fix19/data/a_duel.toml", "[debug_duel.0.3]\nscene_arg = 19\n");
    put_text("na/fix19/data/b_missions.toml", "[mission.yugi.22]\nscript = \"missions/m19.lsc\"\n");
    put_text("na/fix19/data/z_arena.toml",
             "[new_arena.19]\ndonor = 1\nscenery.0 = \"battle:1:0\"\nscenery.1 = \"battle:1:1\"\nenv.2.fog_end = 900.0\n");
    put_raw("na/fix19/files/map027_map_027.dat", t, PORT_TERRAIN_SIZE);
    put_raw("na/fix19/files/y02.lsc", lsc, sizeof(lsc));
    put_raw("na/fix19/missions/m19.lsc", lsc, sizeof(lsc));
    /* masks19: only gives arena 19 camera masks ([arena.19], no scenery): enough for a battle */
    put_text("na/masks19/data/arena.toml", "[arena.19]\ncursor_mask = [0, 8, 0]\ncursor_mask_b = 1\ncursor_mask_c = 1\n");
    put_raw("na/masks19/files/map027_map_027.dat", t, PORT_TERRAIN_SIZE);
    /* bad19: masks that still hang (no row allows the start position 3): refused, and so is its terrain */
    put_text("na/bad19/data/arena.toml", "[arena.19]\ncursor_mask = [0, 1, 0]\ncursor_mask_b = 1\ncursor_mask_c = 1\n");
    put_raw("na/bad19/files/map027_map_027.dat", t, PORT_TERRAIN_SIZE);
    /* use19: names arena 19 without repairing it (another mod's repair does not count: every mod is checked on its own) */
    put_raw("na/use19/files/map027_map_027.dat", t, PORT_TERRAIN_SIZE);
    /* badpiece: a reference to the empty arena 19 and to a piece the disc's arena 1 does not have */
    put_text("na/badpiece/data/arena.toml", "[new_arena.19]\ndonor = 1\nscenery.0 = \"battle:19:0\"\nscenery.1 = \"battle:1:12\"\n");

    snprintf(path, sizeof(path), "%s/na", g_tmp);
    scan = port_mods_scan(path);
    pos = find_mod(scan, "fix19", &ui);
    check(pos >= 0 && ui.refused == 0 && ui.whole_files == 2,
          "view: a mod that takes arena 19 over may name it in its terrain, a whole-file script, a new mission's script and a duel (nothing refused)");
    pos = find_mod(scan, "masks19", &ui);
    check(pos >= 0 && ui.refused == 0 && ui.whole_files == 1, "view: camera masks for arena 19 alone ([arena.19]) make it usable for that mod");
    pos = find_mod(scan, "bad19", &ui);
    check(pos >= 0 && ui.refused == 2 && msg_has(scan, pos, "arena.19: refused cursor masks") && msg_has(scan, pos, "id 19 (0x13)"),
          "view: masks that still hang are refused, and the mod's terrain naming arena 19 with them");
    pos = find_mod(scan, "use19", &ui);
    check(pos >= 0 && ui.refused == 1 && msg_has(scan, pos, "arena 19 would hang"), "view: a mod that does not repair arena 19 may not name it");
    pos = find_mod(scan, "badpiece", &ui);
    check(pos >= 0 && ui.refused == 2 && msg_has(scan, pos, "battle:19:0") && msg_has(scan, pos, "piece 12 of Model/BATTLE01.MRG is empty"),
          "pieces: a reference to arena 19 or to an empty piece is refused");
    {
        PortModIndex* idx = port_mods_resolve(scan, "fix19", "masks19|bad19|use19|badpiece", 1);
        const ArenaDef* a = live_arena(19);
        const ArenaDef* d1 = live_arena(1);
        uint16_t m[PORT_ARENA_MASKS], m1[PORT_ARENA_MASKS];
        char why[300];
        int parsed = 0, n_slots = 0;

        port_mods_install(idx);
        masks_of(a, m);
        masks_of(d1, m1);
        check(port_arena_defined(19) && a->place[0].model_id == 1900 && a->place[1].model_id == 1901 && a->place[2].model_id == MODEL_ID_NONE &&
                  memcmp(m, m1, sizeof(m)) == 0,
              "install: arena 19 is a copy of arena 1 with its own model ids (1900 + piece) for its two pieces, none for the others");
        check(a->env[2].fog_end == 900.0f && a->env[0].fog_end == d1->env[0].fog_end && memcmp(a->env[1].light, d1->env[1].light, sizeof(a->env[1].light)) == 0,
              "install: the mod's member edit (the night's fog end) lands on the copy, the rest is the donor's");
        check(g_arena_scene_offsets[19][0] == 0 && g_arena_scene_offsets[19][1] == r0 && g_arena_scene_offsets[19][2] == r0 + r1 &&
                  g_arena_scene_offsets[19][20] == r0 + r1,
              "install: arena 19's offset table puts the two pieces one after the other on 32-byte boundaries");
        check(port_mods_virtual_length("Model/BATTLE19.MRG", 0) == (int32_t)(r0 + r1) && port_mods_live_record_mod("Model/BATTLE19.MRG", 1) != NULL,
              "install: the disc's empty Model/BATTLE19.MRG is as long as the pieces need");
        check(arena_def_get(19) == a && port_arena_usable(19, why, sizeof(why)), "install: the live table holds a battle in arena 19");
        for (i = 0x14; i < 0x28; i++) {
            if (g_model_slots[i] == NULL) {
                model_create(i);
            }
        }
        check(model_load_scene(0, 19, 1) == 1, "loader: model_load_scene(BATTLE, 19) queues Model/BATTLE19.MRG");
        port_dvd_pump();
        for (i = 0x14; i < 0x28; i++) {
            ModelSlot* s = g_model_slots[i];

            if (s != NULL && !s->loading && s->state >= 0 && s->jobj != NULL) {
                parsed |= 1 << (i - 0x14);
                n_slots++;
            }
        }
        check(parsed == 3 && n_slots == 2, "loader: model_scene_load_done parses arena 1's pieces 0 and 1 into slots 0x14 and 0x15");
        port_mods_install(NULL);
        masks_of(a, m);
        check(!port_arena_defined(19) && g_arena_scene_offsets[19][20] == 0 && m[1] == 0 && a->place[0].model_id == MODEL_ID_NONE &&
                  port_mods_virtual_length("Model/BATTLE19.MRG", 0) == 0 && !port_arena_usable(19, why, sizeof(why)),
              "uninstall: arena 19 is the disc's again (empty, a 0-byte file, no camera position)");
    }
    port_mods_scan_free(scan);
    free(t);
}

/* New arenas 20..49: the entries, `like`, the game's hooks (arena_def_get, the offset table, port_arena_like), a mod's own view, a new
 * arena through the mod loader (a file the disc does not have) and the game's scene loader, and the way back. */
static void test_new_ids(void)
{
    static uint8_t lsc[PORT_LSC_SIZE];
    PortDataEdit e;
    char err[400], path[700];
    uint8_t* t = (uint8_t*)calloc(1, PORT_TERRAIN_SIZE);
    PortModScan* scan;
    PortModUi ui;
    int pos, i;
    const uint32_t r0 = (g_arena_scene_offsets[2][1] - g_arena_scene_offsets[2][0] + 31u) & ~31u;

    check(resolve1("new_arena.20", "donor", "2", &e, err, sizeof(err)) && e.arena_id == 20 && resolve1("new_arena.49", "like", "14", &e, err, sizeof(err)) &&
              e.arena_attr == PORT_NEWARENA_ATTR_LIKE && e.ivalue == 14,
          "format: ids 20 to 49 are new arenas; like = 14 names the retail arena it behaves like");
    check(!resolve1("new_arena.50", "donor", "2", &e, err, sizeof(err)) && strstr(err, "19 to 49") != NULL &&
              !resolve1("new_arena.20", "like", "20", &e, err, sizeof(err)) && strstr(err, "0 to 19") != NULL,
          "format: id 50 and a `like` that is no retail arena are refused");
    check(arena_def_get(20) == NULL && arena_def_get(49) == NULL && port_arena_like(20) == 20 && port_arena_like(0x63) == 0x63 &&
              port_arena_like(2) == 2 && port_arena_scene_offsets(20) != NULL && port_arena_scene_offsets(20)[20] == 0 &&
              port_arena_scene_offsets(50) == NULL && port_arena_scene_offsets(19) == g_arena_scene_offsets[19],
          "hooks without a mod: arena_def_get(20..49) is NULL as in the game, port_arena_like is the id itself, empty offset tables");

    t[PORT_TERRAIN_IDS_OFF + 20 * 90 + 20] = 20;
    memset(lsc, 0, sizeof(lsc));
    CMD(5)[1] = 33;
    CMD(5)[11] = 20;
    /* new20: arena 20 from arena 2 (the sea shore), one piece, named by its terrain, a script and a duel */
    put_text("nb/new20/data/arena.toml", "[new_arena.20]\ndonor = 2\nscenery.0 = \"battle:2:0\"\nenv.1.fog_end = 1234.0\n"
                                         "[debug_duel.1.4]\nscene_arg = 20\n");
    put_raw("nb/new20/files/map027_map_027.dat", t, PORT_TERRAIN_SIZE);
    put_raw("nb/new20/files/y03.lsc", lsc, sizeof(lsc));
    /* use20: names arena 20 without defining it */
    put_raw("nb/use20/files/map027_map_027.dat", t, PORT_TERRAIN_SIZE);
    put_text("nb/use20/data/duel.toml", "[debug_duel.1.4]\nscene_arg = 20\n");
    /* like14: behaves like the God-summon arena 14 (camera start column 2), so masks without column 2 hang it */
    put_text("nb/like14/data/arena.toml", "[new_arena.21]\ndonor = 1\nlike = 14\ncursor_mask = [0, 8, 0]\ncursor_mask_b = 1\ncursor_mask_c = 1\n");
    snprintf(path, sizeof(path), "%s/nb", g_tmp);
    scan = port_mods_scan(path);
    pos = find_mod(scan, "new20", &ui);
    check(pos >= 0 && ui.refused == 0 && ui.whole_files == 2, "view: a mod that defines arena 20 may name it in its terrain, a script and a duel");
    pos = find_mod(scan, "use20", &ui);
    check(pos >= 0 && ui.refused == 2 && msg_has(scan, pos, "arena 20 is not defined") && msg_has(scan, pos, "scene_arg = 20"),
          "view: a mod that names arena 20 without defining it is refused (terrain and duel)");
    pos = find_mod(scan, "like14", &ui);
    check(pos >= 0 && ui.refused == 1 && msg_has(scan, pos, "new_arena.21: refused cursor masks") && msg_has(scan, pos, "start position 2"),
          "view: an arena that behaves like arena 14 starts its camera on column 2, and masks without it are refused");
    {
        PortModIndex* idx = port_mods_resolve(scan, "new20", "use20|like14", 1);
        const ArenaDef* a;
        DVDFileInfo fi;
        int opened, parsed = 0;

        port_mods_install(idx);
        a = arena_def_get(20);
        check(a != NULL && a == (const ArenaDef*)port_arena_def(20) && port_arena_defined(20) && a->place[0].model_id == 2000 &&
                  a->place[1].model_id == MODEL_ID_NONE && a->env[1].fog_end == 1234.0f && a->cam_max == arena_def_get(2)->cam_max,
              "install: arena_def_get(20) finds the copy of arena 2 with its own model id (2000) and the mod's member edit");
        check(port_arena_like(20) == 2 && port_arena_like(19) == 19, "install: arena 20 behaves like its donor (2: the shore's sounds, water on the map)");
        check(port_arena_scene_offsets(20)[1] == r0 && port_arena_scene_offsets(20)[20] == r0 && port_mods_virtual_length("Model/BATTLE20.MRG", 32) == (int32_t)r0,
              "install: arena 20's offset table holds its piece, and Model/BATTLE20.MRG is as long as the piece needs");
        opened = DVDOpen("Model/BATTLE20.MRG", &fi);
        if (opened) {
            DVDClose(&fi);
        }
        check(opened, "install: Model/BATTLE20.MRG, which the disc does not have, opens");
        for (i = 0x14; i < 0x28; i++) {
            if (g_model_slots[i] == NULL) {
                model_create(i);
            }
        }
        check(model_load_scene(0, 20, 1) == 1, "loader: model_load_scene(BATTLE, 20) queues Model/BATTLE20.MRG");
        port_dvd_pump();
        for (i = 0x14; i < 0x28; i++) {
            ModelSlot* s = g_model_slots[i];

            if (s != NULL && !s->loading && s->state >= 0 && s->jobj != NULL) {
                parsed |= 1 << (i - 0x14);
            }
        }
        check(parsed == 1, "loader: model_scene_load_done cuts it with the new arena's table (arena 2's piece 0 into slot 0x14)");
        port_mods_install(NULL);
        opened = DVDOpen("Model/BATTLE20.MRG", &fi);
        if (opened) {
            DVDClose(&fi);
        }
        check(arena_def_get(20) == NULL && port_arena_like(20) == 20 && port_arena_scene_offsets(20)[20] == 0 && !opened,
              "uninstall: arena 20 is gone again (arena_def_get NULL, no file)");
    }
    port_mods_scan_free(scan);
    free(t);
}

/* Masks that hang only in the combination of several mods: arena 19 falls back to the masks of the last mod that gave it its camera. */
static void test_fallback(void)
{
    ArenaDef* a = (ArenaDef*)port_data_arena_defs() + 19;
    uint16_t fb[PORT_ARENA_IDS][PORT_ARENA_MASKS];
    uint8_t has[PORT_ARENA_IDS];
    uint16_t m[PORT_ARENA_MASKS];

    memset(fb, 0, sizeof(fb));
    memset(has, 0, sizeof(has));
    fb[19][0] = 8;
    fb[19][1] = 1;
    fb[19][3] = 1;
    fb[19][4] = 1;
    has[19] = 1;
    a->cursor_mask[0] = 0;
    a->cursor_mask[1] = 1;
    a->cursor_mask[2] = 0;
    a->cursor_mask_b = 1;
    a->cursor_mask_c = 1;
    check(port_arena_fix_installed((const uint16_t(*)[PORT_ARENA_MASKS])fb, has) == 1, "fallback: one arena is put right");
    masks_of(a, m);
    check(memcmp(m, fb[19], sizeof(m)) == 0, "fallback: arena 19 takes the masks of the last mod that gave it its camera");
    a->cursor_mask[0] = 0;
    has[19] = 0;
    port_arena_fix_installed((const uint16_t(*)[PORT_ARENA_MASKS])fb, has);
    masks_of(a, m);
    check(m[0] == 0 && m[1] == 0 && m[2] == 0 && m[3] == 0 && m[4] == 0, "fallback: without one, arena 19 gets the disc's masks back (none)");
    port_mods_install(NULL);
}

int port_selftest_newarena(void)
{
    char tmp[300];

    failures = 0;
    if (!port_fs_temp_dir(tmp, sizeof(tmp))) {
        check(0, "new arenas: no temp folder");
        return failures;
    }
    snprintf(g_tmp, sizeof(g_tmp), "%syugioh_fk_newarena_%u", tmp, (unsigned)(time(NULL) ^ (unsigned)clock()));
    port_fs_remove_tree(g_tmp);
    SDL_CreateDirectory(g_tmp);
    port_mods_install(NULL);

    test_format();
    test_mods();
    test_new_ids();
    test_fallback();

    port_mods_install(NULL);
    port_fs_remove_tree(g_tmp);
    printf("[selftest] new arenas: %d failure(s)\n", failures);
    return failures;
}
