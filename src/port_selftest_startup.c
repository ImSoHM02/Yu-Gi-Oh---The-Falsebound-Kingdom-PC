/*
 * Self test of the start-up (--selftest, called from port_selftest.c; release blockers R2, R3, R7, R13): the order of the disc sources,
 * the header check on made-up headers, the whole-image verdicts, the "Change disc..." answers through PORT_DISC_DIALOG (cancel and
 * refusals only: an accepted pick would write the settings file), the folder choice for the settings and mods, and the developer
 * switch. No dialog and no message box is opened.
 */
#include "port_loop.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL_filesystem.h>

#include "port_debug.h"
#include "port_disc.h"
#include "port_mission_select.h"
#include "port_paths.h"
#include "port_settings.h"
#include "port_mods_fs.h"

static int failures;

static void check(int ok, const char* what)
{
    printf("[selftest] %s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) {
        failures++;
    }
}

static void set_env(const char* name, const char* value)
{
#ifdef _WIN32
    _putenv_s(name, value != NULL ? value : "");
#else
    if (value != NULL) {
        setenv(name, value, 1);
    } else {
        unsetenv(name);
    }
#endif
}

static void test_order(void)
{
    const char* p = NULL;

    check(port_disc_choose("a.iso", "b.iso", "c.iso", &p) == PORT_DISC_FROM_CLI && strcmp(p, "a.iso") == 0,
          "disc order: --disc comes before YUGIOH_DISC and disc.path");
    check(port_disc_choose(NULL, "b.iso", "c.iso", &p) == PORT_DISC_FROM_ENV && strcmp(p, "b.iso") == 0,
          "disc order: YUGIOH_DISC comes before disc.path");
    check(port_disc_choose(NULL, NULL, "c.iso", &p) == PORT_DISC_FROM_SETTING && strcmp(p, "c.iso") == 0,
          "disc order: disc.path when neither --disc nor YUGIOH_DISC names an image");
    check(port_disc_choose("", "", "", &p) == PORT_DISC_FROM_NONE && p == NULL, "disc order: empty values count as missing (then the dialog)");
    check(port_disc_choose(NULL, "", "c.iso", &p) == PORT_DISC_FROM_SETTING, "disc order: an empty YUGIOH_DISC does not hide disc.path");
    check(strstr(port_disc_source_name(PORT_DISC_FROM_SETTING), "disc.path") != NULL &&
              strstr(port_disc_source_name(PORT_DISC_FROM_CLI), "--disc") != NULL,
          "disc order: the Help tab names each source");
    check(port_settings_find("disc.path") != NULL && (port_settings_find("disc.path")->flags & PORT_SETTING_RESTART) != 0,
          "disc.path is a setting, read at start");
}

static void test_header(void)
{
    char msg[400];
    char title[64];

    memset(title, 0, sizeof(title));
    memcpy(title, "Yu-Gi-Oh! The Falsebound Kingdom", 32);
    check(port_disc_check_id("GYFEA4", title, msg, sizeof(msg)) == 1 && msg[0] == '\0', "header: GYFEA4 passes");
    check(port_disc_check_id("GYFPA4", title, msg, sizeof(msg)) == 0 && strstr(msg, "GYFPA4") != NULL && strstr(msg, "European") != NULL &&
              strstr(msg, "only the USA version (GYFEA4)") != NULL,
          "header: the European version is refused, named, and the USA version is asked for");
    printf("[selftest]   %s\n", msg);
    check(port_disc_check_id("GYFJA4", title, msg, sizeof(msg)) == 0 && strstr(msg, "Japanese") != NULL, "header: the Japanese version is refused");
    check(port_disc_check_id("GYFE01", title, msg, sizeof(msg)) == 0 && strstr(msg, "GYFE01") != NULL, "header: GYFE with another maker code is refused");
    memset(title, ' ', sizeof(title));
    memcpy(title, "Super Smash Bros Melee", 22);
    check(port_disc_check_id("GALE01", title, msg, sizeof(msg)) == 0 && strstr(msg, "GALE01") != NULL &&
              strstr(msg, "\"Super Smash Bros Melee\"") != NULL,
          "header: another game is refused with its id and title (trailing spaces trimmed)");
    printf("[selftest]   %s\n", msg);
    check(port_disc_check_id("\x01\xFFXY\n\0", NULL, msg, sizeof(msg)) == 0 && strstr(msg, "??XY??") != NULL,
          "header: unprintable id bytes are shown as '?'");
    if (port_disc_path()[0] != '\0') {
        char id[6], t[65];

        check(port_disc_read_id(port_disc_path(), id, t, msg, sizeof(msg)) && memcmp(id, PORT_DISC_GAME_ID, 6) == 0,
              "header: the disc of this run reads as GYFEA4");
        check(port_disc_source() == PORT_DISC_FROM_CLI || port_disc_source() == PORT_DISC_FROM_ENV || port_disc_source() == PORT_DISC_FROM_SETTING ||
                  (port_disc_source() == PORT_DISC_FROM_DIALOG && getenv("PORT_DISC_DIALOG") != NULL),
              "the disc of this run came from --disc, YUGIOH_DISC, disc.path or PORT_DISC_DIALOG (no real dialog in a test run)");
    }
    check(port_disc_read_id("Z:/no/such/folder/no_such_disc.iso", (char[6]){ 0 }, NULL, msg, sizeof(msg)) == 0 &&
              strstr(msg, "does not exist") != NULL,
          "header: a missing file is refused with a message");
}

