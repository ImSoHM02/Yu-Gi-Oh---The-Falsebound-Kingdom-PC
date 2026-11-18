/*
 * Where the PC port keeps its own files. See port_paths.h.
 */
#include "port_paths.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_timer.h>

#ifdef _WIN32
#include <windows.h>
#endif

#define PATH_CHARS 1024

static int g_ready;
static int g_mode;
static int g_root_writable;
static char g_exe[PATH_CHARS];
static char g_root[PATH_CHARS];
static char g_user[PATH_CHARS];
static int g_user_made; /* g_user is SDL's own answer (the folder exists) */
static char g_data_cli[PATH_CHARS];
static char g_cache_cli[PATH_CHARS];
static char g_cache[PATH_CHARS];
static char g_aurora_user[PATH_CHARS];

int port_paths_decide(int exe_dir_writable, int exe_dir_has_ini)
{
    return exe_dir_writable || exe_dir_has_ini;
}

static int ends_with_sep(const char* s)
{
    size_t n = strlen(s);

    return n > 0 && (s[n - 1] == '/' || s[n - 1] == '\\');
}

/* the separator a folder name already ends with, so that a subfolder's name does not mix them */
static const char* sep_of(const char* dir)
{
    size_t n = strlen(dir);

    return n > 0 && dir[n - 1] == '\\' ? "\\" : "/";
}

static void copy_dir(char* out, size_t size, const char* dir)
{
    snprintf(out, size, "%s", dir != NULL ? dir : "");
    if (out[0] != '\0' && !ends_with_sep(out) && strlen(out) + 1 < size) {
        strcat(out, "/");
    }
}

int port_paths_folder_writable(const char* dir)
{
    char probe[1200];
    SDL_IOStream* io;

    if (dir == NULL || dir[0] == '\0') {
        return 0;
    }
    snprintf(probe, sizeof(probe), "%s%syugioh_fk_write_test_%llu.tmp", dir, ends_with_sep(dir) ? "" : "/",
             (unsigned long long)SDL_GetTicksNS());
    io = SDL_IOFromFile(probe, "wb");
    if (io == NULL) {
        return 0;
    }
    SDL_CloseIO(io);
    SDL_RemovePath(probe);
    return 1;
}

static int file_exists(const char* path)
{
    SDL_PathInfo info;

    return SDL_GetPathInfo(path, &info) && info.type == SDL_PATHTYPE_FILE;
}

static const char* data_dir_request(void)
{
    const char* env;

    if (g_data_cli[0] != '\0') {
        return g_data_cli;
    }
    env = getenv("PORT_DATA_DIR");
    return env != NULL && env[0] != '\0' ? env : NULL;
}

static void choose(const char* exe_dir, const char* data_dir)
{
    char ini[1200];

    g_exe[0] = '\0';
    if (exe_dir != NULL) {
        copy_dir(g_exe, sizeof(g_exe), exe_dir);
    } else {
        copy_dir(g_exe, sizeof(g_exe), SDL_GetBasePath()); /* SDL keeps it; trailing separator */
    }
    g_cache[0] = '\0';
    g_aurora_user[0] = '\0';
    g_ready = 1;
    if (data_dir != NULL && data_dir[0] != '\0') {
        g_mode = PORT_PATHS_DATA_DIR;
        copy_dir(g_root, sizeof(g_root), data_dir);
        g_root_writable = 1; /* port_paths_prepare makes it and checks it (and refuses to start when it cannot be written) */
        return;
    }
    snprintf(ini, sizeof(ini), "%s%s", g_exe, PORT_SETTINGS_FILE_NAME);
    g_root_writable = port_paths_folder_writable(g_exe);
    g_mode = g_exe[0] != '\0' && port_paths_decide(g_root_writable, file_exists(ini)) ? PORT_PATHS_PORTABLE : PORT_PATHS_PER_USER;
    if (g_mode == PORT_PATHS_PORTABLE) {
        snprintf(g_root, sizeof(g_root), "%s", g_exe);
    } else {
        snprintf(g_root, sizeof(g_root), "%s", port_paths_user_dir()[0] != '\0' ? port_paths_user_dir() : g_exe);
    }
}

