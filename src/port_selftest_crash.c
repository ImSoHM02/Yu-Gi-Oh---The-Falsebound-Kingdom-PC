/*
 * Self test of the crash reporter (--selftest, called from port_selftest.c): the report writer is run exactly as the crash filter runs
 * it (same folder choice, same file naming, same text, stderr too) for a made-up access violation, without crashing. Checks the folder
 * fallback, the content of the report, the log ring, and that the process has the Windows Error Reporting dialog turned off.
 * A real crash is tested with PORT_CRASH_TEST (port/docs/crash-reports.md).
 */
#include "port_loop.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "crash_handler.h"

#if __has_include("port_version.h")
#include "port_version.h"
#endif
#ifdef PORT_VERSION_STRING
#define PORT_SELFTEST_VERSION PORT_VERSION_STRING
#else
#define PORT_SELFTEST_VERSION "unknown"
#endif

#ifdef _WIN32

#include <windows.h>

static int failures;

static void check(int ok, const char* what)
{
    printf("[selftest] %s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) {
        failures++;
    }
}

/* The whole file as a NUL-terminated string (malloc), or NULL. */
static char* read_all(const char* path)
{
    FILE* f = fopen(path, "rb");
    long n;
    char* text;

    if (f == NULL) {
        return NULL;
    }
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    text = (char*)malloc((size_t)n + 1);
    if (text != NULL) {
        size_t got = fread(text, 1, (size_t)n, f);

        text[got] = '\0';
    }
    fclose(f);
    return text;
}

static int contains(const char* text, const char* needle)
{
    return text != NULL && strstr(text, needle) != NULL;
}

