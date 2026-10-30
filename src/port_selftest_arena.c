/*
 * Self test of the arena checks (port_arena_check.h, port/docs/mods.md "Arena values the mod loader refuses"): the cursor-mask rule on
 * the disc's twenty arenas and on hand-made masks, the disc's terrain grids (maps 000-024 hold only usable ids, map025 does not), the
 * engagement scan of a script, and synthetic mods through the mod loader: a mod that holds the disc's own values (the arena and duel
 * tables as --dump-data writes them, the disc's map025 grid and a disc script as files) loads with nothing refused, and each unsafe value
 * is refused with its message (arena masks, a terrain cell, an engagement byte in a whole-file script and in a new mission's script, a
 * duel's arena); a new stage that keeps the disc's map025 grid gets a line among the conflicts; masks that hang only in the combination
 * of two mods are put back at install. Synthetic mods in a scratch folder only. Called from port_selftest.c.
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
#include <game/scene_def.h>

#include "file_convert.h"
#include "port_arena_check.h"
#include "port_data_tables.h"
#include "port_mods.h"
#include "port_mods_fs.h"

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

/* A file of the disc as its bytes are on the disc (no conversion); NULL when missing. */
static uint8_t* disc_file(const char* name, size_t* size)
{
    DVDFileInfo fi;
    uint8_t* buf = NULL;

    *size = 0;
    if (!DVDOpen(name, &fi)) {
        return NULL;
    }
    buf = (uint8_t*)malloc(fi.length + 32);
    if (buf != NULL && DVDReadPrio(&fi, buf, (s32)fi.length, 0, 2) == (s32)fi.length) {
        *size = fi.length;
    } else {
        free(buf);
        buf = NULL;
    }
    DVDClose(&fi);
    return buf;
}

/* --dump-data's text of one table. */
static char* dump_table(const char* name)
{
    FILE* f = tmpfile();
    long size;
    char* text;

    if (f == NULL) {
        return NULL;
    }
    port_data_dump(f, name);
    size = ftell(f);
    fseek(f, 0, SEEK_SET);
    text = (char*)malloc((size_t)size + 1);
    if (fread(text, 1, (size_t)size, f) != (size_t)size) {
        size = 0;
    }
    text[size] = '\0';
    fclose(f);
    return text;
}

/* The live table through the writable pointer (a read of the const `arena_defs` may be assumed not to change across the install). */
static void live_masks(int a, uint16_t m[PORT_ARENA_MASKS])
{
    const ArenaDef* t = (const ArenaDef*)port_data_arena_defs();

    m[0] = t[a].cursor_mask[0];
    m[1] = t[a].cursor_mask[1];
    m[2] = t[a].cursor_mask[2];
    m[3] = t[a].cursor_mask_b;
    m[4] = t[a].cursor_mask_c;
}

