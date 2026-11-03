/*
 * Starting the program again (port_relaunch.h).
 */
#include "port_relaunch.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#else
#include <unistd.h>
#endif

static int g_argc;
static char** g_argv;
static PortRelaunchMode g_mode;
static char g_replay[1024];

void port_relaunch_set_replay(const char* path)
{
    snprintf(g_replay, sizeof(g_replay), "%s", path != NULL ? path : "");
}

void port_relaunch_init(int argc, char** argv)
{
    g_argc = argc;
    g_argv = argv;
}

void port_relaunch_request(PortRelaunchMode mode)
{
    g_mode = mode;
}

PortRelaunchMode port_relaunch_pending(void)
{
    return g_mode;
}

#ifdef _WIN32
/* One argument quoted as CommandLineToArgvW reads it back. */
static void append_quoted(wchar_t* out, size_t size, const wchar_t* arg)
{
    size_t n = wcslen(out);
    const wchar_t* p;

    if (n + 2 >= size) {
        return;
    }
    if (n != 0) {
        out[n++] = L' ';
    }
    out[n++] = L'"';
    for (p = arg; *p != 0 && n + 4 < size; p++) {
        size_t backslashes = 0;

        while (*p == L'\\') {
            backslashes++;
            p++;
        }
        if (*p == 0) {
            while (backslashes-- > 0 && n + 4 < size) {
                out[n++] = L'\\';
                out[n++] = L'\\';
            }
            break;
        }
        if (*p == L'"') {
            while (backslashes-- > 0 && n + 4 < size) {
                out[n++] = L'\\';
                out[n++] = L'\\';
            }
            out[n++] = L'\\';
            out[n++] = L'"';
        } else {
            while (backslashes-- > 0 && n + 4 < size) {
                out[n++] = L'\\';
            }
            out[n++] = *p;
        }
    }
    out[n++] = L'"';
    out[n] = 0;
}
#endif

int port_relaunch_run(void)
{
    if (g_mode == PORT_RELAUNCH_NONE) {
        return 0;
    }
#ifdef _WIN32
    {
        int wargc = 0;
        wchar_t** wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
        wchar_t exe[MAX_PATH * 2];
        size_t size = 32768;
        wchar_t* cmd = (wchar_t*)calloc(size, sizeof(wchar_t));
        STARTUPINFOW si;
        PROCESS_INFORMATION pi;
        int i;

        if (wargv == NULL || cmd == NULL || GetModuleFileNameW(NULL, exe, (DWORD)(sizeof(exe) / sizeof(exe[0]))) == 0) {
            fprintf(stderr, "[relaunch] the command line could not be read\n");
            free(cmd);
            return -1;
        }
        append_quoted(cmd, size, exe);
        for (i = 1; i < wargc; i++) {
            if (wcscmp(wargv[i], L"--versus-lobby") == 0) {
                continue;
            }
            if (wcscmp(wargv[i], L"--vs-auto") == 0 || wcscmp(wargv[i], L"--replay") == 0 || wcscmp(wargv[i], L"--replay-shots") == 0) {
                i++; /* and its file */
                continue;
            }
            if (wcscmp(wargv[i], L"--replay-quit") == 0) {
                continue;
            }
            append_quoted(cmd, size, wargv[i]);
        }
        if (g_mode == PORT_RELAUNCH_VERSUS) {
            append_quoted(cmd, size, L"--versus-lobby");
        }
        if (g_mode == PORT_RELAUNCH_REPLAY) {
            wchar_t wpath[1024];

            if (MultiByteToWideChar(CP_UTF8, 0, g_replay, -1, wpath, (int)(sizeof(wpath) / sizeof(wpath[0]))) <= 0) {
                wpath[0] = 0;
            }
            append_quoted(cmd, size, L"--replay");
            append_quoted(cmd, size, wpath);
        }
        LocalFree(wargv);
        memset(&si, 0, sizeof(si));
        si.cb = sizeof(si);
        memset(&pi, 0, sizeof(pi));
        if (!CreateProcessW(exe, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
            fprintf(stderr, "[relaunch] the program could not be started again (error %lu)\n", (unsigned long)GetLastError());
            free(cmd);
            return -1;
        }
        printf("[relaunch] started %s (process %lu)\n",
               g_mode == PORT_RELAUNCH_VERSUS   ? "an online versus session"
               : g_mode == PORT_RELAUNCH_REPLAY ? "a replay's playback"
                                                : "the game",
               (unsigned long)pi.dwProcessId);
        fflush(stdout);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        free(cmd);
        return 0;
    }
#else
    {
        char** args = (char**)calloc((size_t)g_argc + 3, sizeof(char*));
        int n = 0;
        int i;

        if (args == NULL || g_argc < 1) {
            free(args);
            return -1;
        }
        args[n++] = g_argv[0];
        for (i = 1; i < g_argc; i++) {
            if (strcmp(g_argv[i], "--versus-lobby") == 0) {
                continue;
            }
            if (strcmp(g_argv[i], "--vs-auto") == 0 || strcmp(g_argv[i], "--replay") == 0 || strcmp(g_argv[i], "--replay-shots") == 0) {
                i++;
                continue;
            }
            if (strcmp(g_argv[i], "--replay-quit") == 0) {
                continue;
            }
            args[n++] = g_argv[i];
        }
        if (g_mode == PORT_RELAUNCH_VERSUS) {
            args[n++] = (char*)"--versus-lobby";
        }
        if (g_mode == PORT_RELAUNCH_REPLAY) {
            args[n++] = (char*)"--replay";
            args[n++] = g_replay;
        }
        args[n] = NULL;
        fflush(stdout);
        execv("/proc/self/exe", args);
        execvp(g_argv[0], args);
        fprintf(stderr, "[relaunch] the program could not be started again\n");
        free(args);
        return -1;
    }
#endif
}
