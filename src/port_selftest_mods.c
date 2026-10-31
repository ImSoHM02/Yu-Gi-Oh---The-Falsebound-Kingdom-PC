/*
 * Self test of the mod loader (--selftest, called from port_selftest.c). Synthetic files only: every mod it uses is written
 * to a scratch folder in the system's temp directory at test time (bytes made from a counter, nothing from the game) and
 * removed afterwards.
 *
 * Part 1 checks the pure rules (path safety, game path keys, wildcard rules, link containment). Part 2 checks the layout table
 * against the disc (every archive's original size, every record's room). Part 3 scans synthetic mods and checks what the scan
 * accepts and refuses (size limits, record names, links), the load order and the conflicts, and the bytes the record patch
 * produces for reads that cover one record, part of one, or several (the straddling cases). Part 4 runs real requests of the
 * game's own loader against the real disc with mods installed: a whole file with the converted layout, a record of Texture/
 * MINIMAP.MRG, a size change, a record appended past the end of an archive, a file the disc does not have, and the return to the
 * disc's bytes after uninstalling. Part 5 is the menu's back end (order and enabled state in the settings).
 */
#include "port_loop.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_iostream.h>
#include <dolphin/dvd.h>
#include <game/dvd_file.h>
#include <game/sys_init.h>

#include "port_mods.h"
#include "port_mods_fs.h"
#include "port_mods_layouts.h"
#include "port_settings.h"

static int failures;

static void check(int ok, const char* what)
{
    printf("[selftest] %s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) {
        failures++;
    }
}

static char g_tmp[560];

/* valid synthetic records (port_selftest_moddata.c): a TPL texture (96 bytes) and an HSD model archive, for the mods whose records the scan now opens */
static uint8_t g_tpl[128], g_hsd[512];
static size_t g_tpl_n, g_hsd_n;

/* ---- scratch files ------------------------------------------------------------------------------------------------- */

static void put_file(const char* rel, const void* data, size_t n)
{
    char path[900];
    char* slash;
    SDL_IOStream* io;

    snprintf(path, sizeof(path), "%s/%s", g_tmp, rel);
    slash = strrchr(path, '/');
    if (slash != NULL) {
        *slash = '\0';
        SDL_CreateDirectory(path);
        *slash = '/';
    }
    io = SDL_IOFromFile(path, "wb");
    if (io != NULL) {
        if (n > 0) {
            SDL_WriteIO(io, data, n);
        }
        SDL_CloseIO(io);
    }
}

/* a valid record padded with zeros to `total` bytes (the way the disc's records are) */
static void put_padded(const char* rel, const uint8_t* rec, size_t n, size_t total)
{
    uint8_t* b = (uint8_t*)calloc(total, 1);

    memcpy(b, rec, n);
    put_file(rel, b, total);
    free(b);
}

/* n bytes: seed, seed + 1, ... */
static void put_pattern(const char* rel, size_t n, uint8_t seed)
{
    uint8_t* b = (uint8_t*)malloc(n > 0 ? n : 1);
    size_t i;

    for (i = 0; i < n; i++) {
        b[i] = (uint8_t)(seed + i);
    }
    put_file(rel, b, n);
    free(b);
}

static void put_text(const char* rel, const char* text)
{
    put_file(rel, text, strlen(text));
}

