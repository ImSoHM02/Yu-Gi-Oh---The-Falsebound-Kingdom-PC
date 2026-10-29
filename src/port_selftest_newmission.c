/*
 * Self test of new missions (port_missions.c, port/docs/new-missions.md): the retail answers without mods (the story's ending at
 * mission 22 / 21 / 10, the retail script names and titles, the counts), `[mission.<story>.<n>]` entries with `script` and `title`
 * (accepted after the retail missions, refused on a retail one, past the room, with a wrong-size file, after a gap), the counts and
 * ending a set of mods gives, the scripts served at their own disc paths, the blank defaults of a new mission, the mod's own message
 * ids, the mission select's names and request check, and the save clamp. The mission scripts are tiny synthetic skeletons written by
 * this test (no game data). Everything is put back to the originals.
 * Called from port_selftest.c (--selftest).
 */
#include "port_loop.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_iostream.h>
#include <dolphin/dvd.h>
#include <game/marshal.h>
#include <game/save.h>

#include "file_convert.h"
#include "port_data_tables.h"
#include "port_mission_select.h"
#include "port_missions.h"
#include "port_mods.h"
#include "port_mods_fs.h"
#include "port_text.h"

extern const MissionDef* mission_defs[3]; /* port_data_tables.c */
extern u8 mission_counts[3];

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

static int has_conflict(const PortModIndex* idx, const char* needle)
{
    char line[400];
    int i;

    for (i = 0; port_mods_index_conflict(idx, i, line, sizeof(line)); i++) {
        if (strstr(line, needle) != NULL) {
            return 1;
        }
    }
    return 0;
}

static int text_is(int msg, const char* want)
{
    char text[400];
    int plain = 0;

    return port_text_decode(msg, text, sizeof(text), &plain) >= 0 && strcmp(text, want) == 0;
}

/* A minimal mission script in the disc's byte order: the five sections the interpreters expect and nothing else (marker 0, skip,
 * marker 1, skip, marker 2, skip = the hub's resume point, marker 3, goto the main loop, marker 4 = the map's entry, skip). `tag`
 * goes into header byte 1 so the test can tell two files apart; the victory message is `win`. */
static void make_script(u8* out, int tag, u16 win)
{
    static const int kind[10] = { 0x4C, 0xFF, 0x4C, 0xFF, 0x4C, 0xFF, 0x4C, 0, 0x4C, 0xFF };
    static const int mode[10] = { 0, 0, 1, 0, 2, 0, 3, 0, 4, 0 };
    int i;

    memset(out, 0, PORT_LSC_SIZE);
    out[0] = 1;
    out[1] = (u8)tag;
    out[2] = 1;
    out[3] = 9;
    out[5] = 2;
    out[6] = 21;
    out[0x11] = 0;   /* node 0: the player's headquarters */
    out[0x13] = 1;
    out[0x22] = 1;   /* node 1: the enemy's */
    out[0x24] = 1;
    for (i = 2; i < 8; i++) {
        memset(out + 0x11 + i * 0x11, 0xFF, 3);
    }
    out[0x9C] = (u8)(win >> 8);
    out[0x9D] = (u8)win;
    memset(out + 0x9E, 0xFF, 10);
    out[0x128] = 0x01;
    out[0x129] = 0x80; /* the hub resumes at command 5 (0x130 + 5 * 16) */
    out[0x12A] = 0x01;
    out[0x12B] = 0xB0; /* the map's entry: command 8 */
    for (i = 0; i < 10; i++) {
        u8* c = out + 0x130 + i * 16;

        c[0] = (u8)kind[i];
        if (kind[i] == 0x4C) {
            c[1] = 0x6B;
            c[3] = (u8)mode[i];
        } else if (kind[i] == 0xFF) {
            memset(c, 0xFF, 5);
        } else {
            c[1] = 27;    /* goto */
            c[2] = 0x01;
            c[3] = 0xB0;
        }
    }
}

/* ---- without mods: the retail answers ------------------------------------------------------------------------------- */

