/*
 * Where the PC port keeps its own files (release blockers R7 and R11, docs/release-checklist.md; docs/disc.md, "Where the port's own
 * files go").
 *
 * Three modes, chosen once at start:
 *   portable  the default: the executable's folder can be written (or already holds yugioh_fk.ini), and everything the game writes goes
 *             there, so deleting the folder removes the game;
 *   data-dir  --data-dir <dir> / PORT_DATA_DIR: the same layout in that folder (created if missing), for launchers and AppImages;
 *   per-user  the executable's folder cannot be written (an install under Program Files): yugioh_fk.ini, mods/, replays/ and crash/ in
 *             the per-user folder, with Aurora's own files (the memory card, the controller mappings, the shader caches) at its top, as
 *             Aurora has always put them.
 *
 * The layout of the portable and data-dir modes (the root is the executable's folder or the data folder):
 *   yugioh_fk.ini  the settings
 *   mods/          the mods
 *   user/          Aurora's user folder: the memory card (user/USA/Card A), the controller mappings
 *   cache/         Aurora's shader and pipeline caches, the disc hash cache
 *   crash/         crash reports
 *   replays/       online versus replays (and the developer's screenshots/ and flight/)
 *
 * The per-user folder is Aurora's: SDL_GetPrefPath(NULL, PORT_APP_NAME) (on Windows %APPDATA%\Yu-Gi-Oh! The Falsebound Kingdom\). The
 * portable and data-dir modes never create or use it, with one exception kept from before: a portable folder that holds yugioh_fk.ini but
 * cannot be written keeps its settings and mods but sends everything else (user/, cache/, crash/, replays/) to the per-user folder.
 *
 * Explicit choices still win: --settings / PORT_SETTINGS, mods.dir / --mods-dir / PORT_MODS_DIR, card.dir / --card-dir (Aurora's user
 * folder), --cache-dir / PORT_CACHE_DIR, PORT_CRASH_DIR. Test hook: PORT_USER_DIR=<folder> stands in for the per-user folder.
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

enum {
    PORT_PATHS_PORTABLE = 0, /* the executable's folder */
    PORT_PATHS_DATA_DIR = 1, /* --data-dir / PORT_DATA_DIR */
    PORT_PATHS_PER_USER = 2  /* the executable's folder cannot be written */
};

/* The choice itself (pure, for the self test): 1 = portable (next to the executable), 0 = the per-user folder. */
int port_paths_decide(int exe_dir_writable, int exe_dir_has_ini);

/* Can a file be created in this folder? (A probe file that is removed again.) */
int port_paths_folder_writable(const char* dir);

/* --data-dir and --cache-dir, before anything below is asked (NULL or "": none; PORT_DATA_DIR and PORT_CACHE_DIR are read otherwise). */
void port_paths_set_data_dir(const char* dir);
void port_paths_set_cache_dir(const char* dir);

/* At start, before anything is written: creates the data folder (data-dir mode) or the per-user folder (per-user mode, or a portable folder
 * that cannot be written). Nothing is created in portable mode. Returns 0 with a message when the data folder cannot be made or written.
 * --print-paths does not call it. */
int port_paths_prepare(char* err, int errlen);

/* The folders in force, each with a trailing separator ("" when unknown). The first call makes the choice; none of them creates anything. */
int port_paths_mode(void);              /* PORT_PATHS_* */
const char* port_paths_mode_name(void); /* "portable", "data-dir", "per-user" */
int port_paths_portable(void);          /* 1 in portable mode */
const char* port_paths_exe_dir(void);   /* the executable's folder */
const char* port_paths_user_dir(void);  /* the per-user folder (SDL's once prepared; before that computed the same way, without creating it) */
const char* port_paths_base(void);      /* the root: where yugioh_fk.ini and mods/ go by default */
const char* port_paths_files_root(void); /* where user/, cache/, crash/ and replays/ go: the root, or the per-user folder (see above) */
/* Aurora's user folder when card.dir is empty: <files root>user/, or "" when the files root is the per-user folder (Aurora's default: the
 * per-user folder itself, as always; PORT_USER_DIR's folder in its place when that hook is set). */
const char* port_paths_aurora_user_dir(void);
/* Aurora's cache folder (dawn_cache.db, pipeline_cache.db): --cache-dir, PORT_CACHE_DIR, <files root>cache/, or
 * the per-user folder itself when the files root is the per-user folder. */
const char* port_paths_cache_dir(void);
int port_paths_cache_dir_overridden(void); /* 1 when --cache-dir or PORT_CACHE_DIR named it */
/* The port's own cache (the disc hash cache): <files root>cache/, or the per-user folder itself when the files root is the per-user folder.
 * Not moved by --cache-dir / PORT_CACHE_DIR, which are about the shader caches: a test run with a fresh shader cache keeps the disc's hash. */
const char* port_paths_own_cache_dir(void);
/* The crash report folder, without a trailing separator: <files root>crash (PORT_CRASH_DIR is the crash handlers' own). */
const char* port_paths_crash_dir(void);

/* fopen with a UTF-8 path (on Windows the C library's fopen takes the ANSI code page; a per-user folder under a user name outside it
 * would not open). */
FILE* port_fopen_utf8(const char* path, const char* mode);

/* Self test: make the choice again as if the executable's folder were `exe_dir` and the data folder `data_dir` (both NULL: the real
 * choice, with --data-dir and PORT_DATA_DIR). */
void port_paths_reinit_for_test(const char* exe_dir, const char* data_dir);

#ifdef __cplusplus
}
#endif

#endif