int port_selftest_crash(void)
{
    char base[400], primary[420], fallback[420], blocker[420], under_blocker[440];
    const char* tmp = getenv("TEMP");
    const char* path1;
    const char* path2;
    char first[600];
    char* text;
    FILE* f;

    failures = 0;
    if (tmp == NULL) {
        tmp = getenv("TMP");
    }
    if (tmp == NULL) {
        tmp = ".";
    }
    snprintf(base, sizeof(base), "%s\\fbk_crash_selftest_%lu", tmp, (unsigned long)GetCurrentProcessId());
    CreateDirectoryA(base, NULL);
    snprintf(primary, sizeof(primary), "%s\\primary", base);
    snprintf(fallback, sizeof(fallback), "%s\\fallback", base);
    snprintf(blocker, sizeof(blocker), "%s\\blocker", base);
    snprintf(under_blocker, sizeof(under_blocker), "%s\\blocker\\crash", base);

    printf("[selftest]   process error mode on entry: 0x%X\n", port_crash_error_mode());
    SetErrorMode(0); /* what something in the process did once (the flight recorder's first GPU pipeline): the flags are gone */
    check((port_crash_error_mode() & SEM_NOGPFAULTERRORBOX) == 0, "(the test cleared the error mode)");
    port_crash_frame_note(123, 4); /* the frame loop's note puts the flags back and records the game frame and scene for a report */
    check((port_crash_error_mode() & SEM_NOGPFAULTERRORBOX) != 0 && (port_crash_error_mode() & SEM_FAILCRITICALERRORS) != 0,
          "the Windows Error Reporting dialog is off for this process (SEM_NOGPFAULTERRORBOX | SEM_FAILCRITICALERRORS), and the frame loop puts it back when something clears it");
    check(port_crash_report_dir()[0] != '\0', "the settings menu has a folder to name (the crash folder)");

    port_crash_log_line("selftest log marker alpha");
    port_crash_logf("selftest log marker %d", 42);

    /* a report into the first folder */
    port_crash_set_dirs_for_test(primary, fallback);
    path1 = port_crash_write_test_report();
    snprintf(first, sizeof(first), "%s", path1);
    check(first[0] != '\0' && strstr(first, "\\primary\\crash-") != NULL && strstr(first, ".txt") != NULL, "the report goes to the first folder as crash-<date>-<time>.txt");
    text = read_all(first);
    check(text != NULL, "the report file exists and can be read");
    check(contains(text, "crash report") && contains(text, "Version:") && contains(text, "Time:"), "it has the header: title, version, time");
    check(contains(text, "0xC0000005") && contains(text, "access violation") && contains(text, "writing address 0x0000000000000010"),
          "it names the exception, its meaning and the address it touched");
    check(contains(text, "Game frame:   123, scene 4"), "it has the game frame and scene given by the frame loop");
    check(contains(text, "Phase:        running the game"), "it has the phase pc_main.c set (here: the game is running)");
    check(!contains(text, "Version:      unknown") || strcmp(PORT_SELFTEST_VERSION, "unknown") == 0,
          "it names the build from the start (the version is set before Aurora starts, not by the settings menu)");
    check(contains(text, "display.aspect=") && contains(text, "graphics.fps="), "it has the settings snapshot");
    check(contains(text, "Command line:") && contains(text, "Process:"), "it has the process and its command line");
    check(contains(text, "Thread:") && contains(text, "(the main thread)"), "it says which thread ran (the main thread here)");
    check(contains(text, "Stack (module+offset") && contains(text, "  #00 0x") && contains(text, ".exe+0x"), "it has the stack as module+offset");
    check(contains(text, "Stack with symbols"), "and the stack with symbols section (names need the PDB next to the executable)");
    check(contains(text, "selftest log marker alpha") && contains(text, "selftest log marker 42") && contains(text, "Recent log"),
          "it has the recent log lines, oldest first");
    if (text != NULL) {
        const char* a = strstr(text, "selftest log marker alpha");
        const char* b = strstr(text, "selftest log marker 42");

        check(a != NULL && b != NULL && a < b, "the log lines are in the order they were written");
        printf("[selftest]   symbols %s in this build\n", strstr(text, "port_crash_write_test_report+0x") != NULL ? "found" : "not found (no PDB next to the executable)");
    }
    check(contains(text, "Report saved as:"), "and the report ends with the path it was saved as");
    free(text);

    check(port_crash_test_unwind_null_call(),
          "a call through a null function pointer (RIP = 0) still gets a stack: the null frame, then the caller from the return address");

    /* two reports in the same second do not overwrite each other */
    path2 = port_crash_write_test_report();
    check(path2[0] != '\0' && strcmp(path2, first) != 0, "a second report gets another file name");

    /* the first folder cannot be written (a file is in the way): the fallback */
    f = fopen(blocker, "wb");
    if (f != NULL) {
        fputs("not a folder", f);
        fclose(f);
    }
    port_crash_set_dirs_for_test(under_blocker, fallback);
    path2 = port_crash_write_test_report();
    check(path2[0] != '\0' && strstr(path2, "\\fallback\\crash-") != NULL, "when the first folder cannot be written, the report goes to the next one");

    /* no folder at all: no crash, no file */
    port_crash_set_dirs_for_test(under_blocker, under_blocker);
    path2 = port_crash_write_test_report();
    check(path2[0] == '\0', "when no folder can be written the writer says so and carries on (stderr still has the text)");

    /* clean up */
    {
        WIN32_FIND_DATAA fd;
        char pat[440];
        HANDLE h;
        int d;
        const char* dirs[2] = { primary, fallback };

        for (d = 0; d < 2; d++) {
            snprintf(pat, sizeof(pat), "%s\\*.txt", dirs[d]);
            h = FindFirstFileA(pat, &fd);
            if (h != INVALID_HANDLE_VALUE) {
                do {
                    char one[600];

                    snprintf(one, sizeof(one), "%s\\%s", dirs[d], fd.cFileName);
                    DeleteFileA(one);
                } while (FindNextFileA(h, &fd));
                FindClose(h);
            }
            RemoveDirectoryA(dirs[d]);
        }
        DeleteFileA(blocker);
        RemoveDirectoryA(base);
    }
    port_crash_reset_dirs();
    port_crash_frame_note(-1, -1);
    return failures;
}

#else

int port_selftest_crash(void)
{
    return 0;
}

#endif