static void test_retail(const char* when)
{
    char name[40], what[160];
    int ok = 1, s;

    for (s = 0; s < 3; s++) {
        ok = ok && mission_counts[s] == port_missions_retail_count(s) && port_missions_new_count(s) == 0;
    }
    snprintf(what, sizeof(what), "missions %s: counts 22, 21, 10, no new missions", when);
    check(ok && mission_counts[0] == 22 && mission_counts[1] == 21 && mission_counts[2] == 10, what);
    snprintf(what, sizeof(what), "missions %s: the story's ending is mission 22 / 21 / 10, as hub.c's constants say", when);
    check(port_mission_is_ending(0, 22) && port_mission_is_ending(1, 21) && port_mission_is_ending(2, 10) && !port_mission_is_ending(0, 21) &&
              !port_mission_is_ending(0, 23) && !port_mission_is_ending(1, 22) && !port_mission_is_ending(2, 9),
          what);
    ok = 1;
    for (s = 0; s < 3; s++) {
        int m;

        for (m = 0; m <= mission_counts[s] + 1; m++) {
            char want[16];

            snprintf(want, sizeof(want), "%c%02d.lsc", "ysj"[s], m + 1);
            snprintf(name, sizeof(name), "%s", want);
            port_mission_script_name(s, m, name, sizeof(name));
            ok = ok && strcmp(name, want) == 0 && port_mission_title_msg(s, m, 0x658 + m) == 0x658 + m;
        }
    }
    snprintf(what, sizeof(what), "missions %s: every script name and title is the game's own", when);
    check(ok, what);
}

/* ---- the entries and a set of mods ------------------------------------------------------------------------------------ */

static void test_entries(void)
{
    PortDataEditList l = { 0 };
    PortTomlValue v;
    char err[400];

    memset(&v, 0, sizeof(v));
    v.kind = PTOML_STR;
    v.s = (char*)"missions/a.lsc";
    check(port_data_resolve("mission.0.22", "script", &v, &l, err, sizeof(err)) && l.n == 1 && l.v[0].kind == PORT_EDIT_MISSION &&
              l.v[0].ivalue == 22 && strcmp(l.v[0].key, "mission.0.22.script") == 0,
          "entries: [mission.0.22] script is a new mission's script (Yugi's 23rd mission)");
    port_data_edits_free(&l);
    check(port_data_resolve("mission.yugi.37", "script", &v, &l, err, sizeof(err)) && l.n == 1 && l.v[0].ivalue == 37,
          "entries: [mission.yugi.37] (a story by name, the last of the room for 16 new missions)");
    port_data_edits_free(&l);
    check(!port_data_resolve("mission.0.38", "script", &v, &l, err, sizeof(err)) && strstr(err, "room for 16") != NULL,
          "entries: [mission.0.38] is past the room for new missions: refused");
    check(!port_data_resolve("mission.1.20", "script", &v, &l, err, sizeof(err)) && strstr(err, "only a new mission") != NULL,
          "entries: a retail mission (Seto's 21st) has no `script` (its script is replaced as a whole file): refused");
    v.s = (char*)"The Test";
    check(port_data_resolve("mission.joey.10", "title", &v, &l, err, sizeof(err)) && l.n == 1 && l.v[0].kind == PORT_EDIT_TEXT &&
              l.v[0].ivalue == port_mission_title_msg_id(2, 10) && port_mission_title_msg_id(2, 10) >= port_text_message_count(),
          "entries: a new mission's title is a message after the retail bank");
    port_data_edits_free(&l);
    v.kind = PTOML_INT;
    v.i = 5;
    check(port_data_resolve("mission.seto.21", "stage", &v, &l, err, sizeof(err)) && l.n == 1 && l.v[0].kind == PORT_EDIT_FIELD,
          "entries: a new mission takes the members of a retail one (stage)");
    port_data_edits_free(&l);
    v.kind = PTOML_STR;
    v.s = (char*)"A mod's own line";
    check(port_data_resolve("text", "0x4000", &v, &l, err, sizeof(err)) && l.n == 1 && l.v[0].ivalue == 0x4000,
          "entries: [text] takes the mods' own message ids (0x4000)");
    port_data_edits_free(&l);
    check(!port_data_resolve("text", "0x8000", &v, &l, err, sizeof(err)) && !port_data_resolve("text", "5000", &v, &l, err, sizeof(err)),
          "entries: [text] refuses ids that are neither the bank's nor the mods' (0x8000, 5000)");
    port_data_edits_free(&l);
}

static int dvd_length(const char* path)
{
    DVDFileInfo fi;
    int n;

    if (!DVDOpen(path, &fi)) {
        return -1;
    }
    n = (int)fi.length;
    DVDClose(&fi);
    return n;
}

static int dvd_tag(const char* path)
{
    DVDFileInfo fi;
    static u8 buf[PORT_LSC_SIZE + 64];
    int tag = -1;

    if (!DVDOpen(path, &fi)) {
        return -1;
    }
    if (DVDReadPrio(&fi, buf, 32, 0, 2) == 32) {
        tag = buf[1];
    }
    DVDClose(&fi);
    return tag;
}

