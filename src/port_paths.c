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

static int g_ready;
static int g_portable;
static char g_exe[1024];
static char g_user[1024];

int port_paths_decide(int exe_dir_writable, int exe_dir_has_ini)
{
    return exe_dir_writable || exe_dir_has_ini;
}

int port_paths_folder_writable(const char* dir)
{
    char probe[1200];
    SDL_IOStream* io;

    if (dir == NULL || dir[0] == '\0') {
        return 0;
    }
    snprintf(probe, sizeof(probe), "%s%syugioh_fk_write_test_%llu.tmp", dir,
             (dir[strlen(dir) - 1] == '/' || dir[strlen(dir) - 1] == '\\') ? "" : "/", (unsigned long long)SDL_GetTicksNS());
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

static void choose(const char* exe_dir)
{
    char ini[1200];
    int writable, has_ini;

    g_exe[0] = '\0';
    if (exe_dir != NULL) {
        snprintf(g_exe, sizeof(g_exe), "%s", exe_dir);
    } else {
        const char* base = SDL_GetBasePath(); /* SDL keeps it; trailing separator */

        if (base != NULL) {
            snprintf(g_exe, sizeof(g_exe), "%s", base);
        }
    }
    if (g_exe[0] != '\0' && g_exe[strlen(g_exe) - 1] != '/' && g_exe[strlen(g_exe) - 1] != '\\') {
        snprintf(g_exe + strlen(g_exe), sizeof(g_exe) - strlen(g_exe), "/");
    }
    snprintf(ini, sizeof(ini), "%s%s", g_exe, PORT_SETTINGS_FILE_NAME);
    writable = port_paths_folder_writable(g_exe);
    has_ini = g_exe[0] != '\0' && file_exists(ini);
    g_portable = g_exe[0] == '\0' ? 0 : port_paths_decide(writable, has_ini);
    g_ready = 1;
}

static void ensure(void)
{
    if (!g_ready) {
        choose(NULL);
    }
}

void port_paths_reinit_for_test(const char* exe_dir)
{
    choose(exe_dir);
}

int port_paths_portable(void)
{
    ensure();
    return g_portable;
}

const char* port_paths_exe_dir(void)
{
    ensure();
    return g_exe;
}

const char* port_paths_user_dir(void)
{
    if (g_user[0] == '\0') {
        const char* test = getenv("PORT_USER_DIR"); /* test hook: another per-user folder (not the memory card's: card.dir) */
        char* pref;

        if (test != NULL && test[0] != '\0') {
            size_t n;

            SDL_CreateDirectory(test);
            snprintf(g_user, sizeof(g_user), "%s", test);
            n = strlen(g_user);
            if (n > 0 && g_user[n - 1] != '/' && g_user[n - 1] != '\\' && n + 1 < sizeof(g_user)) {
                g_user[n] = '/';
                g_user[n + 1] = '\0';
            }
            return g_user;
        }
        pref = SDL_GetPrefPath(NULL, PORT_APP_NAME); /* the same call as Aurora's default userPath (aurora.cpp) */
        if (pref != NULL) {
            snprintf(g_user, sizeof(g_user), "%s", pref);
            SDL_free(pref);
        }
    }
    return g_user;
}

const char* port_paths_base(void)
{
    ensure();
    if (g_portable) {
        return g_exe;
    }
    return port_paths_user_dir()[0] != '\0' ? port_paths_user_dir() : g_exe;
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
