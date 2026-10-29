#ifndef PORT_CRASH_HANDLER_H
#define PORT_CRASH_HANDLER_H

#ifdef __cplusplus
extern "C" {
#endif

/* Installs the crash reporter (Windows; no-op elsewhere): an unhandled-exception filter, abort(), CRT invalid parameters and /GS failures
 * write a report (exception, stack as module+offset and with symbols, game frame, settings, last log lines) to stderr and to
 * crash/crash-<date>-<time>.txt next to the executable (crash\ in the per-user folder, port_paths.h, when that one cannot be written; PORT_CRASH_DIR
 * overrides). Also turns off the Windows Error Reporting dialog for the process. port/docs/crash-reports.md. */
void port_install_crash_handler(void);

/* The folder crash reports go to (UTF-8, without a trailing separator; "" off Windows). For the Help tab. */
const char* port_crash_report_dir(void);

/* The version text that goes into a report (call once, after startup). */
void port_crash_set_version(const char* version);

/* What the program is doing during start-up and shutdown (a string literal; it goes into the report's "Phase" line). pc_main.c sets it
 * before each stage, so a report from inside Aurora's start-up says so even though the frame loop has not begun. */
void port_crash_set_phase(const char* phase);

/* Once per game frame, from the frame loop: the frame and scene numbers for a report, a refresh of the settings snapshot when a setting
 * changed, and the developer-only crash switch (PORT_CRASH_TEST=av|thread|abort|stack|crt|div[@frame]; crashes on purpose). */
void port_crash_frame_note(int frame, int scene);

/* A line for the report's "recent log" (the last 256 lines are kept in a static ring; thread safe). Aurora's log callback feeds it. */
void port_crash_log_line(const char* line);
void port_crash_logf(const char* fmt, ...);

/* Prints the symbolised stack of the calling thread to stderr (diagnostics; the PDB must be next to the executable). */
void port_print_stack(void);

/* Name of the function that contains `addr` (from the PDB; "?" when it is unknown or not on Windows), for diagnostics. */
void port_symbol_name(const void* addr, char* out, int outlen);

/* Return addresses of the calling thread's stack, innermost caller of the caller first (skips this function and the
 * one that called it). Returns how many were stored (0 elsewhere than Windows). Cheap enough for a per-draw check. */
int port_stack_addresses(void** out, int max);

/* ---- self test hooks (port_selftest_crash.c) -------------------------------------------------------------------------------------- */

/* The process error mode (SEM_*): the self test checks that the Windows Error Reporting dialog is off. */
unsigned port_crash_error_mode(void);
/* Replaces the folders a report is written to (the first one that works is used); port_crash_reset_dirs puts the real ones back. */
void port_crash_set_dirs_for_test(const char* primary, const char* fallback);
void port_crash_reset_dirs(void);
/* Writes a report exactly as the crash filter does (same folders, same writer, same text) for a made-up access violation, without ending
 * the process. Returns the UTF-8 path of the file written ("" if no folder could be written). */
const char* port_crash_write_test_report(void);
/* Runs the report's stack walker on a made-up call through a null function pointer (RIP = 0, the caller's return address on top of the
 * stack). Returns 1 when the walk lists the null frame and then the caller, as a real report would. */
int port_crash_test_unwind_null_call(void);

#ifdef __cplusplus
}
#endif

#endif