static void test_mods(void)
{
    static u8 a[PORT_LSC_SIZE], b[PORT_LSC_SIZE], c[PORT_LSC_SIZE];
    PortModScan* scan;
    PortModIndex* idx;
    char path[700], name[40], err[200];
    MissionDef blank;
    int ok;

    make_script(a, 23, 0x4000);
    make_script(b, 24, 0x4001);
    make_script(c, 99, 0x4002);
    put_raw("nm/one/missions/first.lsc", a, sizeof(a));
    put_raw("nm/one/missions/second.lsc", b, sizeof(b));
    put_raw("nm/one/missions/gap.lsc", c, sizeof(c));
    put_raw("nm/one/missions/short.lsc", c, 100);
    put_text("nm/one/data/missions.toml",
             "[mission.yugi.22]\nscript = \"missions/first.lsc\"\ntitle = \"First New\"\nstage = 3\ndeploy_max = 4\n"
             "enemy.0.marshal = 20\nenemy.0.monster.0.id = 27\nenemy.0.monster.0.level = 50\n"
             "[mission.0.23]\nscript = \"missions/second.lsc\"\n"
             "[mission.0.25]\nscript = \"missions/gap.lsc\"\n"
             "[mission.seto.21]\nscript = \"missions/short.lsc\"\n"
             "[mission.joey.10]\nscript = \"missions/none.lsc\"\n"
             "[text]\n0x4000 = \"Win the test\"\n");
    snprintf(path, sizeof(path), "%s/nm", g_tmp);
    scan = port_mods_scan(path);
    idx = port_mods_resolve(scan, "one", "", 1);
    port_mods_install(idx);

    check(mission_counts[0] == 24 && port_missions_new_count(0) == 2 && mission_counts[1] == 21 && mission_counts[2] == 10,
          "mods: two new missions for Yugi (22 and 23; the one after the gap at 25 is not added); Seto's wrong-size file and Joey's missing "
          "file are refused, so their stories keep 21 and 10");
    check(has_conflict(idx, "mission.0.25.script") && has_conflict(idx, "not added"), "mods: the script after the gap is reported");
    check(port_mission_is_ending(0, 24) && !port_mission_is_ending(0, 22) && !port_mission_is_ending(0, 23) && port_mission_is_ending(1, 21),
          "mods: Yugi's ending moves to mission 24 (after the new ones); Seto's stays at 21");
    snprintf(name, sizeof(name), "y23.lsc");
    port_mission_script_name(0, 22, name, sizeof(name));
    ok = strcmp(name, "newmission/y23.lsc") == 0;
    snprintf(name, sizeof(name), "y24.lsc");
    port_mission_script_name(0, 23, name, sizeof(name));
    ok = ok && strcmp(name, "newmission/y24.lsc") == 0;
    snprintf(name, sizeof(name), "y25.lsc");
    port_mission_script_name(0, 24, name, sizeof(name));
    ok = ok && strcmp(name, "y23.lsc") == 0;
    snprintf(name, sizeof(name), "y22.lsc");
    port_mission_script_name(0, 21, name, sizeof(name));
    check(ok && strcmp(name, "y22.lsc") == 0,
          "mods: missions 22 and 23 load newmission/y23.lsc and y24.lsc, the ending (24) the retail ending y23.lsc, mission 21 its own y22.lsc");
    check(dvd_length("newmission/y23.lsc") == (int)PORT_LSC_SIZE && dvd_tag("newmission/y23.lsc") == 23 && dvd_tag("newmission/y24.lsc") == 24 &&
              dvd_length("newmission/y26.lsc") < 0 && dvd_length("y23.lsc") == (int)PORT_LSC_SIZE,
          "mods: the game's loader finds the two scripts at their paths (the gap's is not served), and the retail ending is still on the disc");
    check(mission_defs[0][22].stage == 3 && mission_defs[0][22].deploy_max == 4 && mission_defs[0][22].enemy[0].marshal == 20 &&
              mission_defs[0][22].enemy[0].monster[0].id == 27 && mission_defs[0][22].enemy[0].monster[0].exp == 50 &&
              mission_defs[0][22].enemy[1].marshal == 0xFF && mission_defs[0][22].enemy[0].monster[1].id == 0xFF,
          "mods: the new mission's table entry has the mod's members and empty units elsewhere");
    blank = mission_defs[0][23];
    check(blank.stage == 0 && blank.deploy_max == 8 && blank.allowed == 0xFFFF && blank.required == 1 && blank.enemy[0].marshal == 0xFF &&
              blank.enemy[7].monster[2].skill[2] == 0xFF,
          "mods: a new mission the mod gives no members starts blank (stage 0, eight units, all allowed, the hero required, no enemy army)");
    check(port_mission_title_msg(0, 22, 0x658 + 22) == port_mission_title_msg_id(0, 22) && text_is(port_mission_title_msg_id(0, 22), "First New") &&
              port_mission_title_msg(0, 24, 0x658 + 24) == 0x658 + 24 && port_mission_title_msg(0, 21, 0x658 + 21) == 0x658 + 21,
          "mods: the hub shows the new mission's own title; the ending and the retail missions keep theirs");
    check(text_is(0x4000, "Win the test") && text_is(0x4001, " ") && text_is(0xFFFF, " "),
          "mods: message 0x4000 has the mod's line; an id no text has reads as the space (every 16-bit id is in the index)");
    port_ms_mission_name(0, 22, name, sizeof(name));
    check(strncmp(name, "y23 (mod): Win the test", 23) == 0, "mods: the Cheats tab's mission select lists the new mission with its victory text");
    port_ms_cancel();
    check(port_ms_request_text("y24", err, sizeof(err)) == 1 && port_ms_pending() && (port_ms_cancel(), !port_ms_request_text("y25", err, sizeof(err))),
          "mods: --start-mission y24 (the second new mission) is accepted, y25 (the ending) is not");
    port_ms_cancel();

    port_mods_install(NULL);
    check(mission_counts[0] == 22 && dvd_length("newmission/y23.lsc") < 0 && port_mission_is_ending(0, 22),
          "uninstall: Yugi has 22 missions again, the new scripts are gone, the ending is mission 22");
    check(!port_ms_request_text("y23", err, sizeof(err)), "uninstall: --start-mission y23 (the ending) is refused again");
    port_ms_cancel();
    port_mods_scan_free(scan);
}