static void ensure(void)
{
    if (!g_ready) {
        choose(NULL, data_dir_request());
    }
}

void port_paths_set_data_dir(const char* dir)
{
    snprintf(g_data_cli, sizeof(g_data_cli), "%s", dir != NULL ? dir : "");
    g_ready = 0;
}

void port_paths_set_cache_dir(const char* dir)
{
    snprintf(g_cache_cli, sizeof(g_cache_cli), "%s", dir != NULL ? dir : "");
    g_cache[0] = '\0';
}

void port_paths_reinit_for_test(const char* exe_dir, const char* data_dir)
{
    if (exe_dir == NULL && data_dir == NULL) {
        choose(NULL, data_dir_request());
    } else {
        choose(exe_dir, data_dir);
    }
}

int port_paths_mode(void)
{
    ensure();
    return g_mode;
}

const char* port_paths_mode_name(void)
{
    switch (port_paths_mode()) {
    case PORT_PATHS_PORTABLE: return "portable";
    case PORT_PATHS_DATA_DIR: return "data-dir";
    default: return "per-user";
    }
}

int port_paths_portable(void)
{
    return port_paths_mode() == PORT_PATHS_PORTABLE;
}

const char* port_paths_exe_dir(void)
{
    ensure();
    return g_exe;
}

/* SDL_GetPrefPath's answer without its side effect (it creates the folder): the same rules as SDL 3's own (Windows: %APPDATA%\<app>\;
 * elsewhere $XDG_DATA_HOME/<app>/ or ~/.local/share/<app>/; macOS ~/Library/Application Support/<app>/). The self test compares the two
 * when the folder exists already. */
static void pref_path_peek(char* out, size_t size)
{
    out[0] = '\0';
#ifdef _WIN32
    {
        wchar_t w[MAX_PATH + 1];
        char base[PATH_CHARS];
        DWORD n = GetEnvironmentVariableW(L"APPDATA", w, MAX_PATH + 1);

        if (n == 0 || n > MAX_PATH || WideCharToMultiByte(CP_UTF8, 0, w, -1, base, (int)sizeof(base), NULL, NULL) == 0) {
            return;
        }
        snprintf(out, size, "%s%s%s\\", base, ends_with_sep(base) ? "" : "\\", PORT_APP_NAME);
    }
#elif defined(__APPLE__)
    {
        const char* home = getenv("HOME");

        if (home != NULL && home[0] != '\0') {
            snprintf(out, size, "%s%sLibrary/Application Support/%s/", home, ends_with_sep(home) ? "" : "/", PORT_APP_NAME);
        }
    }
#else
    {
        const char* xdg = getenv("XDG_DATA_HOME");
        const char* home = getenv("HOME");

        if (xdg != NULL && xdg[0] != '\0') {
            snprintf(out, size, "%s%s%s/", xdg, ends_with_sep(xdg) ? "" : "/", PORT_APP_NAME);
        } else if (home != NULL && home[0] != '\0') {
            snprintf(out, size, "%s%s.local/share/%s/", home, ends_with_sep(home) ? "" : "/", PORT_APP_NAME);
        }
    }
#endif
}

const char* port_paths_user_dir(void)
{
    if (g_user[0] == '\0') {
        const char* test = getenv("PORT_USER_DIR"); /* test hook: another per-user folder */

        if (test != NULL && test[0] != '\0') {
            copy_dir(g_user, sizeof(g_user), test);
        } else {
            pref_path_peek(g_user, sizeof(g_user));
        }
    }
    return g_user;
}