static void test_verify_text(void)
{
    char msg[400];

    port_disc_verify_verdict(PORT_DISC_VERIFY_MATCH, PORT_DISC_RETAIL_SHA1, PORT_DISC_RETAIL_SIZE, msg, sizeof(msg));
    check(strstr(msg, "matches the retail disc") != NULL && strstr(msg, PORT_DISC_RETAIL_SHA1) != NULL, "verify: the match text names the SHA-1");
    port_disc_verify_verdict(PORT_DISC_VERIFY_DIFFERS, "0123456789012345678901234567890123456789", 1000, msg, sizeof(msg));
    check(strstr(msg, "Warning") != NULL && strstr(msg, "still runs") != NULL && strstr(msg, PORT_DISC_RETAIL_SHA1) != NULL,
          "verify: a different image is a warning that says the game still runs and names both hashes");
}

static void test_change(void)
{
    char msg[600];
    int r;

    set_env("PORT_DISC_DIALOG", "cancel");
    port_disc_change_begin(NULL);
    r = port_disc_change_poll(msg, sizeof(msg));
    check(r == -1 && strstr(msg, "nothing changed") != NULL && !port_disc_change_pending(), "Change disc: Cancel changes nothing");
    set_env("PORT_DISC_DIALOG", "Z:/no/such/folder/no_such_disc.iso");
    port_disc_change_begin(NULL);
    r = port_disc_change_poll(msg, sizeof(msg));
    check(r == -1 && strstr(msg, "does not exist") != NULL, "Change disc: a missing file is refused, disc.path unchanged");
    set_env("PORT_DISC_DIALOG", NULL);
}

static int same_text(const char* a, const char* b)
{
    return a != NULL && b != NULL && strcmp(a, b) == 0;
}