/* ---- saves ---------------------------------------------------------------------------------------------------------------- */

static void test_saves(void)
{
    static u8 data[sizeof(GameData)];
    GameData* g = (GameData*)data;
    PortModScan* scan;
    PortModIndex* idx;
    static u8 a[PORT_LSC_SIZE];
    char path[700];

    memset(data, 0, sizeof(data));
    g->story = 0;
    g->mission = 22;
    check(port_missions_clamp_save(data) == 1 && g->mission == 21,
          "saves: without the mod, a save in Yugi's new mission 23 (index 22, his story not cleared) continues at his last mission");
    g->mission = 23;
    g->story_clear = 1;
    check(port_missions_clamp_save(data) == 1 && g->mission == 22,
          "saves: a cleared story past its retail ending (a mod's ending was reached) is the finished story (mission 22)");
    g->mission = 22;
    check(port_missions_clamp_save(data) == 0 && g->mission == 22, "saves: a retail clear-data save (mission 22, Yugi's bit set) is kept");
    g->story_clear = 0;
    g->story = 2;
    g->mission = 9;
    check(port_missions_clamp_save(data) == 0 && g->mission == 9, "saves: a save in a retail mission is kept");

    make_script(a, 23, 0x4000);
    put_raw("sv/one/missions/a.lsc", a, sizeof(a));
    put_text("sv/one/data/m.toml", "[mission.yugi.22]\nscript = \"missions/a.lsc\"\n");
    snprintf(path, sizeof(path), "%s/sv", g_tmp);
    scan = port_mods_scan(path);
    idx = port_mods_resolve(scan, "one", "", 1);
    port_mods_install(idx);
    g->story = 0;
    g->mission = 22;
    check(port_missions_clamp_save(data) == 0 && g->mission == 22, "saves: with the mod the save in its mission loads as it is");
    g->mission = 23;
    g->story_clear = 1;
    check(port_missions_clamp_save(data) == 0 && g->mission == 23, "saves: with the mod its clear-data save (mission 23) loads as it is");
    port_mods_install(NULL);
    port_mods_scan_free(scan);
}

int port_selftest_newmission(void)
{
    char tmp[300];

    failures = 0;
    if (!port_fs_temp_dir(tmp, sizeof(tmp))) {
        check(0, "new missions: no temp folder");
        return failures;
    }
    snprintf(g_tmp, sizeof(g_tmp), "%syugioh_fk_newmission_%u", tmp, (unsigned)(time(NULL) ^ (unsigned)clock()));
    port_fs_remove_tree(g_tmp);
    SDL_CreateDirectory(g_tmp);

    test_retail("before");
    test_entries();
    test_mods();
    test_saves();
    test_retail("after"); /* and everything is back */

    port_mods_install(NULL);
    port_fs_remove_tree(g_tmp);
    printf("[selftest] new missions: %d failure(s)\n", failures);
    return failures;
}
