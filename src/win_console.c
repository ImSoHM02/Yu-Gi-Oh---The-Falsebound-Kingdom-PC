/*
 * Console output for the windowed build (Windows only; a no-op elsewhere).
 *
 * yugioh_fk.exe links as a GUI subsystem program (WIN32_EXECUTABLE in port/CMakeLists.txt; SDL's WinMain calls
 * Aurora's main), so starting it never opens a console window of its own. Its standard handles are still the
 * ones the parent passed: a pipe or file in scripted runs (the usual case for tools and workers) works as before.
 * Started from a terminal without redirection there are no handles, so the program attaches to the terminal's
 * console and writes there. Started from Explorer there is neither, and the output is dropped.
 */
#include "win_console.h"

#ifdef _WIN32

#include <stdio.h>

#include <windows.h>

static int g_present = 1; /* until port_attach_console has looked */

static int has_handle(DWORD which)
{
    HANDLE h = GetStdHandle(which);

    return h != NULL && h != INVALID_HANDLE_VALUE && GetFileType(h) != FILE_TYPE_UNKNOWN;
}

void port_attach_console(void)
{
    int out = has_handle(STD_OUTPUT_HANDLE);
    int err = has_handle(STD_ERROR_HANDLE);

    g_present = err;
    if ((out && err) || !AttachConsole(ATTACH_PARENT_PROCESS)) {
        return;
    }
    if (!out) {
        freopen("CONOUT$", "w", stdout);
    }
    if (!err) {
        g_present = freopen("CONOUT$", "w", stderr) != NULL;
    }
}

int port_console_present(void)
{
    return g_present;
}

#else

void port_attach_console(void)
{
}

int port_console_present(void)
{
    return 1;
}

#endif