static void test_folders(void)
{
    char tmp[600];
    const char* hook = getenv("PORT_USER_DIR");
    char dir[600], ini[700], want[700], data[700];
    SDL_PathInfo info;
    FILE* f;

    check(port_paths_decide(1, 0) == 1 && port_paths_decide(1, 1) == 1 && port_paths_decide(0, 1) == 1 && port_paths_decide(0, 0) == 0,
          "folders: portable when the executable's folder is writable or already holds yugioh_fk.ini, else the per-user folder");
    check(port_paths_user_dir()[0] != '\0' && strstr(port_paths_user_dir(), hook != NULL && hook[0] != '\0' ? hook : PORT_APP_NAME) != NULL,
          "folders: the per-user folder is Aurora's (named after the application, where the memory card is)");
    if ((hook == NULL || hook[0] == '\0') && SDL_GetPathInfo(port_paths_user_dir(), &info)) {
        /* the folder exists already, so asking SDL creates nothing: its answer must be the one computed without creating it */
        char* pref = SDL_GetPrefPath(NULL, PORT_APP_NAME);

        check(pref != NULL && same_text(pref, port_paths_user_dir()), "folders: the per-user folder is named as SDL names it");
        SDL_free(pref);
    }
    if (!port_fs_temp_dir(tmp, sizeof(tmp))) { /* the temp folder (TEMP; TMPDIR or /tmp), never the current folder */
        snprintf(tmp, sizeof(tmp), ".");
    }
    snprintf(dir, sizeof(dir), "%s/fbk_paths_selftest/", tmp);
    SDL_CreateDirectory(dir);
    check(port_paths_folder_writable(dir) == 1, "folders: a writable folder is seen as writable (the probe file is removed again)");
    check(port_paths_folder_writable("Z:/no/such/folder/") == 0, "folders: a folder that cannot be written (here: missing) is not");

    port_paths_reinit_for_test(dir, NULL);
    check(port_paths_mode() == PORT_PATHS_PORTABLE && port_paths_portable() == 1 && same_text(port_paths_base(), port_paths_exe_dir()) &&
              same_text(port_paths_files_root(), port_paths_exe_dir()),
          "folders: a writable executable folder holds the settings and mods (portable)");
    snprintf(want, sizeof(want), "%suser/", dir);
    check(same_text(port_paths_aurora_user_dir(), want), "folders: portable: the memory card and Aurora's other user files in user/");
    snprintf(want, sizeof(want), "%scache/", dir);
    check(port_paths_cache_dir_overridden() || same_text(port_paths_cache_dir(), want),
          "folders: portable: the shader caches in cache/ (unless --cache-dir or PORT_CACHE_DIR)");
    snprintf(want, sizeof(want), "%scrash", dir);
    check(same_text(port_paths_crash_dir(), want), "folders: portable: crash reports in crash/");

    port_paths_reinit_for_test("Z:/no/such/folder/", NULL);
    check(port_paths_mode() == PORT_PATHS_PER_USER && same_text(port_paths_base(), port_paths_user_dir()) &&
              (hook != NULL && hook[0] != 0 ? same_text(port_paths_aurora_user_dir(), port_paths_user_dir()) : port_paths_aurora_user_dir()[0] == 0),
          "folders: an executable folder that cannot be written sends everything to the per-user folder (Aurora's files at its top)");
    snprintf(want, sizeof(want), "%scrash", port_paths_user_dir());
    check(same_text(port_paths_crash_dir(), want) && (port_paths_cache_dir_overridden() || same_text(port_paths_cache_dir(), port_paths_user_dir())),
          "folders: per-user: crash reports in its crash folder, the shader caches at its top (as before)");

    snprintf(ini, sizeof(ini), "%s%s", dir, PORT_SETTINGS_FILE_NAME);
    f = fopen(ini, "w");
    if (f != NULL) {
        fputs("# test\n", f);
        fclose(f);
    }
    port_paths_reinit_for_test(dir, NULL);
    check(port_paths_portable() == 1, "folders: an executable folder that holds yugioh_fk.ini stays portable");
    remove(ini);

    snprintf(data, sizeof(data), "%sdata_dir_not_made/", dir);
    port_paths_reinit_for_test("Z:/no/such/folder/", data);
    snprintf(want, sizeof(want), "%suser/", data);
    check(port_paths_mode() == PORT_PATHS_DATA_DIR && same_text(port_paths_base(), data) && same_text(port_paths_files_root(), data) &&
              same_text(port_paths_aurora_user_dir(), want),
          "folders: --data-dir holds everything in the portable layout, whatever the executable's folder");
    check(!SDL_GetPathInfo(data, &info), "folders: naming the data folder creates nothing (port_paths_prepare does, at start)");
    SDL_RemovePath(dir);

    port_paths_reinit_for_test(NULL, NULL); /* the real choice again (the settings path of this run was fixed at start and is not changed) */
    check(port_paths_exe_dir()[0] != '\0', "folders: the executable's folder is known");
}

/* --start-mission is checked against the disc's mission counts, so pc_main.c checks it only after the accepted disc's tables are in the
 * game's tables (it used to be checked while parsing the command line, when the counts were still 0, and refused every mission). */
static void test_start_mission(void)
{
    char err[200] = "";
    int was_pending = port_ms_pending();

    check(port_ms_mission_count(0) == 22 && port_ms_mission_count(1) == 21 && port_ms_mission_count(2) == 10,
          "start mission: the mission counts are the disc's once its tables are read (22, 21, 10)");
    check(port_ms_request_text("y02", err, sizeof(err)) && port_ms_pending(), "start mission: y02 is accepted after the tables load");
    port_ms_cancel();
    check(port_ms_request_text("j10", err, sizeof(err)) && port_ms_pending(), "start mission: j10, the last of Joey's story, is accepted");
    port_ms_cancel();
    err[0] = '\0';
    check(!port_ms_request_text("y23", err, sizeof(err)) && strstr(err, "'y23' is not a mission (y01..y22, s01..s21, j01..j10") != NULL,
          "start mission: an unknown id (y23) is refused with the counts in the message");
    printf("[selftest]   %s\n", err);
    check(!port_ms_pending() && !was_pending, "start mission: nothing is left queued");
}

static void test_developer(void)
{
    int was = port_developer_mode();

    check(was == 1, "developer mode: the self test runs with it (it checks the Developer tab)");
    port_developer_set_mode(0);
    check(port_developer_mode() == 0, "developer mode: off without --developer (the Developer tab and menu and the flight recorder key are hidden)");
    port_developer_set_mode(was);
}

int port_selftest_startup(void)
{
    failures = 0;
    test_order();
    test_header();
    test_verify_text();
    test_change();
    test_folders();
    test_start_mission();
    test_developer();
    return failures;
}