static void be32(uint8_t* p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

/* ---- part 1: pure rules ----------------------------------------------------------------------------------------------- */

static void test_pure(void)
{
    static const char* const bad[] = { "", "/abs/x.bin", "\\abs", "C:/x.bin", "a/../b", "../x", "a/./b", "a\\b", "a//b", "a/b/",
                                       "x.dat:stream", ".. /x", "a/b.", "a/b ", "a/*.bin", "a/b?.bin", "a/\tb", "..", "a/..", "./a" };
    static const char* const good[] = { "Model/MONSTER.MRG/042.dat", "y01.lsc", "a b/c.d", "a/.hidden", "x/y/z.bin", "a-b_c/(d).e" };
    char key[160];
    unsigned i;
    int all_bad = 1, all_good = 1;

    for (i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        if (port_mods_rel_path_ok(bad[i])) {
            printf("[selftest] path accepted but should not be: \"%s\"\n", bad[i]);
            all_bad = 0;
        }
    }
    for (i = 0; i < sizeof(good) / sizeof(good[0]); i++) {
        if (!port_mods_rel_path_ok(good[i])) {
            printf("[selftest] path refused but should be fine: \"%s\"\n", good[i]);
            all_good = 0;
        }
    }
    check(all_bad, "mod paths: empty, absolute, drive, \"..\", \".\", backslash, empty component, stream colon, trailing dot or space, wildcard and control characters are refused");
    check(all_good, "mod paths: ordinary relative paths (spaces, dots inside names, hidden names) are accepted");
    check(port_mods_rel_path_ok(NULL) == 0, "mod paths: NULL is refused");

    port_path_key("Model\\MONSTER.MRG", key, sizeof(key));
    check(strcmp(key, "model/monster.mrg") == 0, "path key: lower case, forward slashes");
    port_path_key("//DVD//a///B/", key, sizeof(key));
    check(strcmp(key, "dvd/a/b") == 0, "path key: repeated and trailing slashes collapse");
    check(port_path_key("/", key, sizeof(key)) == 0 && key[0] == '\0', "path key: the root is empty");

    check(port_glob_match("y??.lsc", "y01.lsc") && !port_glob_match("y??.lsc", "y001.lsc") && !port_glob_match("y??.lsc", "y01.lsx"),
          "glob: ? matches exactly one character");
    check(port_glob_match("map???_map_???.dat", "map012_map_012.dat") && port_glob_match("texture/*.mrg", "texture/picture.mrg") &&
              port_glob_match("sd_intr/*", "sd_intr/sectl.mrg"),
          "glob: the game's file name patterns");
    check(port_glob_match("a*b*c", "aXXbYYc") && !port_glob_match("a*b*c", "aXXbYY") && port_glob_match("*", "") && port_glob_match("a*", "a"),
          "glob: * matches any run, also an empty one");

    check(port_fs_within("C:/m/files", "C:/m/files/a/b") == 1, "within: a path below the root");
    check(port_fs_within("C:/m/files", "C:/m/files2/a") == 0 && port_fs_within("C:/m/files", "C:/m/other/a") == 0,
          "within: a sibling folder with the same prefix is not inside");
    check(port_fs_within("C:/m/files", "C:/m/files") == 0 && port_fs_within("C:/m/files/", "C:/m/files/a") == 1,
          "within: the root itself is not inside; a trailing slash on the root is fine");
#ifdef _WIN32
    check(port_fs_within("C:/M/Files", "c:/m/files/a") == 1, "within: case-insensitive on Windows");
#endif
}

/* ---- part 2: the layout table against the disc ---------------------------------------------------------------------------- */

static int disc_length(const char* path, uint32_t* out)
{
    s32 entry = DVDConvertPathToEntrynum(path);
    DVDFileInfo fi;

    if (entry < 0 || !DVDFastOpen(entry, &fi)) {
        return 0;
    }
    *out = fi.length;
    DVDClose(&fi);
    return 1;
}

static void test_layouts(void)
{
    int n = port_layouts_count();
    int i;
    int sizes_ok = 1, spans_ok = 1, found_ok = 1;
    int archives = 0, records = 0;

    for (i = 0; i < n; i++) {
        const PortArchiveLayout* l = port_layouts_at(i);
        uint32_t len = 0;
        uint32_t expect = port_layout_original_size(l);
        uint32_t sum = 0;
        uint32_t r;

        archives++;
        if (strncmp(l->path, "Model/BATTLE", 12) == 0 && atoi(l->path + 12) >= 20) {
            continue; /* the new arenas' archives (port/docs/new-arenas.md): served only while a mod defines the arena */
        }
        if (!disc_length(l->path, &len)) {
            printf("[selftest] %s is not on the disc\n", l->path);
            found_ok = 0;
            continue;
        }
        if (len != expect) {
            printf("[selftest] %s: the disc's file has %u bytes, the layout says %u\n", l->path, len, expect);
            sizes_ok = 0;
        }
        for (r = 0; r < l->count; r++) {
            uint32_t start, room;

            if (port_layout_span(l, r, &start, &room)) {
                records++;
                sum += room;
                if (start + room > len) {
                    spans_ok = 0;
                }
            }
        }
        if (l->stride != 0 && sum != l->stride * l->count) {
            printf("[selftest] %s: records add up to %u bytes\n", l->path, sum);
            spans_ok = 0;
        }
        if (l->stride == 0 && (l->offsets[0] != 0 || sum != l->offsets[l->count])) {
            printf("[selftest] %s: the offset table does not tile the file (rooms add up to %u, the table ends at %u)\n", l->path, sum,
                   l->offsets[l->count]);
            spans_ok = 0;
        }
    }
    printf("[selftest] mods: %d archive layouts, %d records with room\n", archives, records);
    check(found_ok, "layouts: every archive of the table is on the disc (but the new arenas' Model/BATTLE20-49.MRG)");
    check(sizes_ok, "layouts: the original size each layout implies is the disc file's length (MONSTER, PICTURE, BATTLE, LOCAL, SCENE, SYSTEM, EVENT, ...)");
    check(spans_ok, "layouts: the records tile the file (stride layouts exactly, offset tables from 0 to the end); none lies past the file");
    check(port_layout_find("model\\monster.mrg") != NULL && port_layout_find("Model/MONSTER.MRG/") != NULL && port_layout_find("Model/NOPE.MRG") == NULL,
          "layouts: lookup by path ignores case and slash style");
    {
        const PortArchiveLayout* m = port_layout_find("Model/MONSTER.MRG");
        uint32_t s, r;

        check(m != NULL && port_layout_span(m, 42, &s, &r) && s == (42u << 19) && r == 0x80000, "layouts: MONSTER.MRG record 42 starts at 42 << 19 and has room for 0x80000 bytes");
        check(m != NULL && !port_layout_span(m, 187, &s, &r) && port_layout_span(m, 186, &s, &r), "layouts: MONSTER.MRG accepts the disc's 187 records (new monsters' models are files of their own: port/docs/monster-limit.md 5.2)");
    }
    check(port_file_rule_find("Y05.LSC") != NULL && port_file_rule_find("Y05.LSC")->exact == 0x4130, "rules: mission scripts need exactly 0x4130 bytes");
    check(port_file_rule_find("effect/B_MODULE.MRG") != NULL && port_file_rule_find("effect/B_MODULE.MRG")->refuse, "rules: effect modules (code) are refused");
}

/* ---- part 3: synthetic mods ------------------------------------------------------------------------------------------------- */

/* A layout for the synthetic archives: 16-byte records, 8 on the "disc", up to 10, and a table-driven one. */
static const uint32_t k_tab_offsets[5] = { 0, 16, 16, 48, 100 };

static void add_test_layouts(void)
{
    PortArchiveLayout arc = { "Selftest/Arc.MRG", 16, NULL, 8, 10, PORT_REC_RAW, "synthetic", "port_selftest_mods.c" };
    PortArchiveLayout tab = { "Selftest/Tab.MRG", 0, k_tab_offsets, 4, 4, PORT_REC_RAW, "synthetic", "port_selftest_mods.c" };

    port_layouts_test_add(&arc);
    port_layouts_test_add(&tab);
}

static void write_mods(void)
{
    uint8_t buf[0x100];

    put_text("mods/alpha/mod.ini", "# a test mod\n[mod]\nname = Alpha Mod\nauthor = Tester\nversion = 1.2\ndescription = \"Changes things\"\n");
    put_pattern("mods/alpha/files/selftest/arc.mrg/002.bin", 16, 0xA0);
    put_pattern("mods/alpha/files/selftest/arc.mrg/003.bin", 5, 0xA3);
    put_pattern("mods/alpha/files/selftest/arc.mrg/009.bin", 16, 0xA9);
    put_pattern("mods/alpha/files/selftest/arc.mrg/012.bin", 16, 0xAC);
    put_pattern("mods/alpha/files/selftest/arc.mrg/004.bin", 17, 0xA4);
    put_pattern("mods/alpha/files/selftest/arc.mrg/abc.bin", 4, 0xAB);
    put_pattern("mods/alpha/files/selftest/arc.mrg/sub/001.bin", 4, 0xA1); /* deeper than the archive folder */
    put_pattern("mods/alpha/files/selftest/whole.bin", 40, 0x77);

    put_pattern("mods/beta/files/selftest/arc.mrg/002.bin", 16, 0xB0);
    put_pattern("mods/beta/files/selftest/arc.mrg/005.bin", 16, 0xB5);
    put_pattern("mods/beta/files/selftest/arc.mrg/005.dat", 16, 0xB6); /* a second file for record 5: the later name wins */

    put_pattern("mods/gamma/files/selftest/arc.mrg", 100, 0xC0);

    put_pattern("mods/tabber/files/selftest/tab.mrg/003.bin", 52, 0xD3);
    put_pattern("mods/tabber/files/selftest/tab.mrg/001.bin", 8, 0xD1);

    /* the size rules */
    put_pattern("mods/caps/files/y01.lsc", 0x4131, 1);
    put_pattern("mods/caps/files/Y02.LSC", 0x4130, 1);
    put_pattern("mods/caps/files/map000_map_000.dat", 0xA121, 1);
    {
        /* the exact size; terrain id 0 (a road) in every cell, since ids no battle can use are refused (port_selftest_arena.c) */
        uint8_t* t = (uint8_t*)malloc(0xA120);
        size_t i;

        for (i = 0; i < 0xA120; i++) {
            t[i] = (uint8_t)(1 + i);
        }
        memset(t + 0x8164, 0, 90 * 90);
        put_file("mods/caps/files/map001_map_001.dat", t, 0xA120);
        free(t);
    }
    put_pattern("mods/caps/files/map002w.dat", 1237, 1);
    put_pattern("mods/caps/files/MAP003W.DAT", 1236, 1);
    put_pattern("mods/caps/files/effect/B_MODULE.MRG", 100, 1);
    put_pattern("mods/caps/files/icon/card_y.bin", 0x4001, 1);
    put_pattern("mods/caps/files/icon/card_s.bin", 0x4000, 1);
    put_pattern("mods/caps/files/Model/BATTLE00.MRG/008.dat", 0x40, 1);   /* an empty table slot */
    put_padded("mods/caps/files/Model/BATTLE00.MRG/000.dat", g_hsd, g_hsd_n, 0xC440); /* a model archive filling exactly the room */
    put_pattern("mods/caps/files/Model/BATTLE01.MRG/000.dat", 0x2A4C1, 1); /* one byte too many */
    put_pattern("mods/caps/files/Model/MONSTER.MRG/300.dat", 0x40, 1);    /* past the last record */
    put_pattern("mods/caps/files/Model/MONSTER.MRG/042.dat", 0x80001, 1); /* one byte too many */
    put_file("mods/caps/files/Model/MONSTER.MRG/043.dat", g_hsd, g_hsd_n); /* a model archive */
    memset(buf, 0, sizeof(buf));
    be32(buf, 0x9999);
    put_file("mods/caps/files/Model/MONSTER.MRG/044.dat", buf, 0x100); /* a size word larger than the file, no tables: refused (the inside of the record is checked) */
    put_padded("mods/caps/files/Texture/PICTURE.MRG/187.dat", g_tpl, g_tpl_n, 0x1240);
    put_padded("mods/caps/files/Texture/PICTURE.MRG/188.dat", g_tpl, g_tpl_n, 0x1240);
    put_pattern("mods/caps/files/Texture/PICTURE.MRG/256.dat", 0x1240, 1);

    /* folders that are not mods */
    put_text("mods/_ignored/files/selftest/ignored.bin", "x");
    put_text("mods/.hidden/files/selftest/ignored2.bin", "x");

    /* a link that leaves the files folder */
    put_text("outside/secret.bin", "secret");
    put_text("mods/linker/files/ok.bin", "fine");
    {
        char link[900], target[900];

        snprintf(link, sizeof(link), "%s/mods/linker/files/escape", g_tmp);
        snprintf(target, sizeof(target), "%s/outside", g_tmp);
        if (port_fs_make_dir_link(link, target)) {
            put_text("mods/linker/files/escape/dummy", "x"); /* goes through the link into outside/ */
        }
    }
}

static int find_mod(const PortModScan* scan, const char* name)
{
    int n = port_mods_scan_count(scan);
    int i;

    for (i = 0; i < n; i++) {
        PortModUi m;

        if (port_mods_scan_get(scan, i, &m) && strcmp(m.name, name) == 0) {
            return i;
        }
    }
    return -1;
}

static int has_message(const PortModScan* scan, int pos, int level, const char* needle)
{
    char text[300];
    int lv, i;

    for (i = 0; port_mods_scan_message(scan, pos, i, &lv, text, sizeof(text)); i++) {
        if (lv == level && strstr(text, needle) != NULL) {
            return 1;
        }
    }
    return 0;
}

static void fill_expect(uint8_t* buf, int records, uint8_t fill)
{
    memset(buf, fill, (size_t)records * 16);
}

/* The 10-record buffer the disc would give for "selftest/arc.mrg" (8 records of 0xEE, then nothing). */
static void arc_base(uint8_t* buf)
{
    fill_expect(buf, 10, 0xEE);
}

static int bytes_are(const uint8_t* p, size_t n, uint8_t seed)
{
    size_t i;

    for (i = 0; i < n; i++) {
        if (p[i] != (uint8_t)(seed + i)) {
            return 0;
        }
    }
    return 1;
}

static int zeros(const uint8_t* p, size_t n)
{
    size_t i;

    for (i = 0; i < n; i++) {
        if (p[i] != 0) {
            return 0;
        }
    }
    return 1;
}

static int filled(const uint8_t* p, size_t n, uint8_t v)
{
    size_t i;

    for (i = 0; i < n; i++) {
        if (p[i] != v) {
            return 0;
        }
    }
    return 1;
}

static void test_scan_and_order(void)
{
    char mods_dir[700];
    PortModScan* scan;
    PortModIndex* idx;
    PortModIndexInfo info;
    PortModUi m;
    uint8_t buf[0xA0];
    char text[300];
    int a, b, c, g, t, l;

    snprintf(mods_dir, sizeof(mods_dir), "%s/mods", g_tmp);
    scan = port_mods_scan(mods_dir);
    check(port_mods_scan_count(scan) == 6, "scan: six mod folders (a folder starting with '_' or '.' is skipped)");
    a = find_mod(scan, "alpha");
    b = find_mod(scan, "beta");
    c = find_mod(scan, "caps");
    g = find_mod(scan, "gamma");
    t = find_mod(scan, "tabber");
    l = find_mod(scan, "linker");
    check(a == 0 && b == 1 && c == 2 && g == 3 && l == 4 && t == 5, "scan: mods come in alphabetical order");

    port_mods_scan_get(scan, a, &m);
    check(strcmp(m.title, "Alpha Mod") == 0 && strcmp(m.author, "Tester") == 0 && strcmp(m.version, "1.2") == 0 && strcmp(m.description, "Changes things") == 0,
          "mod.ini: name, author, version and (quoted) description are read");
    check(m.whole_files == 1 && m.records == 3 && m.refused == 4, "alpha: 1 whole file and 3 records accepted; refused: record 12 (past max), record 4 (17 bytes), abc.bin (not an index), sub/001.bin (too deep)");
    check(has_message(scan, a, 2, "012.bin") && has_message(scan, a, 2, "004.bin") && has_message(scan, a, 2, "abc.bin") && has_message(scan, a, 2, "sub/001.bin"), "alpha: the refusals name their files");
    check(has_message(scan, a, 2, "stands for the archive"), "alpha: a file in a folder inside the archive's folder is refused (the path would need a folder where the disc has a file)");
    check(has_message(scan, a, 0, "appends record 9"), "alpha: a record past the disc's last one is noted as an append");
    port_mods_scan_get(scan, b, &m);
    check(strcmp(m.title, "beta") == 0 && m.records == 3 && m.whole_files == 0, "beta: no mod.ini: the title is the folder name; three record files (two of them for record 5)");
    port_mods_scan_get(scan, g, &m);
    check(m.whole_files == 1 && m.records == 0, "gamma: a file named like the archive is a whole-file override");
    port_mods_scan_get(scan, t, &m);
    check(m.records == 1 && m.refused == 1 && has_message(scan, t, 2, "no room"), "tabber: the offset table's empty slot (record 1) is refused, record 3 fits");

    port_mods_scan_get(scan, c, &m);
    check(m.whole_files == 4 && m.records == 3 && m.refused == 12 && m.warnings == 0,
          "caps: 4 whole files and 3 records accepted, 12 refused (sizes, code module, no room, past the last record (PICTURE.MRG 188 too), a record that is not a model archive)");
    check(has_message(scan, c, 2, "y01.lsc") && has_message(scan, c, 2, "map000_map_000.dat") && has_message(scan, c, 2, "map002w.dat"),
          "caps: scripts, terrain and world map files must have the layout's exact size");
    check(has_message(scan, c, 2, "effect/B_MODULE.MRG") && has_message(scan, c, 2, "code"), "caps: the effect module archive is refused as code");
    check(has_message(scan, c, 2, "card_y.bin") && has_message(scan, c, 2, "BATTLE00.MRG/008.dat") && has_message(scan, c, 2, "BATTLE01.MRG/000.dat"),
          "caps: the banner over its buffer, an empty table slot and a record over its room are refused");
    check(has_message(scan, c, 2, "MONSTER.MRG/300.dat") && has_message(scan, c, 2, "MONSTER.MRG/042.dat") && has_message(scan, c, 2, "PICTURE.MRG/256.dat") && has_message(scan, c, 2, "PICTURE.MRG/188.dat"),
          "caps: MONSTER record 300 and PICTURE record 256 are past the last index; MONSTER record 42 with 0x80001 bytes is over its 0x80000");
    check(has_message(scan, c, 2, "MONSTER.MRG/044.dat") && has_message(scan, c, 2, "refused model archive"), "caps: a model record that does not convert is refused, with the reason");

    port_mods_scan_get(scan, l, &m);
    if (m.whole_files == 1 && m.refused == 0) {
        printf("[selftest] SKIP: could not create a directory link here (privilege), the link check below ran on the string rules only\n");
    } else {
        check(m.whole_files == 1 && m.refused >= 1 && has_message(scan, l, 2, "link"), "linker: a link to a folder outside the mod's files folder is refused (and ok.bin still loads)");
    }

    /* load order: the later mod wins */
    idx = port_mods_resolve(scan, "alpha|beta", "gamma", 1);
    port_mods_index_info(idx, &info);
    check(info.mods == 6 && info.active_mods == 5 && info.conflicts == 2, "order alpha|beta (gamma off): two conflicts (record 2 between the mods, record 5 inside beta)");
    check(port_mods_index_conflict(idx, 0, text, sizeof(text)) && strstr(text, "record 2") != NULL && strstr(text, "\"beta\" replaces \"alpha\"") != NULL,
          "order alpha|beta: the conflict names the record and says beta replaces alpha");
    check(port_mods_index_conflict(idx, 1, text, sizeof(text)) && strstr(text, "record 5") != NULL && strstr(text, "more than one file") != NULL,
          "order alpha|beta: two files for one record in one mod are reported");
    port_mods_install(idx);
    check(port_mods_active() == 1, "install: the live set is active");
    check(strcmp(port_mods_live_record_mod("Selftest/Arc.MRG", 2), "beta") == 0 && strcmp(port_mods_live_record_mod("selftest/arc.mrg", 3), "alpha") == 0 &&
              strcmp(port_mods_live_record_mod("selftest/arc.mrg", 5), "beta") == 0 && strcmp(port_mods_live_record_mod("selftest/arc.mrg", 9), "alpha") == 0,
          "order alpha|beta: record 2 comes from beta, 3 and 9 from alpha, 5 from beta");
    check(port_mods_live_record_mod("selftest/arc.mrg", 4) == NULL && port_mods_live_whole_size("selftest/whole.bin") == 40, "order alpha|beta: the refused record 4 is not there; the whole file has 40 bytes");

    /* the bytes a read gets */
    arc_base(buf);
    check(port_mods_patch_read("selftest/arc.mrg", 0, buf, 0xA0) == 4, "patch: a read of the whole archive touches four records (2, 3, 5, 9)");
    check(bytes_are(buf + 32, 16, 0xB0), "patch: record 2 holds beta's bytes (the later mod)");
    check(bytes_are(buf + 48, 5, 0xA3) && zeros(buf + 53, 11), "patch: record 3 holds alpha's 5 bytes and zeros up to the end of the record");
    check(bytes_are(buf + 80, 16, 0xB6) && bytes_are(buf + 144, 16, 0xA9), "patch: record 5 holds 005.dat (the later name of beta's two files), record 9 (appended, past the disc's 8) is in place");
    check(filled(buf, 32, 0xEE) && filled(buf + 64, 16, 0xEE) && filled(buf + 96, 48, 0xEE), "patch: the other records keep the disc's bytes");

    /* straddling reads */
    arc_base(buf);
    check(port_mods_patch_read("selftest/arc.mrg", 40, buf + 40, 30) == 2, "straddle: bytes 40..69 touch records 2 and 3 only");
    check(bytes_are(buf + 40, 8, (uint8_t)(0xB0 + 8)) && bytes_are(buf + 48, 5, 0xA3) && zeros(buf + 53, 11) && filled(buf + 64, 6, 0xEE) && filled(buf, 40, 0xEE),
          "straddle: the tail of record 2, all of record 3 and the untouched start of record 4; nothing outside the read changed");
    arc_base(buf);
    check(port_mods_patch_read("selftest/arc.mrg", 35, buf + 35, 1) == 1 && buf[35] == (uint8_t)(0xB0 + 3) && filled(buf, 35, 0xEE) && filled(buf + 36, 20, 0xEE),
          "straddle: a one byte read inside a record");
    arc_base(buf);
    check(port_mods_patch_read("selftest/arc.mrg", 16, buf + 16, 16) == 0 && filled(buf, 0xA0, 0xEE), "straddle: a read of the record before an override (bytes 16..31) is untouched");
    check(port_mods_patch_read("selftest/arc.mrg", 32, buf + 32, 16) == 1 && bytes_are(buf + 32, 16, 0xB0), "straddle: a read of exactly one record");
    check(port_mods_patch_read("Selftest/Other.MRG", 0, buf, 16) == 0, "patch: another file is untouched");
    check(port_mods_virtual_length("Selftest/Arc.MRG", 128) == 160 && port_mods_virtual_length("selftest/arc.mrg", 200) == 200 && port_mods_virtual_length("nothing", 7) == 7,
          "length: the archive grows to the end of the appended record 9 (160 bytes) and no further; other files keep theirs");

    /* the same with the offset-table archive */
    {
        uint8_t tb[100];

        memset(tb, 0xEE, sizeof(tb));
        check(port_mods_patch_read("selftest/tab.mrg", 0, tb, 100) == 1 && bytes_are(tb + 48, 52, 0xD3) && filled(tb, 48, 0xEE),
              "offset table: record 3 (bytes 48..99) is patched, the refused record 1 is not");
    }

    /* a whole file that is also in a mod makes the Aurora overlay */
    check(dvd_file_exists("selftest/whole.bin") == 1, "overlay: a file the disc does not have is found through the game's own lookup (dvd_file_exists)");
    port_mods_install(NULL);
    check(port_mods_active() == 0 && dvd_file_exists("selftest/whole.bin") == 0, "uninstall: the overlay file is gone again, nothing is active");

    /* flipped order: alpha wins record 2 */
    idx = port_mods_resolve(scan, "beta|alpha", "gamma", 1);
    port_mods_install(idx);
    check(strcmp(port_mods_live_record_mod("selftest/arc.mrg", 2), "alpha") == 0 && strcmp(port_mods_live_record_mod("selftest/arc.mrg", 5), "beta") == 0,
          "order beta|alpha: alpha wins record 2 (it is later), beta keeps record 5");
    arc_base(buf);
    port_mods_patch_read("selftest/arc.mrg", 32, buf + 32, 16);
    check(bytes_are(buf + 32, 16, 0xA0), "order beta|alpha: the bytes are alpha's");
    port_mods_install(NULL);

    /* disabled */
    idx = port_mods_resolve(scan, "alpha|beta", "beta|gamma", 1);
    port_mods_index_info(idx, &info);
    port_mods_install(idx);
    check(info.conflicts == 0 && info.active_mods == 4 && strcmp(port_mods_live_record_mod("selftest/arc.mrg", 2), "alpha") == 0 && port_mods_live_record_mod("selftest/arc.mrg", 5) == NULL,
          "disabled beta: no conflict, alpha has record 2, beta's record 5 is gone");
    port_mods_install(NULL);

    /* a whole file shadows the records of earlier mods, but not of later ones */
    idx = port_mods_resolve(scan, "alpha|gamma", "beta|caps|linker|tabber", 1);
    port_mods_index_info(idx, &info);
    port_mods_install(idx);
    check(info.conflicts == 1 && port_mods_live_record_mod("selftest/arc.mrg", 2) == NULL && port_mods_live_whole_size("selftest/arc.mrg") == 100,
          "order alpha|gamma: gamma's whole file replaces the archive, alpha's records in it are dropped (one conflict)");
    check(port_mods_patch_read("selftest/arc.mrg", 0, buf, 0xA0) == 0 && port_mods_virtual_length("selftest/arc.mrg", 128) == 128, "order alpha|gamma: no record is patched, the length is the disc's");
    port_mods_install(NULL);
    idx = port_mods_resolve(scan, "gamma|alpha", "beta|caps|linker|tabber", 1);
    port_mods_index_info(idx, &info);
    port_mods_install(idx);
    check(info.conflicts == 0 && strcmp(port_mods_live_record_mod("selftest/arc.mrg", 2), "alpha") == 0 && port_mods_live_whole_size("selftest/arc.mrg") == 100,
          "order gamma|alpha: alpha's records go on top of gamma's whole file");
    port_mods_install(NULL);

    /* mods off */
    idx = port_mods_resolve(scan, "alpha|beta", "", 0);
    port_mods_index_info(idx, &info);
    port_mods_install(idx);
    check(info.active_mods == 0 && info.whole_files == 0 && info.records == 0 && port_mods_active() == 0, "mods off (--no-mods): nothing is active, whatever is installed in the folder");
    arc_base(buf);
    check(port_mods_patch_read("selftest/arc.mrg", 0, buf, 0xA0) == 0 && filled(buf, 0xA0, 0xEE), "mods off: reads are untouched");
    port_mods_install(NULL);

    port_mods_scan_free(scan);
}

/* ---- part 4: the game's own loader against the real disc ---------------------------------------------------------------------------- */

typedef struct Load {
    int calls, ok;
    s32 size;
    void* dest;
} Load;

static void load_cb(DvdRequest* r, int ok)
{
    Load* l = (Load*)r->user;

    l->calls++;
    l->ok = ok;
    l->size = r->size;
    l->dest = r->dest;
}

/* One request through the game's loader (the host loader serves it synchronously in the pump). */
static int load(const char* path, s32 id, void* dest, s32 size, s32 offset, Load* l)
{
    DvdRequest* r;

    memset(l, 0, sizeof(*l));
    r = dvd_request_queue(id, 0, path, dest, size, offset, load_cb, l);
    if (r == NULL) {
        return 0;
    }
    port_dvd_pump();
    return l->calls == 1 && l->ok;
}

static int same_bytes(const void* a, const void* b, size_t n)
{
    return memcmp(a, b, n) == 0;
}

/* Bytes [offset, offset + size) of a file of the real disc, through the game's loader (the mods that are installed apply). 1 on success. */
int port_selftest_disc_read(const char* path, uint32_t offset, void* dest, uint32_t size)
{
    Load l;

    return load(path, 0x30000077, dest, (s32)size, (s32)offset, &l) && l.size == (s32)size;
}

static void test_loader(void)
{
    char dir[700];
    PortModScan* scan;
    PortModIndex* idx;
    PortModsStats st0, st1;
    Load l;
    uint8_t *world0 = NULL, *world = NULL, *min0 = NULL, *min = NULL, *rec = NULL;
    s32 eff_len0 = 0;
    uint8_t world_file[1236];
    int i;

    /* the files of the "real1" mod, written now */
    for (i = 0; i < 309; i++) {
        float f = (float)i * 1.5f;
        uint32_t bits;

        memcpy(&bits, &f, 4);
        be32(world_file + i * 4, bits);
    }
    put_file("real/mods/real1/files/MAP000W.DAT", world_file, sizeof(world_file));
    put_file("real/mods/real1/files/Texture/MINIMAP.MRG/002.tpl", g_tpl, g_tpl_n);
    put_pattern("real/mods/real1/files/opening.bnr", 300000, 0x11);
    put_pattern("real/mods/real1/files/sd_intr/SECTL.MRG/250.bin", 0x40, 0x5A);
    put_pattern("real/mods/real1/files/selftest/new.bin", 123, 0x42);
    put_pattern("real/mods/real2/files/opening.bnr", 1000, 0x33);
    snprintf(dir, sizeof(dir), "%s/real/mods", g_tmp);
    scan = port_mods_scan(dir);
    check(port_mods_scan_count(scan) == 2, "loader: two synthetic mods for the real disc");

    /* baselines from the disc */
    world0 = (uint8_t*)malloc(1236);
    min0 = (uint8_t*)malloc(0x36C0);
    {
        Load ld;

        check(load("MAP000W.DAT", 0x40000001, NULL, -1, 0, &ld) && ld.size == 1236, "loader: MAP000W.DAT from the disc (1236 bytes)");
        memcpy(world0, ld.dest, 1236);
        game_free(ld.dest);
        check(load("Texture/MINIMAP.MRG", 0x30000001, min0, 0x36C0, 0x1240, &ld), "loader: records 1..3 of MINIMAP.MRG from the disc");
        check(load("opening.bnr", 0x30000003, NULL, -1, 0, &ld), "loader: opening.bnr from the disc");
        eff_len0 = ld.size;
        game_free(ld.dest);
        check(eff_len0 == 6496, "loader: opening.bnr has 6496 bytes on the disc");
    }

    /* mods installed: real1, then real2 (the later one; it shrinks opening.bnr) */
    idx = port_mods_resolve(scan, "real1|real2", "", 1);
    port_mods_stats(&st0);
    port_mods_install(idx);
    check(port_mods_active() == 1, "loader: mods installed");

    /* a whole file keeps the layout conversion: the world map file is swapped to host order after the read */
    {
        Load ld;
        float* f;

        check(load("MAP000W.DAT", 0x40000001, NULL, -1, 0, &ld) && ld.size == 1236, "whole file: MAP000W.DAT is read through the overlay (same size)");
        f = (float*)ld.dest;
        {
            int ok = 1;

            for (i = 0; i < 309; i++) {
                if (f[i] != (float)i * 1.5f) {
                    ok = 0;
                }
            }
            check(ok, "whole file: the mod's big-endian floats arrive in host order (the same conversion the disc's bytes get)");
        }
        check(!same_bytes(ld.dest, world0, 1236), "whole file: the bytes differ from the disc's file");
        game_free(ld.dest);
    }

    /* a size change: opening.bnr is 1000 bytes (real1 gives 300000, real2 is later and wins) */
    {
        Load ld;

        check(port_mods_live_whole_size("opening.bnr") == 1000, "whole file: the later mod's opening.bnr wins (1000 bytes)");
        check(load("opening.bnr", 0x30000003, NULL, -1, 0, &ld) && ld.size == 1000 && bytes_are((uint8_t*)ld.dest, 1000, 0x33),
              "whole file: a smaller replacement - the game sees 1000 bytes and reads the mod's content");
        game_free(ld.dest);
        {
            uint8_t part[64];

            memset(part, 0xEE, sizeof(part));
            check(load("opening.bnr", 0x30000004, part, 64, 960, &ld) && ld.size == 64 && bytes_are(part, 40, (uint8_t)(0x33 + 960)) && zeros(part + 40, 24),
                  "whole file: a read that runs past the new end is cut at the new length and zero filled");
        }
    }
    port_mods_install(NULL);
    idx = port_mods_resolve(scan, "real1|real2", "real2", 1);
    port_mods_install(idx);
    {
        Load ld;
        uint8_t* big;
        uint8_t part[200];

        check(load("opening.bnr", 0x30000003, NULL, -1, 0, &ld) && ld.size == 300000, "whole file: a larger replacement - the game sees 300000 bytes (the disc's file has 6496)");
        big = (uint8_t*)ld.dest;
        check(bytes_are(big, 256, 0x11) && big[299999] == (uint8_t)(0x11 + 299999), "whole file: the first and the last byte of the larger file are the mod's");
        game_free(ld.dest);
        memset(part, 0xEE, sizeof(part));
        check(load("opening.bnr", 0x30000004, part, 200, 250000, &ld) && ld.size == 200 && bytes_are(part, 200, (uint8_t)(0x11 + 250000)),
              "whole file: a read at offset 250000, past the end of the disc's file, is served from the mod");
    }

    /* a record of MINIMAP.MRG: record 2 is the mod's 100 bytes and zeros; the records around it are the disc's */
    {
        Load ld;

        min = (uint8_t*)malloc(0x36C0);
        rec = (uint8_t*)malloc(0x1240);
        check(load("Texture/MINIMAP.MRG", 0x30000002, rec, 0x1240, 2 * 0x1240, &ld), "record: record 2 of MINIMAP.MRG is read through the loader");
        check(memcmp(rec, g_tpl, g_tpl_n) == 0 && zeros(rec + g_tpl_n, 0x1240 - g_tpl_n), "record: the mod's bytes, then zeros up to the end of the 0x1240-byte record");
        check(load("Texture/MINIMAP.MRG", 0x30000001, min, 0x36C0, 0x1240, &ld), "record: records 1 to 3 in one read");
        check(same_bytes(min, min0, 0x1240) && memcmp(min + 0x1240, g_tpl, g_tpl_n) == 0 && zeros(min + 0x1240 + g_tpl_n, 0x1240 - g_tpl_n) &&
                  same_bytes(min + 0x2480, min0 + 0x2480, 0x1240),
              "record: a read over three records - the disc's record 1, the mod's record 2, the disc's record 3");
        {
            uint8_t* part = (uint8_t*)malloc(0x2480);

            check(load("Texture/MINIMAP.MRG", 0x30000005, part, 0x2480, 0x1240 + 0x1200, &ld), "record: a read that starts in the tail of record 1 and ends inside record 3");
            check(same_bytes(part, min0 + 0x1200, 0x40) && memcmp(part + 0x40, g_tpl, g_tpl_n) == 0 && zeros(part + 0x40 + g_tpl_n, 0x1240 - g_tpl_n) &&
                      same_bytes(part + 0x40 + 0x1240, min0 + 0x2480, 0x2480 - 0x40 - 0x1240),
                  "record: the straddling read has the disc's bytes before and after record 2 and the mod's inside it");
            free(part);
        }
    }

    /* a record appended past the end of SECTL.MRG (248 slots on the disc): slot 250 */
    {
        Load ld;
        uint8_t slot[0x100];
        uint8_t* all;

        check(port_mods_virtual_length("sd_intr/SECTL.MRG", 0xF800) == 0xFB00, "append: SECTL.MRG grows from 0xF800 to 0xFB00 bytes (slot 250 ends there)");
        check(load("sd_intr/SECTL.MRG", 0x20000001, NULL, -1, 0, &ld), "append: SECTL.MRG is read whole through the loader");
        all = (uint8_t*)ld.dest;
        check(ld.size == 0xFB00, "append: the game sees a file of 0xFB00 bytes");
        check(zeros(all + 0xF800, 0x200) && bytes_are(all + 0xFA00, 0x40, 0x5A) && zeros(all + 0xFA40, 0xC0),
              "append: the missing slots 248 and 249 are zeros, slot 250 holds the mod's bytes and zeros");
        game_free(all);
        memset(slot, 0xEE, sizeof(slot));
        check(load("sd_intr/SECTL.MRG", 0x20000002, slot, 0x100, 250 * 0x100, &ld) && bytes_are(slot, 0x40, 0x5A) && zeros(slot + 0x40, 0xC0),
              "append: a read of exactly slot 250 (entirely past the disc's end) works");
    }

    /* a file the disc does not have */
    {
        Load ld;

        check(dvd_file_exists("selftest/new.bin") == 1, "new file: selftest/new.bin exists while the mod is installed");
        check(load("selftest/new.bin", 0x40000009, NULL, -1, 0, &ld) && ld.size == 123 && bytes_are((uint8_t*)ld.dest, 123, 0x42), "new file: it reads back with the mod's 123 bytes");
        game_free(ld.dest);
    }

    port_mods_stats(&st1);
    check(st1.whole_opens > st0.whole_opens && st1.record_patches > st0.record_patches && st1.extended_opens > st0.extended_opens,
          "stats: whole-file opens, record patches and extended opens were counted");

    /* everything back to the disc */
    port_mods_install(NULL);
    {
        Load ld;

        check(port_mods_active() == 0 && dvd_file_exists("selftest/new.bin") == 0, "uninstall: the new file is gone");
        world = (uint8_t*)malloc(1236);
        check(load("MAP000W.DAT", 0x40000001, NULL, -1, 0, &ld) && ld.size == 1236, "uninstall: MAP000W.DAT loads again");
        memcpy(world, ld.dest, 1236);
        game_free(ld.dest);
        check(same_bytes(world, world0, 1236), "uninstall: MAP000W.DAT is the disc's again, byte for byte");
        check(load("Texture/MINIMAP.MRG", 0x30000001, min, 0x36C0, 0x1240, &ld) && same_bytes(min, min0, 0x36C0), "uninstall: MINIMAP.MRG records 1..3 are the disc's again");
        check(load("opening.bnr", 0x30000003, NULL, -1, 0, &ld) && ld.size == 6496, "uninstall: opening.bnr has the disc's length again");
        game_free(ld.dest);
        check(load("sd_intr/SECTL.MRG", 0x20000001, NULL, -1, 0, &ld) && ld.size == 0xF800, "uninstall: SECTL.MRG has the disc's length again");
        game_free(ld.dest);
    }

    /* mods off: the same mods, enabled = 0 */
    idx = port_mods_resolve(scan, "", "", 0);
    port_mods_install(idx);
    {
        Load ld;

        check(port_mods_active() == 0, "mods off: nothing is active");
        check(load("MAP000W.DAT", 0x40000001, NULL, -1, 0, &ld) && same_bytes(ld.dest, world0, 1236), "mods off: MAP000W.DAT is the disc's");
        game_free(ld.dest);
    }
    port_mods_install(NULL);

    free(world0);
    free(world);
    free(min0);
    free(min);
    free(rec);
    port_mods_scan_free(scan);
}

/* ---- part 5: the menu's back end ---------------------------------------------------------------------------------------------- */

static void test_ui(void)
{
    char dir[700];
    char err[160];
    PortModUi m;
    PortModIndexInfo info;
    int i;

    snprintf(dir, sizeof(dir), "%s/mods", g_tmp);
    port_settings_set_text("mods.dir", dir, PORT_SETTING_FROM_CLI, err, (int)sizeof(err));
    port_mods_ui_rescan();
    check(port_mods_ui_count() == 6 && port_mods_ui_get(0, &m) && strcmp(m.name, "alpha") == 0 && m.enabled == 1, "menu: the six mods are listed in alphabetical order, enabled");
    check(port_mods_ui_pending() == 1, "menu: nothing installed yet - there is something to apply");
    port_mods_ui_apply(NULL, 0);
    check(port_mods_ui_pending() == 0 && port_mods_ui_installed(&info) && info.active_mods == 6, "menu: after Apply nothing is pending and the installed set has six mods");
    check(port_mods_active() == 1, "menu: Apply installed the mods");

    port_mods_ui_set_enabled(1, 0);
    check(strcmp(port_settings_get_string("mods.disabled"), "beta") == 0 && port_mods_ui_get(1, &m) && m.enabled == 0, "menu: disabling beta writes mods.disabled");
    check(port_mods_ui_pending() == 1, "menu: the change is pending until it is applied");
    port_mods_ui_move(0, 1);
    check(strcmp(port_settings_get_string("mods.order"), "beta|alpha|caps|gamma|linker|tabber") == 0 && port_mods_ui_get(0, &m) && strcmp(m.name, "beta") == 0,
          "menu: moving alpha down swaps it with beta and writes mods.order");
    port_mods_ui_move(0, -1); /* first row: nothing to do */
    check(strcmp(port_settings_get_string("mods.order"), "beta|alpha|caps|gamma|linker|tabber") == 0, "menu: moving the first mod up does nothing");
    port_mods_ui_set_enabled(0, 1);
    check(port_mods_ui_get(0, &m) && strcmp(m.name, "beta") == 0 && m.enabled == 1 && port_settings_get_string("mods.disabled")[0] == '\0',
          "menu: enabling beta again (it is at position 0 now) empties mods.disabled");
    port_mods_ui_set_enabled(4, 0);
    port_mods_ui_apply(NULL, 0);
    check(port_mods_ui_pending() == 0 && port_mods_ui_installed(&info) && info.active_mods == 5 && port_mods_live_whole_size("selftest/whole.bin") == 40,
          "menu: Apply installs the saved state (five mods active, alpha's new file is there)");
    port_mods_ui_reset_order();
    check(port_settings_get_string("mods.order")[0] == '\0' && port_mods_ui_get(0, &m) && strcmp(m.name, "alpha") == 0, "menu: reset load order goes back to alphabetical");
    for (i = 0; i < 4; i++) {
        char text[300];

        if (!port_mods_ui_conflict(i, text, sizeof(text))) {
            break;
        }
    }
    check(i >= 1, "menu: the conflicts of the settings are listed");

    /* leave the settings as they were */
    port_settings_reset("mods.order");
    port_settings_reset("mods.disabled");
    port_settings_set_text("mods.dir", "", PORT_SETTING_FROM_CLI, err, (int)sizeof(err));
    port_mods_install(NULL);
}

/* ---- part 6: replacement movies --------------------------------------------------------------------------------------- */

/* A synthetic THP 1.0 file: a 16 x 16 video component, optionally audio, `frames` frames of `frame_size` bytes whose audio
 * says `samples` samples. Returns its size. */
static size_t make_movie(uint8_t* f, uint32_t max_buf, uint32_t max_audio, int audio, uint32_t frames, uint32_t frame_size,
                         uint32_t samples)
{
    uint32_t ncomp = audio ? 2 : 1;
    uint32_t hdr_len = 8 + 4 * ncomp;
    uint32_t i;
    uint8_t* p;

    memset(f, 0, 0x60 + (size_t)frames * frame_size);
    memcpy(f, "THP\0", 4);
    be32(f + 0x04, 0x10000);
    be32(f + 0x08, max_buf);
    be32(f + 0x0C, max_audio);
    be32(f + 0x14, frames);
    be32(f + 0x18, frame_size);
    be32(f + 0x20, 0x30); /* component table */
    be32(f + 0x28, 0x60); /* first frame */
    be32(f + 0x30, ncomp);
    memset(f + 0x34, 0xFF, 16);
    f[0x34] = 0;
    be32(f + 0x44, 16);
    be32(f + 0x48, 16);
    if (audio) {
        f[0x35] = 1;
        be32(f + 0x4C, 2);
        be32(f + 0x50, 32000);
        be32(f + 0x54, samples);
    }
    for (i = 0; i < frames; i++) {
        p = f + 0x60 + (size_t)i * frame_size;
        be32(p, frame_size);     /* the next frame's size */
        be32(p + 8, 8);          /* video data */
        if (audio) {
            be32(p + 12, 80);    /* audio data: its header */
            be32(p + hdr_len + 8 + 4, samples);
        }
    }
    return 0x60 + (size_t)frames * frame_size;
}

static void test_movies(void)
{
    static uint8_t f[0x60 + 8 * 0x100];
    char path[900];
    char why[256];
    size_t n;

    snprintf(path, sizeof(path), "%s/movie.thp", g_tmp);

    n = make_movie(f, 0x100, 0x100, 1, 4, 0x100, 0x80);
    put_file("movie.thp", f, n);
    check(port_mods_check_movie(path, n, why, sizeof(why)) == 1, "movie: a well-formed movie with audio is accepted");

    n = make_movie(f, 0x100, 0x100, 0, 4, 0x100, 0);
    put_file("movie.thp", f, n);
    check(port_mods_check_movie(path, n, why, sizeof(why)) == 1, "movie: a well-formed movie without audio is accepted");

    n = make_movie(f, 0x100000, 0x100, 1, 4, 0x100, 0x80);
    put_file("movie.thp", f, n);
    check(port_mods_check_movie(path, n, why, sizeof(why)) == 0 && strstr(why, "arena") != NULL,
          "movie: 20 frame buffers of 1 MB do not fit the arena: refused");

    n = make_movie(f, 0x80, 0x100, 1, 4, 0x100, 0x80);
    put_file("movie.thp", f, n);
    check(port_mods_check_movie(path, n, why, sizeof(why)) == 0 && strstr(why, "frame 0") != NULL,
          "movie: a frame larger than the header's largest frame is refused");

    n = make_movie(f, 0x100, 0x100, 1, 4, 0x100, 0x80);
    put_file("movie.thp", f, n - 0x80);
    check(port_mods_check_movie(path, n - 0x80, why, sizeof(why)) == 0 && strstr(why, "frame 3") != NULL,
          "movie: a frame past the end of the file is refused");

    n = make_movie(f, 0x100, 0x100, 1, 4, 0x100, 0x80);
    be32(f + 0x60 + 0x100 + 0x100, 0x200); /* frame 2 names a frame 3 larger than the largest */
    put_file("movie.thp", f, n);
    check(port_mods_check_movie(path, n, why, sizeof(why)) == 0 && strstr(why, "frame 3") != NULL,
          "movie: a frame size named by the previous frame is checked too");

    n = make_movie(f, 0x100, 0x100, 1, 4, 0x100, 0x200);
    put_file("movie.thp", f, n);
    check(port_mods_check_movie(path, n, why, sizeof(why)) == 0 && strstr(why, "samples") != NULL,
          "movie: audio with more samples than the header's buffers is refused");

    n = make_movie(f, 0x100, 0x100, 1, 4, 0x100, 0x80);
    be32(f + 0x30, 17);
    put_file("movie.thp", f, n);
    check(port_mods_check_movie(path, n, why, sizeof(why)) == 0, "movie: more than 16 components is refused");

    n = make_movie(f, 0x100, 0x100, 1, 4, 0x100, 0x80);
    f[0] = 'X';
    put_file("movie.thp", f, n);
    check(port_mods_check_movie(path, n, why, sizeof(why)) == 0, "movie: a file without the THP magic is refused");

    /* the scan refuses a bad movie and keeps a good one */
    {
        PortModScan* scan;
        int pos;

        n = make_movie(f, 0x100000, 0x100, 1, 4, 0x100, 0x80);
        put_file("movmods/badmovie/files/Movie/fka_opmv.thp", f, n);
        n = make_movie(f, 0x100, 0x100, 1, 4, 0x100, 0x80);
        put_file("movmods/goodmovie/files/Movie/fka_opmv.thp", f, n);
        snprintf(path, sizeof(path), "%s/movmods", g_tmp);
        scan = port_mods_scan(path);
        pos = find_mod(scan, "badmovie");
        check(pos >= 0 && has_message(scan, pos, 2, "refused movie"), "movie: the scan refuses a movie whose buffers do not fit");
        pos = find_mod(scan, "goodmovie");
        check(pos >= 0 && !has_message(scan, pos, 2, "refused movie"), "movie: the scan keeps a well-formed movie");
        port_mods_scan_free(scan);
    }
}

int port_selftest_mods(void)
{
    char tmp[300];

    failures = 0;
    g_tpl_n = port_selftest_synth_tpl(g_tpl, sizeof(g_tpl));
    g_hsd_n = port_selftest_synth_hsd(g_hsd, sizeof(g_hsd));
    if (!port_fs_temp_dir(tmp, sizeof(tmp))) {
        check(0, "mods: no temp folder");
        return failures;
    }
    snprintf(g_tmp, sizeof(g_tmp), "%syugioh_fk_modtest_%u", tmp, (unsigned)(time(NULL) ^ (unsigned)clock()));
    port_fs_remove_tree(g_tmp);
    SDL_CreateDirectory(g_tmp);

    test_pure();
    test_layouts();
    add_test_layouts();
    write_mods();
    test_scan_and_order();
    test_loader();
    test_ui();
    test_movies();
    port_layouts_test_clear();

    port_fs_remove_tree(g_tmp);
    printf("[selftest] mods: %d failure(s)\n", failures);
    return failures;
}