int port_paths_prepare(char* err, int errlen)
{
    ensure();
    if (g_mode == PORT_PATHS_DATA_DIR) {
        if (!SDL_CreateDirectory(g_root) || !port_paths_folder_writable(g_root)) {
            snprintf(err, (size_t)errlen, "The data folder %s cannot be made or written to (--data-dir / PORT_DATA_DIR).", g_root);
            return 0;
        }
        return 1;
    }
    if ((g_mode == PORT_PATHS_PER_USER || !g_root_writable) && !g_user_made) {
        const char* test = getenv("PORT_USER_DIR");

        if (test != NULL && test[0] != '\0') {
            SDL_CreateDirectory(test);
            copy_dir(g_user, sizeof(g_user), test);
        } else {
            char* pref = SDL_GetPrefPath(NULL, PORT_APP_NAME); /* the same call as Aurora's default userPath (aurora.cpp); creates it */

            if (pref != NULL) {
                snprintf(g_user, sizeof(g_user), "%s", pref);
                SDL_free(pref);
            }
        }
        g_user_made = 1;
        if (g_mode == PORT_PATHS_PER_USER && g_user[0] != '\0') {
            snprintf(g_root, sizeof(g_root), "%s", g_user);
        }
    }
    return 1;
}

const char* port_paths_base(void)
{
    ensure();
    return g_root;
}

const char* port_paths_files_root(void)
{
    ensure();
    if (g_mode == PORT_PATHS_PORTABLE && !g_root_writable && port_paths_user_dir()[0] != '\0') {
        return port_paths_user_dir(); /* settings and mods stay next to the executable, the rest in the per-user folder */
    }
    return g_root;
}

/* 1 when the files go to the per-user folder itself, where Aurora's default puts its own files at the top */
static int files_in_user_dir(void)
{
    ensure();
    return g_mode == PORT_PATHS_PER_USER || (g_mode == PORT_PATHS_PORTABLE && !g_root_writable);
}

const char* port_paths_aurora_user_dir(void)
{
    if (files_in_user_dir()) {
        const char* test = getenv("PORT_USER_DIR");

        /* Aurora's default (the per-user folder), or the test hook's folder in its place */
        return test != NULL && test[0] != '\0' ? port_paths_user_dir() : "";
    }
    if (g_aurora_user[0] == '\0') {
        snprintf(g_aurora_user, sizeof(g_aurora_user), "%suser%s", port_paths_files_root(), sep_of(port_paths_files_root()));
    }
    return g_aurora_user;
}

int port_paths_cache_dir_overridden(void)
{
    const char* env = getenv("PORT_CACHE_DIR");

    return g_cache_cli[0] != '\0' || (env != NULL && env[0] != '\0');
}

const char* port_paths_cache_dir(void)
{
    if (g_cache[0] == '\0') {
        const char* env = getenv("PORT_CACHE_DIR");

        if (g_cache_cli[0] != '\0') {
            copy_dir(g_cache, sizeof(g_cache), g_cache_cli);
        } else if (env != NULL && env[0] != '\0') {
            copy_dir(g_cache, sizeof(g_cache), env);
        } else if (files_in_user_dir()) {
            snprintf(g_cache, sizeof(g_cache), "%s", port_paths_files_root());
        } else {
            snprintf(g_cache, sizeof(g_cache), "%scache%s", port_paths_files_root(), sep_of(port_paths_files_root()));
        }
    }
    return g_cache;
}

const char* port_paths_own_cache_dir(void)
{
    static char dir[PATH_CHARS + 8];

    if (files_in_user_dir()) {
        snprintf(dir, sizeof(dir), "%s", port_paths_files_root()); /* where hash_cache.txt has always been in per-user mode */
    } else {
        snprintf(dir, sizeof(dir), "%scache%s", port_paths_files_root(), sep_of(port_paths_files_root()));
    }
    return dir;
}

const char* port_paths_crash_dir(void)
{
    static char dir[PATH_CHARS + 8];
    const char* root = port_paths_files_root();

    snprintf(dir, sizeof(dir), "%s%s", root, root[0] != '\0' ? "crash" : "");
    return dir;
}

FILE* port_fopen_utf8(const char* path, const char* mode)
{
#ifdef _WIN32
    wchar_t wpath[1100], wmode[16];

    if (MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, (int)(sizeof(wpath) / sizeof(wpath[0]))) == 0 ||
        MultiByteToWideChar(CP_UTF8, 0, mode, -1, wmode, (int)(sizeof(wmode) / sizeof(wmode[0]))) == 0) {
        return fopen(path, mode);
    }
    return _wfopen(wpath, wmode);
#else
    return fopen(path, mode);
#endif
}
