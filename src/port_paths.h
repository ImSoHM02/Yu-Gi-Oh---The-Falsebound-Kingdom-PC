/*
 * Where the PC port keeps its own files (release blocker R7, port/docs/release-checklist.md; port/docs/settings-menu.md, "Where the files
 * are").
 *
 * Two modes, chosen once at start:
 *   portable  the executable's folder is writable, or it already holds yugioh_fk.ini: yugioh_fk.ini and mods/ next to the executable
 *             (as before 2026-10-29);
 *   per-user  otherwise (an install in a read-only folder such as Program Files): yugioh_fk.ini and mods/ in the per-user folder.
 *
 * The per-user folder is the one Aurora already uses for the memory card, the controller mappings, imgui.ini and its shader caches:
 * SDL_GetPrefPath(NULL, PORT_APP_NAME) (on Windows %APPDATA%\Yu-Gi-Oh! The Falsebound Kingdom\). Crash reports fall back to its crash\
 * subfolder too, so every per-user file of the game is in one place. The memory card's location is unchanged (existing saves are found).
 *
 * --settings / PORT_SETTINGS, mods.dir / --mods-dir / PORT_MODS_DIR, card.dir / --card-dir and PORT_CRASH_DIR still win.
 * Test hook: PORT_USER_DIR=<folder> stands in for the per-user folder (the settings, mods and crash fallback; the memory card follows
 * card.dir as before), so that a test never writes into the player's own folder.
 *
 * Plain C, SDL only.
 */
#ifndef PORT_PATHS_H
#define PORT_PATHS_H

#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The application name given to Aurora (AuroraConfig.appName): it names Aurora's per-user folder. */
#define PORT_APP_NAME "Yu-Gi-Oh! The Falsebound Kingdom"
#define PORT_SETTINGS_FILE_NAME "yugioh_fk.ini"

/* The choice itself (pure, for the self test): 1 = portable (next to the executable), 0 = the per-user folder. */
int port_paths_decide(int exe_dir_writable, int exe_dir_has_ini);

/* Can a file be created in this folder? (A probe file that is removed again.) */
int port_paths_folder_writable(const char* dir);

/* The folders in force, each with a trailing separator ("" when unknown). The first call makes the choice. */
int port_paths_portable(void);
const char* port_paths_exe_dir(void);  /* the executable's folder */
const char* port_paths_user_dir(void); /* the per-user folder (created by SDL when missing) */
const char* port_paths_base(void);     /* where yugioh_fk.ini and mods/ go by default: one of the two above */

/* fopen with a UTF-8 path (on Windows the C library's fopen takes the ANSI code page; a per-user folder under a user name outside it
 * would not open). */
FILE* port_fopen_utf8(const char* path, const char* mode);

/* Self test: make the choice again as if the executable's folder were `exe_dir` (NULL: the real one). */
void port_paths_reinit_for_test(const char* exe_dir);

#ifdef __cplusplus
}
#endif

#endif