static void test_rule(void)
{
    char why[300];
    uint16_t m[PORT_ARENA_MASKS];
    int a, ok = 1, have = 1;

    for (a = 0; a < PORT_ARENA_COUNT; a++) {
        have &= port_arena_disc_masks(a, m);
        if (have) {
            ok &= port_arena_masks_ok(a, m, why, sizeof(why)) == (a != 19);
        }
    }
    check(have && ok, "arena rule: of the disc's 20 arenas only 19 (all masks 0) fails the camera cursor check");
    check(port_arena_usable(18, why, sizeof(why)) && !port_arena_usable(19, why, sizeof(why)) && strstr(why, "hang") != NULL &&
              !port_arena_usable(20, why, sizeof(why)) && strstr(why, "crash") != NULL && !port_arena_usable(255, why, sizeof(why)),
          "arena rule: arenas 0-18 can hold a battle, 19 hangs it, 20 and more crash it");
    {
        const uint16_t row1_empty[5] = { 0x3FF, 0, 0x3FF, 7, 7 }, high_bits[5] = { 0x3FF, 0xFC00, 0x3FF, 7, 7 }, god[5] = { 0, 4, 0, 3, 1 },
                       col3[5] = { 0, 8, 0, 3, 1 }, no_b[5] = { 0x3FF, 0x3FF, 0x3FF, 0x20, 7 }, no_c[5] = { 0x3FF, 0x3FF, 0x3FF, 7, 0 },
                       row1_only[5] = { 0, 1, 0, 1, 1 }, start_row0[5] = { 8, 1, 0, 1, 1 };

        check(!port_arena_masks_ok(5, row1_empty, why, sizeof(why)) && !port_arena_masks_ok(5, high_bits, why, sizeof(why)),
              "arena rule: row 1 needs a bit among positions 0-9 (bits 10-15 are never read)");
        check(port_arena_masks_ok(14, god, why, sizeof(why)) && port_arena_masks_ok(17, god, why, sizeof(why)) &&
                  !port_arena_masks_ok(5, god, why, sizeof(why)) && strstr(why, "start position 3") != NULL &&
                  !port_arena_masks_ok(14, col3, why, sizeof(why)) && strstr(why, "start position 2") != NULL,
              "arena rule: some row must allow the start column (2 in arenas 14, 17, 18; 3 elsewhere): the God-summon masks [0, 4, 0] pass "
              "there and hang arena 5");
        check(!port_arena_masks_ok(0, no_b, why, sizeof(why)) && strstr(why, "cursor_mask_b") != NULL && !port_arena_masks_ok(0, no_c, why, sizeof(why)) &&
                  strstr(why, "cursor_mask_c") != NULL,
              "arena rule: cursor_mask_b and _c need a bit among positions 0-4");
        check(!port_arena_masks_ok(0, row1_only, why, sizeof(why)) && port_arena_masks_ok(0, start_row0, why, sizeof(why)),
              "arena rule: a row 1 that allows only position 0 needs another row with position 3");
    }
    check(port_arena_terrain_id_ok(0x63, why, sizeof(why)) && port_arena_terrain_id_ok(0x11, why, sizeof(why)) &&
              port_arena_terrain_id_ok(16, why, sizeof(why)) && !port_arena_terrain_id_ok(19, why, sizeof(why)) &&
              !port_arena_terrain_id_ok(0x20, why, sizeof(why)),
          "terrain ids: 0-18 and the wall 0x63 are usable, 19 and 20-0x62 are not");
}

static void test_disc_terrain(void)
{
    int s, x, z, id, clean = 1, have = 1;
    char why[300];
    const uint8_t* g;

    for (s = 0; s <= 24; s++) {
        g = port_arena_disc_terrain(s);
        have &= g != NULL;
        if (g != NULL && port_arena_check_terrain(g, NULL, &x, &z, &id, why, sizeof(why)) != 0) {
            printf("[selftest] map%03d: id %d at column %d, row %d: %s\n", s, id, x, z, why);
            clean = 0;
        }
    }
    check(have && clean, "disc terrain: maps 000-024 exist and hold only ids a battle can use (so the strict rule refuses none of them)");
    g = port_arena_disc_terrain(25);
    check(g != NULL && port_arena_check_terrain(g, NULL, &x, &z, &id, why, sizeof(why)) > 0 && port_arena_check_terrain(g, g, &x, &z, &id, why, sizeof(why)) == 0,
          "disc terrain: map025 (debug only) holds unusable ids, and is accepted against itself");
    check(port_arena_disc_terrain(27) == NULL && port_arena_disc_terrain(28) == NULL, "disc terrain: maps 027 and 028 are not on the disc");
}

#define CMD(i) (lsc + 0x130 + (i) * 16)

static void test_script_scan(void)
{
    static uint8_t lsc[PORT_LSC_SIZE];
    char why[600];

    memset(lsc, 0, sizeof(lsc));
    CMD(5)[1] = 33;
    CMD(5)[11] = 0xFF;
    CMD(6)[1] = 33;
    CMD(6)[11] = 10;
    check(port_arena_check_script(lsc, sizeof(lsc), why, sizeof(why)) == 0, "script scan: engagements in the terrain's arena (0xFF) and in arena 10 pass");
    CMD(6)[11] = 19;
    CMD(7)[1] = 33;
    CMD(7)[11] = 40;
    check(port_arena_check_script(lsc, sizeof(lsc), why, sizeof(why)) == 2 && strstr(why, "command 6 ") != NULL && strstr(why, "arena 19") != NULL,
          "script scan: arena 19 and arena 40 are found, the first named");
    memset(lsc, 0, sizeof(lsc));
    CMD(9)[1] = 41; /* opcode 41 reads the next record as data */
    CMD(10)[1] = 33;
    CMD(10)[11] = 19;
    check(port_arena_check_script(lsc, sizeof(lsc), why, sizeof(why)) == 0, "script scan: the data record after opcode 41 is not a command");
}

static int msg_has(const PortModScan* scan, int pos, const char* needle)
{
    PortModUi ui;
    char text[600];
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

static void test_mods(void)
{
    static uint8_t lsc[PORT_LSC_SIZE];
    char path[700];
    char* arena = dump_table("arena");
    char* duel = dump_table("debug_duel");
    size_t n25 = 0, ny01 = 0;
    uint8_t* map25 = disc_file("map025_map_025.dat", &n25);
    uint8_t* y01 = disc_file("y01.lsc", &ny01);
    PortModScan* scan;
    PortModUi ui;
    int pos;

    if (arena == NULL || duel == NULL || map25 == NULL || n25 != PORT_TERRAIN_SIZE || y01 == NULL || ny01 != PORT_LSC_SIZE) {
        check(0, "arena mods: the disc's tables and files for the synthetic mods");
        goto done;
    }
    /* the disc's own values */
    put_text("am/retail/data/arena.toml", arena);
    put_text("am/retail/data/debug_duel.toml", duel);
    put_raw("am/retail/files/map025_map_025.dat", map25, n25);
    put_raw("am/retail/files/y01.lsc", y01, ny01);
    /* masks */
    put_text("am/masks/data/arena.toml",
             "[arena.5]\ncursor_mask = [1023, 0, 1023]\n"
             "[arena.6]\ncursor_mask = [0, 4, 0]\n"
             "[arena.7]\ncursor_mask_b = 0\n"
             "[arena.8]\ncursor_mask = [0, 1023, 0]\n");
    /* duels */
    put_text("am/duel/data/debug_duel.toml", "[debug_duel.0.3]\nscene_arg = 19\n[debug_duel.1.2]\nscene_arg = 25\n[debug_duel.1.3]\nscene_arg = 12\n");
    /* terrain: a new stage's file with ids 19 and 20; map025 with one cell changed to 40 (refused) and one to 5 (accepted) */
    {
        uint8_t* t = (uint8_t*)malloc(PORT_TERRAIN_SIZE);

        memset(t, 0, PORT_TERRAIN_SIZE);
        t[PORT_TERRAIN_IDS_OFF + 12 * 90 + 40] = 19;
        t[PORT_TERRAIN_IDS_OFF + 50 * 90 + 3] = 20;
        t[PORT_TERRAIN_IDS_OFF + 51 * 90 + 3] = 0x63;
        put_raw("am/terrain/files/map027_map_027.dat", t, PORT_TERRAIN_SIZE);
        memcpy(t, map25, PORT_TERRAIN_SIZE);
        t[PORT_TERRAIN_IDS_OFF + 45 * 90 + 45] = t[PORT_TERRAIN_IDS_OFF + 45 * 90 + 45] == 40 ? 41 : 40;
        put_raw("am/terrain25/files/map025_map_025.dat", t, PORT_TERRAIN_SIZE);
        memcpy(t, map25, PORT_TERRAIN_SIZE);
        t[PORT_TERRAIN_IDS_OFF + 45 * 90 + 45] = 5;
        put_raw("am/terrain25ok/files/map025_map_025.dat", t, PORT_TERRAIN_SIZE);
        free(t);
    }
    /* scripts: a whole-file y02.lsc and a new mission's script */
    memset(lsc, 0, sizeof(lsc));
    CMD(3)[1] = 33;
    CMD(3)[11] = 19;
    put_raw("am/script/files/y02.lsc", lsc, sizeof(lsc));
    CMD(3)[11] = 25;
    put_raw("am/mission/missions/bad.lsc", lsc, sizeof(lsc));
    put_text("am/mission/data/missions.toml", "[mission.yugi.22]\nscript = \"missions/bad.lsc\"\n");

    snprintf(path, sizeof(path), "%s/am", g_tmp);
    scan = port_mods_scan(path);
    pos = find_mod(scan, "retail", &ui);
    check(pos >= 0 && ui.refused == 0 && ui.whole_files == 2 && ui.data_edits > 100,
          "retail values: the disc's arena and duel tables as --dump-data writes them, the disc's map025 grid and y01.lsc load with nothing refused");
    pos = find_mod(scan, "masks", &ui);
    check(pos >= 0 && ui.refused == 3 && msg_has(scan, pos, "arena.5: refused cursor masks") && msg_has(scan, pos, "arena.6: refused") &&
              msg_has(scan, pos, "arena.7: refused") && !msg_has(scan, pos, "arena.8"),
          "arena masks: an empty row 1, [0, 4, 0] outside the God-summon arenas and an empty cursor_mask_b are refused; [0, 1023, 0] is accepted");
    pos = find_mod(scan, "duel", &ui);
    check(pos >= 0 && ui.refused == 2 && msg_has(scan, pos, "scene_arg = 19") && msg_has(scan, pos, "scene_arg = 25"),
          "duels: a debug duel (the card menu's duels) in arena 19 or 25 is refused, arena 12 is accepted");
    pos = find_mod(scan, "terrain", &ui);
    check(pos >= 0 && ui.refused == 1 && msg_has(scan, pos, "2 terrain cells") && msg_has(scan, pos, "id 19 (0x13) at column 40, row 12"),
          "terrain: a new stage's terrain with ids 19 and 20 is refused (strict: the disc has no map027), the wall id is not counted");
    pos = find_mod(scan, "terrain25", &ui);
    check(pos >= 0 && ui.refused == 1 && msg_has(scan, pos, "1 terrain cell holds") && msg_has(scan, pos, "column 45, row 45"),
          "terrain: map025 with one cell changed to an unusable id is refused for that cell only (the disc's own ids are left alone)");
    pos = find_mod(scan, "terrain25ok", &ui);
    check(pos >= 0 && ui.refused == 0 && ui.whole_files == 1, "terrain: map025 with one cell changed to a usable id is accepted");
    pos = find_mod(scan, "script", &ui);
    check(pos >= 0 && ui.refused == 1 && msg_has(scan, pos, "files/y02.lsc: 1 engagement command cannot start a battle") &&
              msg_has(scan, pos, "names arena 19"),
          "scripts: a whole-file mission script whose engagement names arena 19 is refused");
    pos = find_mod(scan, "mission", &ui);
    check(pos >= 0 && ui.refused == 1 && msg_has(scan, pos, "mission.0.22.script") && msg_has(scan, pos, "names arena 25"),
          "scripts: a new mission's script whose engagement names arena 25 is refused");
    {
        /* the refused masks never reach the table: arena 5 keeps the disc's, arena 8 takes the mod's */
        PortModIndex* idx = port_mods_resolve(scan, "", "retail|duel|terrain|terrain25|terrain25ok|script|mission", 1);
        uint16_t m[PORT_ARENA_MASKS], d[PORT_ARENA_MASKS];

        uint16_t m8[PORT_ARENA_MASKS];

        port_mods_install(idx);
        live_masks(5, m);
        live_masks(8, m8);
        port_arena_disc_masks(5, d);
        check(memcmp(m, d, sizeof(m)) == 0 && m8[0] == 0 && m8[1] == 1023 && m8[2] == 0,
              "install: the refused masks are not applied, the accepted ones are");
        port_mods_install(NULL);
    }
    port_mods_scan_free(scan);

    /* two mods, each fine alone, that together leave arena 9 unusable: [0, 1, 0] (row 1 has only position 0, no row has position 3) */
    put_text("pair/a/data/arena.toml", "[arena.9]\ncursor_mask = [1023, 1, 1023]\n");
    put_text("pair/b/data/arena.toml", "[arena.9]\ncursor_mask.0 = 0\ncursor_mask.2 = 0\n");
    /* a new stage 25 that keeps the disc's map025 grid, and stage 27 with a clean terrain of its own */
    put_text("pair/c/data/stage.toml", "[new_stage.25]\ndonor = 0\n[new_stage.27]\ndonor = 0\n");
    {
        uint8_t* t = (uint8_t*)calloc(1, PORT_TERRAIN_SIZE);

        put_raw("pair/c/files/map027_map_027.dat", t, PORT_TERRAIN_SIZE);
        free(t);
    }
    snprintf(path, sizeof(path), "%s/pair", g_tmp);
    scan = port_mods_scan(path);
    check(find_mod(scan, "a", &ui) >= 0 && ui.refused == 0 && find_mod(scan, "b", &ui) >= 0 && ui.refused == 0 && find_mod(scan, "c", &ui) >= 0 &&
              ui.refused == 0,
          "pair: each mod alone passes the scan");
    {
        PortModIndex* idx = port_mods_resolve(scan, "a|b|c", "", 1);
        PortModIndexInfo info;
        uint16_t m[PORT_ARENA_MASKS], d[PORT_ARENA_MASKS];
        char line[700];
        int i, st25 = 0, st27 = 0;

        port_mods_index_info(idx, &info);
        for (i = 0; port_mods_index_conflict(idx, i, line, sizeof(line)); i++) {
            st25 |= strstr(line, "new_stage.25") != NULL && strstr(line, "map025_map_025.dat (the disc's)") != NULL;
            st27 |= strstr(line, "new_stage.27") != NULL && strstr(line, "terrain") != NULL;
            if (strstr(line, "new_stage.25") != NULL) {
                printf("[selftest]   conflict: %s\n", line);
            }
        }
        check(st25 && !st27, "new stage: stage 25 keeping the disc's map025 grid is named among the conflicts; stage 27 with a clean terrain is not");
        port_mods_install(idx);
        live_masks(9, m);
        port_arena_disc_masks(9, d);
        if (memcmp(m, d, sizeof(m)) != 0) {
            printf("[selftest]   arena 9 after the install: %X %X %X %X %X, the disc's %X %X %X %X %X\n", m[0], m[1], m[2], m[3], m[4], d[0], d[1], d[2], d[3], d[4]);
        }
        check(memcmp(m, d, sizeof(m)) == 0, "pair: the masks the two mods give arena 9 together would hang it; the install puts the disc's back");
        port_mods_install(NULL);
    }
    port_mods_scan_free(scan);
done:
    free(arena);
    free(duel);
    free(map25);
    free(y01);
}

int port_selftest_arena(void)
{
    char tmp[300];

    failures = 0;
    if (!port_fs_temp_dir(tmp, sizeof(tmp))) {
        check(0, "arena: no temp folder");
        return failures;
    }
    snprintf(g_tmp, sizeof(g_tmp), "%syugioh_fk_arena_%u", tmp, (unsigned)(time(NULL) ^ (unsigned)clock()));
    port_fs_remove_tree(g_tmp);
    SDL_CreateDirectory(g_tmp);
    port_mods_install(NULL);

    test_rule();
    test_disc_terrain();
    test_script_scan();
    test_mods();

    port_mods_install(NULL);
    port_fs_remove_tree(g_tmp);
    printf("[selftest] arena: %d failure(s)\n", failures);
    return failures;
}
