/*
 * Crash reporter for the PC build (Windows; crash_handler_posix.c is the Linux one, a no-op elsewhere).
 *
 * The decomp is being run on a host for the first time, so early failures are mostly wild pointers in game
 * code. An unhandled exception, abort(), a CRT invalid-parameter call or a failed stack cookie writes a report: the
 * exception code, the faulting address (and, for an access violation, the address it touched), the stack as
 * module+offset and as symbols from the executable's PDB, the game frame and scene, the settings that matter, and the last
 * lines of the log. Then it exits with status 3. Nothing is installed: DbgHelp ships with Windows, the PDB sits next to
 * the executable.
 *
 * Where the report goes (port/docs/crash-reports.md): to stderr, and to a file `crash/crash-<date>-<time>.txt` next to the
 * executable (the executable is a GUI-subsystem program: started from Explorer, stderr goes nowhere). When the executable's folder
 * cannot be written, the file goes to crash\ in the per-user folder instead (port_paths.h). PORT_CRASH_DIR=<folder> overrides both
 * (developer and test use).
 *
 * The report writer runs inside an exception filter, possibly with the heap or the CRT locked by the crashed thread. So it
 * does not allocate and does not use CRT stdio: it formats into a static buffer and writes with WriteFile. The things that
 * need the heap (DbgHelp's symbol lookup) come last, after everything else is on disk, inside a __try, and a watchdog thread
 * ends the process if the report hangs.
 */
#include "crash_handler.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#ifdef _WIN32

#include <signal.h>
#include <stdlib.h>
#include <wchar.h>

#include <windows.h>
#include <dbghelp.h>

#include "port_paths.h"
#include "port_settings.h"

#define CRASH_LOG_LINES 256 /* a power of two */
#define CRASH_LOG_LEN 192
#define CRASH_MAX_FRAMES 48
#define CRASH_PATH_CHARS 520

/* ---- state, all static: nothing is allocated while crashing ------------------------------------------------------------------ */

static wchar_t g_dir_w[2][CRASH_PATH_CHARS]; /* candidate folders, tried in order */
static int g_dir_count;
static char g_dir_utf8[1024];                /* the first candidate, for the settings menu */
static char g_version[64] = "unknown";
static char g_info[2][768];                  /* settings snapshot, double buffered */
static volatile LONG g_info_idx;
static unsigned g_info_gen = ~0u;
static volatile LONG g_ctx_frame = -1;
static volatile LONG g_ctx_scene = -1;
static const char* volatile g_phase = "start-up, before the crash handler was told more"; /* port_crash_set_phase */
static DWORD g_main_tid;
static ULONGLONG g_start_tick;
static volatile LONG g_in_crash;
static volatile DWORD g_crash_tid;
static DWORD g_report_tid;                   /* the thread a report is about (the crashed one; the reporter itself may run on a helper thread) */
static HANDLE g_watchdog_event;
static char g_log[CRASH_LOG_LINES][CRASH_LOG_LEN];
static volatile LONG g_log_head;
static char g_last_report[1024];             /* path of the last report written, UTF-8 (the self test reads it) */
static const char* g_test_kind;
static int g_test_frame = 120;
static int g_quiet;                          /* the self test: do not echo the report to stderr */

/* ---- the output buffer: file + stderr, no CRT ---------------------------------------------------------------------------------- */

static struct {
    HANDLE file; /* INVALID_HANDLE_VALUE when there is none */
    HANDLE err;  /* stderr's handle, or INVALID_HANDLE_VALUE */
    size_t len;
    char buf[8192];
} g_out;

static void out_flush(void)
{
    DWORD wrote;

    if (g_out.len == 0) {
        return;
    }
    if (g_out.file != INVALID_HANDLE_VALUE) {
        WriteFile(g_out.file, g_out.buf, (DWORD)g_out.len, &wrote, NULL);
    }
    if (g_out.err != INVALID_HANDLE_VALUE) {
        WriteFile(g_out.err, g_out.buf, (DWORD)g_out.len, &wrote, NULL);
    }
    g_out.len = 0;
}

static void out_raw(const char* s, size_t n)
{
    while (n != 0) {
        size_t room = sizeof(g_out.buf) - g_out.len;
        size_t c = n < room ? n : room;

        memcpy(g_out.buf + g_out.len, s, c);
        g_out.len += c;
        s += c;
        n -= c;
        if (g_out.len == sizeof(g_out.buf)) {
            out_flush();
        }
    }
}

static void out_s(const char* s)
{
    out_raw(s, strlen(s));
}

static void out_hex(uint64_t v, int min_digits)
{
    char t[20];
    int n = 0, i;

    do {
        t[n++] = "0123456789ABCDEF"[v & 15];
        v >>= 4;
    } while (v != 0 || n < min_digits);
    out_raw("0x", 2);
    for (i = n - 1; i >= 0; i--) {
        out_raw(&t[i], 1);
    }
}

static void out_dec(int64_t v)
{
    char t[24];
    int n = 0, i;
    uint64_t u = v < 0 ? (uint64_t)0 - (uint64_t)v : (uint64_t)v;

    if (v < 0) {
        out_raw("-", 1);
    }
    do {
        t[n++] = (char)('0' + (int)(u % 10));
        u /= 10;
    } while (u != 0);
    for (i = n - 1; i >= 0; i--) {
        out_raw(&t[i], 1);
    }
}

static void out_dec2(unsigned v)
{
    char t[2] = { (char)('0' + (v / 10) % 10), (char)('0' + v % 10) };

    out_raw(t, 2);
}

/* A wide string as UTF-8 (a stack buffer, no allocation). */
static void out_wide(const wchar_t* w)
{
    char t[1024];
    int n = w != NULL ? WideCharToMultiByte(CP_UTF8, 0, w, -1, t, (int)sizeof(t), NULL, NULL) : 0;

    if (n > 1) {
        out_raw(t, (size_t)n - 1);
    } else {
        out_s("?");
    }
}

/* ---- the log ring ---------------------------------------------------------------------------------------------------------- */

void port_crash_log_line(const char* line)
{
    LONG n;
    char* slot;
    size_t i = 0;
    ULONGLONG ms;
    char stamp[24];
    int k = 0;

    if (line == NULL) {
        return;
    }
    n = InterlockedIncrement(&g_log_head) - 1;
    slot = g_log[(unsigned)n & (CRASH_LOG_LINES - 1)];
    ms = GetTickCount64() - g_start_tick;
    /* "[ss.mmm] " */
    {
        ULONGLONG s = ms / 1000;
        char d[20];
        int dn = 0;

        do {
            d[dn++] = (char)('0' + (int)(s % 10));
            s /= 10;
        } while (s != 0);
        stamp[k++] = '[';
        while (dn > 0 && k < 14) {
            stamp[k++] = d[--dn];
        }
        stamp[k++] = '.';
        stamp[k++] = (char)('0' + (int)((ms / 100) % 10));
        stamp[k++] = (char)('0' + (int)((ms / 10) % 10));
        stamp[k++] = (char)('0' + (int)(ms % 10));
        stamp[k++] = ']';
        stamp[k++] = ' ';
    }
    memcpy(slot, stamp, (size_t)k);
    i = (size_t)k;
    for (; *line != '\0' && i < CRASH_LOG_LEN - 1; line++) {
        char c = *line;

        if (c == '\r') {
            continue;
        }
        slot[i++] = (c == '\n' || c == '\t') ? ' ' : c;
    }
    while (i > (size_t)k && slot[i - 1] == ' ') {
        i--; /* a trailing newline */
    }
    slot[i] = '\0';
}

void port_crash_logf(const char* fmt, ...)
{
    char text[CRASH_LOG_LEN];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    port_crash_log_line(text);
}

/* ---- naming ---------------------------------------------------------------------------------------------------------------- */

static const char* exception_name(DWORD code)
{
    switch (code) {
    case EXCEPTION_ACCESS_VIOLATION: return "access violation";
    case EXCEPTION_IN_PAGE_ERROR: return "in-page error (a mapped file could not be read)";
    case EXCEPTION_STACK_OVERFLOW: return "stack overflow";
    case EXCEPTION_ILLEGAL_INSTRUCTION: return "illegal instruction";
    case EXCEPTION_PRIV_INSTRUCTION: return "privileged instruction";
    case EXCEPTION_INT_DIVIDE_BY_ZERO: return "integer divide by zero";
    case EXCEPTION_INT_OVERFLOW: return "integer overflow";
    case EXCEPTION_ARRAY_BOUNDS_EXCEEDED: return "array bounds exceeded";
    case EXCEPTION_DATATYPE_MISALIGNMENT: return "misaligned data access";
    case EXCEPTION_FLT_DIVIDE_BY_ZERO: return "floating point divide by zero";
    case EXCEPTION_FLT_INVALID_OPERATION: return "floating point invalid operation";
    case EXCEPTION_FLT_OVERFLOW: return "floating point overflow";
    case EXCEPTION_BREAKPOINT: return "breakpoint";
    case 0xC0000409u: return "fast fail (stack buffer overrun, or the runtime gave up)";
    case 0xC0000374u: return "heap corruption";
    case 0xE06D7363u: return "C++ exception that nothing caught";
    case 0xE0000001u: return "port self test (no real exception)";
    default: return "exception";
    }
}

/* "yugioh_fk.exe+0x1F2A0" for an address inside a module, or just the address. */
static void out_module_offset(uint64_t addr)
{
    HMODULE mod = NULL;
    wchar_t path[CRASH_PATH_CHARS];

    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)(uintptr_t)addr, &mod) &&
        mod != NULL && GetModuleFileNameW(mod, path, CRASH_PATH_CHARS) != 0) {
        const wchar_t* base = path;
        const wchar_t* p;

        for (p = path; *p != L'\0'; p++) {
            if (*p == L'\\' || *p == L'/') {
                base = p + 1;
            }
        }
        out_wide(base);
        out_s("+");
        out_hex(addr - (uint64_t)(uintptr_t)mod, 1);
    } else {
        out_s("(no module)");
    }
}

/* ---- the stack, without DbgHelp -------------------------------------------------------------------------------------------- */

static int unwind(const CONTEXT* start, void** out, int max)
{
    CONTEXT c = *start;
    int n = 0;

    __try {
        while (n < max) {
            DWORD64 pc = c.Rip;
            DWORD64 image_base = 0;
            PRUNTIME_FUNCTION fn;

            if (pc == 0 && n != 0) {
                break;
            }
            out[n++] = (void*)(uintptr_t)pc;
            /* No function entry: a leaf function, or (innermost frame only) a call through a null or stray function pointer,
             * where RIP is the bad target and the caller's return address is on top of the stack. Either way the next frame is
             * the return address at RSP, so a null call still shows who made it. */
            fn = pc != 0 ? RtlLookupFunctionEntry(pc, &image_base, NULL) : NULL;
            if (fn == NULL) {
                if (c.Rsp == 0) {
                    break;
                }
                c.Rip = *(const DWORD64*)(uintptr_t)c.Rsp;
                c.Rsp += 8;
            } else {
                PVOID handler_data = NULL;
                DWORD64 establisher = 0;

                RtlVirtualUnwind(UNW_FLAG_NHANDLER, image_base, pc, fn, &c, &handler_data, &establisher, NULL);
            }
            if (c.Rip == 0 || c.Rsp == 0) {
                break;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        /* the stack ended in unreadable memory: keep what was found */
    }
    return n;
}

/* ---- DbgHelp (allocates; used last) ----------------------------------------------------------------------------------------- */

static void symbolise(void* const* frames, int count, const EXCEPTION_RECORD* rec)
{
    HANDLE process = GetCurrentProcess();
    int i;

    __try {
        SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES);
        SymInitialize(process, NULL, TRUE);
        if (rec != NULL && rec->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && rec->NumberParameters >= 2) {
            char buffer[sizeof(SYMBOL_INFO) + 256];
            SYMBOL_INFO* sym = (SYMBOL_INFO*)buffer;
            DWORD64 disp = 0;

            memset(sym, 0, sizeof(*sym));
            sym->SizeOfStruct = sizeof(SYMBOL_INFO);
            sym->MaxNameLen = 255;
            /* The data symbol an address falls in (the exe's PDB names every global of the decomp): "address 0x7ff6... is
             * text_bank+0x5a1e0" tells at once which table an index ran off. */
            if (SymFromAddr(process, (DWORD64)rec->ExceptionInformation[1], &disp, sym)) {
                out_s("The address it touched is ");
                out_s(sym->Name);
                out_s("+");
                out_hex(disp, 1);
                out_s(" (symbol size ");
                out_hex(sym->Size, 1);
                out_s(")\n");
            }
        }
        out_s("Stack with symbols (from the PDB next to the executable):\n");
        for (i = 0; i < count; i++) {
            char buffer[sizeof(SYMBOL_INFO) + 256];
            SYMBOL_INFO* sym = (SYMBOL_INFO*)buffer;
            DWORD64 disp = 0;
            DWORD line_disp = 0;
            IMAGEHLP_LINE64 line;
            DWORD64 addr = (DWORD64)(uintptr_t)frames[i] - (i > 0 ? 1 : 0); /* a return address: look up the call, not the next instruction */

            memset(sym, 0, sizeof(*sym));
            sym->SizeOfStruct = sizeof(SYMBOL_INFO);
            sym->MaxNameLen = 255;
            memset(&line, 0, sizeof(line));
            line.SizeOfStruct = sizeof(line);
            out_s("  #");
            out_dec2((unsigned)i);
            out_s(" ");
            if (SymFromAddr(process, addr, &disp, sym)) {
                out_s(sym->Name);
                out_s("+");
                out_hex(disp, 1);
                if (SymGetLineFromAddr64(process, addr, &line_disp, &line)) {
                    out_s("  (");
                    out_s(line.FileName);
                    out_s(":");
                    out_dec((int64_t)line.LineNumber);
                    out_s(")");
                }
            } else {
                out_hex((uint64_t)(uintptr_t)frames[i], 16);
            }
            out_s("\n");
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_s("(the symbol lookup itself failed)\n");
    }
    out_flush();
}

/* ---- the report ------------------------------------------------------------------------------------------------------------- */

static void out_time(void)
{
    SYSTEMTIME st;

    GetLocalTime(&st);
    out_dec(st.wYear);
    out_s("-");
    out_dec2(st.wMonth);
    out_s("-");
    out_dec2(st.wDay);
    out_s(" ");
    out_dec2(st.wHour);
    out_s(":");
    out_dec2(st.wMinute);
    out_s(":");
    out_dec2(st.wSecond);
}

/* title: one line saying what happened. rec may be NULL (abort(), the CRT handlers). */
__declspec(noinline) static void write_report(const char* title, const EXCEPTION_RECORD* rec, const CONTEXT* ctx)
{
    void* frames[CRASH_MAX_FRAMES];
    int count, i;
    DWORD tid = g_report_tid != 0 ? g_report_tid : GetCurrentThreadId();
    wchar_t exe[CRASH_PATH_CHARS];
    LONG idx;

    out_s("Yu-Gi-Oh! The Falsebound Kingdom, PC port: crash report\n");
    out_s("Version:      ");
    out_s(g_version);
    out_s("\nTime:         ");
    out_time();
    out_s(" (local), ");
    out_dec((int64_t)((GetTickCount64() - g_start_tick) / 1000));
    out_s(" s after start\n");
    out_s("What:         ");
    out_s(title);
    out_s("\n");
    if (rec != NULL) {
        out_s("Exception:    ");
        out_hex(rec->ExceptionCode, 8);
        out_s(" (");
        out_s(exception_name(rec->ExceptionCode));
        out_s(") at ");
        out_hex((uint64_t)(uintptr_t)rec->ExceptionAddress, 16);
        out_s(" in ");
        out_module_offset((uint64_t)(uintptr_t)rec->ExceptionAddress);
        out_s("\n");
        if ((rec->ExceptionCode == EXCEPTION_ACCESS_VIOLATION || rec->ExceptionCode == EXCEPTION_IN_PAGE_ERROR) && rec->NumberParameters >= 2) {
            out_s("              ");
            out_s(rec->ExceptionInformation[0] == 0 ? "reading" : rec->ExceptionInformation[0] == 1 ? "writing" : "executing");
            out_s(" address ");
            out_hex((uint64_t)rec->ExceptionInformation[1], 16);
            out_s("\n");
        }
    }
    out_s("Thread:       ");
    out_dec((int64_t)tid);
    out_s(tid == g_main_tid ? " (the main thread)\n" : " (not the main thread: a worker, Aurora's render thread or a host thread)\n");
    out_s("Game frame:   ");
    out_dec((int64_t)g_ctx_frame);
    out_s(", scene ");
    out_dec((int64_t)g_ctx_scene);
    out_s("   (-1: the frame loop had not started)\n");
    out_s("Phase:        ");
    out_s(g_phase);
    out_s("\n");
    out_s("Process:      ");
    if (GetModuleFileNameW(NULL, exe, CRASH_PATH_CHARS) != 0) {
        out_wide(exe);
    }
    out_s(" (pid ");
    out_dec((int64_t)GetCurrentProcessId());
    out_s(")\nCommand line: ");
    out_wide(GetCommandLineW());
    out_s("\nSettings:     ");
    idx = g_info_idx;
    out_s(g_info[idx & 1][0] != '\0' ? g_info[idx & 1] : "(not recorded yet)");
    out_s("\n");
    if (ctx != NULL) {
        out_s("Registers:    RIP=");
        out_hex(ctx->Rip, 16);
        out_s(" RSP=");
        out_hex(ctx->Rsp, 16);
        out_s(" RBP=");
        out_hex(ctx->Rbp, 16);
        out_s("\n              RAX=");
        out_hex(ctx->Rax, 16);
        out_s(" RCX=");
        out_hex(ctx->Rcx, 16);
        out_s(" RDX=");
        out_hex(ctx->Rdx, 16);
        out_s(" R8=");
        out_hex(ctx->R8, 16);
        out_s(" R9=");
        out_hex(ctx->R9, 16);
        out_s("\n");
        count = unwind(ctx, frames, CRASH_MAX_FRAMES);
    } else {
        count = 0;
    }
    out_s("\nStack (module+offset, for use with the PDB of this build):\n");
    for (i = 0; i < count; i++) {
        out_s("  #");
        out_dec2((unsigned)i);
        out_s(" ");
        out_hex((uint64_t)(uintptr_t)frames[i], 16);
        out_s("  ");
        out_module_offset((uint64_t)(uintptr_t)frames[i]);
        out_s("\n");
    }
    /* The log ring, oldest line first. */
    {
        LONG head = g_log_head;
        LONG first = head > CRASH_LOG_LINES ? head - CRASH_LOG_LINES : 0;
        LONG n;

        out_s("\nRecent log (the last ");
        out_dec(head - first);
        out_s(" lines of Aurora's log and the port's own notes, oldest first; ordinary console output is not kept):\n");
        for (n = first; n < head; n++) {
            const char* line = g_log[(unsigned)n & (CRASH_LOG_LINES - 1)];

            out_s("  ");
            out_s(line);
            out_s("\n");
        }
    }
    out_s("\n");
    out_flush(); /* everything that needs no heap is out; the symbol lookup below may allocate */
    if (g_out.file != INVALID_HANDLE_VALUE) {
        FlushFileBuffers(g_out.file);
    }
    symbolise(frames, count, rec);
    if (g_out.file != INVALID_HANDLE_VALUE) {
        FlushFileBuffers(g_out.file);
    }
}

/* Opens crash-<date>-<time>.txt in the first candidate folder that works. The folder is created if it is missing (one level,
 * the parent is the executable's folder or the per-user folder, which exist). Returns INVALID_HANDLE_VALUE
 * when none works; g_last_report holds the UTF-8 path of the file otherwise. */
static HANDLE open_report_file(void)
{
    SYSTEMTIME st;
    int d, attempt;

    GetLocalTime(&st);
    for (d = 0; d < g_dir_count; d++) {
        wchar_t path[CRASH_PATH_CHARS + 64];
        size_t len = wcslen(g_dir_w[d]);

        if (len == 0 || len > CRASH_PATH_CHARS - 40) {
            continue;
        }
        CreateDirectoryW(g_dir_w[d], NULL); /* fine if it exists */
        for (attempt = 0; attempt < 10; attempt++) {
            wchar_t name[48];
            HANDLE h;

            if (attempt == 0) {
                wsprintfW(name, L"crash-%04d%02d%02d-%02d%02d%02d.txt", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
            } else {
                wsprintfW(name, L"crash-%04d%02d%02d-%02d%02d%02d-%d.txt", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
                          attempt + 1);
            }
            memcpy(path, g_dir_w[d], len * sizeof(wchar_t));
            path[len] = L'\\';
            lstrcpyW(path + len + 1, name);
            h = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
            if (h != INVALID_HANDLE_VALUE) {
                WideCharToMultiByte(CP_UTF8, 0, path, -1, g_last_report, (int)sizeof(g_last_report), NULL, NULL);
                return h;
            }
            if (GetLastError() != ERROR_FILE_EXISTS && GetLastError() != ERROR_ALREADY_EXISTS) {
                break; /* this folder cannot be written: the next candidate */
            }
        }
    }
    return INVALID_HANDLE_VALUE;
}

/* Starts the report (the file and stderr), writes it, closes the file. The common path of the filter, abort(), the CRT handler
 * and the self test. */
__declspec(noinline) static void run_report(const char* title, const EXCEPTION_RECORD* rec, const CONTEXT* ctx)
{
    g_last_report[0] = '\0';
    g_out.len = 0;
    g_out.file = open_report_file();
    g_out.err = GetStdHandle(STD_ERROR_HANDLE);
    if (g_out.err == NULL) {
        g_out.err = INVALID_HANDLE_VALUE;
    }
    if (g_quiet || (g_out.err != INVALID_HANDLE_VALUE && GetFileType(g_out.err) == FILE_TYPE_UNKNOWN)) {
        g_out.err = INVALID_HANDLE_VALUE;
    }
    write_report(title, rec, ctx);
    if (g_out.file != INVALID_HANDLE_VALUE) {
        out_s("Report saved as: ");
        out_s(g_last_report);
        out_s("\n");
        out_flush();
        CloseHandle(g_out.file);
        g_out.file = INVALID_HANDLE_VALUE;
    } else {
        out_s("(no crash folder could be written; this report went to stderr only)\n");
        out_flush();
    }
}

/* ---- what happens at a crash -------------------------------------------------------------------------------------------------- */

typedef struct ReportJob {
    const char* title;
    const EXCEPTION_RECORD* rec;
    const CONTEXT* ctx;
} ReportJob;

static DWORD WINAPI report_thread(LPVOID p)
{
    const ReportJob* job = (const ReportJob*)p;

    run_report(job->title, job->rec, job->ctx);
    return 0;
}

/* Called once by whichever thread crashes first. A second thread that crashes at the same time waits for the exit; a crash inside
 * the reporter itself (same thread) ends the process at once. */
static void crash_now(const char* title, const EXCEPTION_RECORD* rec, const CONTEXT* ctx, int on_new_stack)
{
    DWORD tid = GetCurrentThreadId();

    if (InterlockedCompareExchange(&g_in_crash, 1, 0) != 0) {
        if (g_crash_tid == tid) {
            ExitProcess(3); /* the reporter crashed: whatever is on disk stays */
        }
        Sleep(INFINITE);
    }
    g_crash_tid = tid;
    g_report_tid = tid;
    if (g_watchdog_event != NULL) {
        SetEvent(g_watchdog_event);
    }
    if (on_new_stack) { /* a stack overflow: there is no room left on this thread's stack */
        ReportJob job = { title, rec, ctx };
        HANDLE t = CreateThread(NULL, 1 << 20, report_thread, &job, 0, NULL);

        if (t != NULL) {
            g_crash_tid = 0; /* the helper thread is allowed to report */
            WaitForSingleObject(t, 60000);
            ExitProcess(3);
        }
    }
    run_report(title, rec, ctx);
    ExitProcess(3);
}

static LONG WINAPI crash_filter(EXCEPTION_POINTERS* info)
{
    const EXCEPTION_RECORD* rec = info->ExceptionRecord;

    crash_now("unhandled exception", rec, info->ContextRecord, rec->ExceptionCode == EXCEPTION_STACK_OVERFLOW);
    return EXCEPTION_EXECUTE_HANDLER;
}

/* abort() (Aurora's assertions, std::terminate, the log callback on a fatal message) ends in a fail-fast that no
 * exception filter sees; the SIGABRT handler runs first. */
static void abort_handler(int sig)
{
    CONTEXT ctx;

    (void)sig;
    RtlCaptureContext(&ctx);
    crash_now("abort() was called (the log above usually says why: a FATAL line of Aurora, an assertion, std::terminate)", NULL, &ctx, 0);
}

/* A CRT function called with an invalid argument (a NULL format string, a bad FILE*) fail-fasts without
 * an exception unless this handler is installed. */
static void invalid_parameter_handler(const wchar_t* expression, const wchar_t* function, const wchar_t* file, unsigned int line, uintptr_t reserved)
{
    CONTEXT ctx;
    char title[512];

    (void)reserved;
    {
        char fn[128] = "?", ex[160] = "?", fl[128] = "?";

        if (function != NULL) {
            WideCharToMultiByte(CP_UTF8, 0, function, -1, fn, (int)sizeof(fn), NULL, NULL);
        }
        if (expression != NULL) {
            WideCharToMultiByte(CP_UTF8, 0, expression, -1, ex, (int)sizeof(ex), NULL, NULL);
        }
        if (file != NULL) {
            WideCharToMultiByte(CP_UTF8, 0, file, -1, fl, (int)sizeof(fl), NULL, NULL);
        }
        snprintf(title, sizeof(title), "CRT invalid parameter in %s (%s:%u): %s", fn, fl, line, ex);
    }
    RtlCaptureContext(&ctx);
    crash_now(title, NULL, &ctx, 0);
}

/* /GS: a function whose stack cookie changed (an overrun of one of its locals) fail-fasts from __report_gsfailure
 * without any exception or signal, so nothing above reports it. Defining the CRT's reporting function here (the
 * linker takes this object's definition before the library's) names the function that is returning: it is the
 * first frame above this one that is not __security_check_cookie. Stack overruns are real bugs of the 64-bit
 * port (a struct that the original sized for 32-bit pointers), so the message says so. */
#ifdef _MSC_VER
void __cdecl __report_gsfailure(uintptr_t stack_cookie)
{
    CONTEXT ctx;

    (void)stack_cookie;
    RtlCaptureContext(&ctx);
    crash_now("STACK COOKIE CHECK FAILED: a function wrote past one of its locals; the culprit is the first frame below that is not "
              "__security_check_cookie",
              NULL, &ctx, 0);
}
#endif

/* Ends the process if the report hangs (the crashed thread held the heap or the loader lock). */
static DWORD WINAPI watchdog_main(LPVOID unused)
{
    (void)unused;
    if (WaitForSingleObject(g_watchdog_event, INFINITE) == WAIT_OBJECT_0) {
        Sleep(20000);
        TerminateProcess(GetCurrentProcess(), 3);
    }
    return 0;
}

/* ---- the folders --------------------------------------------------------------------------------------------------------------- */

static void strip_file_name(wchar_t* path)
{
    wchar_t* last = path;
    wchar_t* p;

    for (p = path; *p != L'\0'; p++) {
        if (*p == L'\\' || *p == L'/') {
            last = p;
        }
    }
    *last = L'\0';
}

/* Can a file be created in this folder? (A temporary file that deletes itself on close; nothing is left behind.) */
static int folder_writable(const wchar_t* dir)
{
    wchar_t probe[CRASH_PATH_CHARS + 32];
    HANDLE h;

    if (wcslen(dir) > CRASH_PATH_CHARS - 40) {
        return 0;
    }
    lstrcpyW(probe, dir);
    lstrcatW(probe, L"\\yugioh_fk_write_test.tmp");
    h = CreateFileW(probe, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        return 0;
    }
    CloseHandle(h);
    return 1;
}

static void set_dirs(void)
{
    wchar_t env[CRASH_PATH_CHARS];
    wchar_t exe[CRASH_PATH_CHARS];

    g_dir_count = 0;
    if (GetEnvironmentVariableW(L"PORT_CRASH_DIR", env, CRASH_PATH_CHARS) != 0 && env[0] != L'\0') {
        lstrcpyW(g_dir_w[g_dir_count++], env); /* developer and test override: nothing else is tried */
    } else {
        if (GetModuleFileNameW(NULL, exe, CRASH_PATH_CHARS) != 0) {
            strip_file_name(exe);
            if (folder_writable(exe)) {
                lstrcpyW(g_dir_w[g_dir_count], exe);
                lstrcatW(g_dir_w[g_dir_count], L"\\crash");
                g_dir_count++;
            }
        }
        {
            /* the per-user folder of the game (port_paths.h: Aurora's folder, where the memory card is; SDL creates it), so that every
             * per-user file is in one place (release blocker R7; until 2026-10-29 this was %LOCALAPPDATA%\yugioh_fk\crash) */
            const char* user = port_paths_user_dir();
            wchar_t base[CRASH_PATH_CHARS];

            if (user[0] != '\0' && MultiByteToWideChar(CP_UTF8, 0, user, -1, base, CRASH_PATH_CHARS - 8) != 0) {
                size_t n = wcslen(base);

                while (n > 0 && (base[n - 1] == L'\\' || base[n - 1] == L'/')) {
                    base[--n] = L'\0';
                }
                lstrcpyW(g_dir_w[g_dir_count], base);
                lstrcatW(g_dir_w[g_dir_count], L"\\crash");
                g_dir_count++;
            } else if (GetEnvironmentVariableW(L"LOCALAPPDATA", env, CRASH_PATH_CHARS) != 0 && env[0] != L'\0') {
                lstrcpyW(base, env);
                lstrcatW(base, L"\\yugioh_fk");
                CreateDirectoryW(base, NULL); /* the crash folder itself is made when a report is written */
                lstrcpyW(g_dir_w[g_dir_count], base);
                lstrcatW(g_dir_w[g_dir_count], L"\\crash");
                g_dir_count++;
            }
        }
    }
    g_dir_utf8[0] = '\0';
    if (g_dir_count > 0) {
        WideCharToMultiByte(CP_UTF8, 0, g_dir_w[0], -1, g_dir_utf8, (int)sizeof(g_dir_utf8), NULL, NULL);
    }
}

/* ---- API ------------------------------------------------------------------------------------------------------------------------ */

#define ERROR_MODE_FLAGS (SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX)

/* No Windows Error Reporting dialog, ever (it could appear on any monitor, and a player cannot do anything with it): a process that dies
 * is simply gone. Our own filter writes the report first; this covers the paths that bypass it (a fail-fast from the CRT or a library, a
 * crash inside the filter). Something in the process changes the error mode at run time: the self test found SEM_NOGPFAULTERRORBOX
 * gone (mode 0x8001) after the flight recorder created its first GPU pipeline; the cause is not pinned down (code that loads a
 * GPU driver module sets and restores the mode, and does so from several threads). So the frame loop puts the flags back
 * (port_crash_frame_note), at the cost of one query per game tick. */
static void ensure_error_mode(void)
{
    UINT mode = GetErrorMode();

    if ((mode & ERROR_MODE_FLAGS) != ERROR_MODE_FLAGS) {
        SetErrorMode(mode | ERROR_MODE_FLAGS);
    }
}

void port_install_crash_handler(void)
{
    g_start_tick = GetTickCount64();
    g_main_tid = GetCurrentThreadId();
    ensure_error_mode();
    set_dirs();
    g_watchdog_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (g_watchdog_event != NULL) {
        HANDLE t = CreateThread(NULL, 64 * 1024, watchdog_main, NULL, 0, NULL);

        if (t != NULL) {
            CloseHandle(t);
        }
    }
    SetUnhandledExceptionFilter(crash_filter);
    _set_invalid_parameter_handler(invalid_parameter_handler);
    signal(SIGABRT, abort_handler);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    {
        const char* kind = getenv("PORT_CRASH_TEST");

        if (kind != NULL && kind[0] != '\0') {
            const char* at = strchr(kind, '@');

            g_test_kind = kind;
            if (at != NULL) {
                g_test_frame = atoi(at + 1);
            }
        }
    }
}

const char* port_crash_report_dir(void)
{
    return g_dir_utf8;
}

void port_crash_set_version(const char* version)
{
    if (version != NULL) {
        snprintf(g_version, sizeof(g_version), "%s", version);
    }
}

void port_crash_set_phase(const char* phase)
{
    if (phase != NULL) {
        g_phase = phase;
    }
}

static void add_setting(char* buf, size_t size, const char* key)
{
    const PortSettingDef* d = port_settings_find(key);
    size_t len = strlen(buf);
    const char* text = NULL;
    char num[48];

    if (d == NULL || len + 2 >= size) {
        return;
    }
    switch (d->kind) {
    case PORT_SETTING_FLOAT:
        snprintf(num, sizeof(num), "%g", (double)port_settings_get_float(key));
        text = num;
        break;
    case PORT_SETTING_ENUM:
        text = port_settings_get_enum_name(key);
        break;
    case PORT_SETTING_STRING:
        text = port_settings_get_string(key);
        break;
    default:
        snprintf(num, sizeof(num), "%d", port_settings_get_int(key));
        text = num;
        break;
    }
    snprintf(buf + len, size - len, "%s%s=%s", len != 0 ? " " : "", key, text != NULL ? text : "?");
}

static void refresh_info(void)
{
    static const char* const keys[] = { "display.aspect", "display.hud_anchor", "display.fullscreen", "graphics.resolution", "graphics.msaa",
                                        "graphics.fps",   "graphics.interpolation", "graphics.vsync", "effects.mode", "mods.enabled",
                                        "mouse.enabled",  "audio.mute",          "graphics.backend" };
    LONG next = (g_info_idx + 1) & 1;
    size_t i;

    g_info[next][0] = '\0';
    for (i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
        add_setting(g_info[next], sizeof(g_info[next]), keys[i]);
    }
    InterlockedExchange(&g_info_idx, next);
}

static void run_test_crash(const char* kind);

void port_crash_frame_note(int frame, int scene)
{
    unsigned gen;

    ensure_error_mode();
    InterlockedExchange(&g_ctx_frame, frame);
    InterlockedExchange(&g_ctx_scene, scene);
    gen = port_settings_generation();
    if (gen != g_info_gen) {
        g_info_gen = gen;
        refresh_info();
    }
    if (g_test_kind != NULL && frame >= g_test_frame) {
        const char* kind = g_test_kind;

        g_test_kind = NULL;
        run_test_crash(kind);
    }
}

/* ---- PORT_CRASH_TEST (developer only) -------------------------------------------------------------------------------------------- */

static volatile int g_sink;

static DWORD WINAPI crash_thread(LPVOID unused)
{
    (void)unused;
    *(volatile int*)0 = 1;
    return 0;
}

static int recurse(int depth)
{
    volatile char pad[512];

    pad[0] = (char)depth;
    g_sink += pad[0];
    return recurse(depth + 1) + pad[0];
}

static void run_test_crash(const char* kind)
{
    port_crash_logf("PORT_CRASH_TEST=%s: crashing on purpose at game frame %ld", kind, (long)g_ctx_frame);
    if (strncmp(kind, "av", 2) == 0) {
        *(volatile int*)0 = 1;
    } else if (strncmp(kind, "thread", 6) == 0) {
        HANDLE t = CreateThread(NULL, 0, crash_thread, NULL, 0, NULL);

        if (t != NULL) {
            WaitForSingleObject(t, INFINITE);
        }
    } else if (strncmp(kind, "abort", 5) == 0) {
        abort();
    } else if (strncmp(kind, "stack", 5) == 0) {
        g_sink = recurse(0);
    } else if (strncmp(kind, "crt", 3) == 0) {
        char* volatile fmt = NULL;

        printf(fmt);
    } else if (strncmp(kind, "null", 4) == 0) {
        void (*volatile fn)(void) = NULL; /* a call through a null function pointer: RIP = 0, as in the Vulkan start-up crash */

        fn();
    } else if (strncmp(kind, "div", 3) == 0) {
        volatile int num = 100; /* a constant numerator would let the compiler turn the division into a compare */
        volatile int zero = 0;

        g_sink = num / zero;
    } else {
        fprintf(stderr, "PORT_CRASH_TEST: unknown kind '%s' (av, null, thread, abort, stack, crt, div; optionally @<frame>)\n", kind);
    }
}

/* ---- self test hooks ------------------------------------------------------------------------------------------------------------- */

unsigned port_crash_error_mode(void)
{
    return (unsigned)GetErrorMode();
}

void port_crash_set_dirs_for_test(const char* primary, const char* fallback)
{
    int n = 0;

    memset(g_dir_w, 0, sizeof(g_dir_w));
    g_quiet = 1;
    if (primary != NULL && primary[0] != '\0' && MultiByteToWideChar(CP_UTF8, 0, primary, -1, g_dir_w[n], CRASH_PATH_CHARS) > 0) {
        n++;
    }
    if (fallback != NULL && fallback[0] != '\0' && MultiByteToWideChar(CP_UTF8, 0, fallback, -1, g_dir_w[n], CRASH_PATH_CHARS) > 0) {
        n++;
    }
    g_dir_count = n;
}

void port_crash_reset_dirs(void)
{
    g_quiet = 0;
    set_dirs();
}

/* The report as the filter writes it (file in the first folder that works, stderr, the same text), but for a made-up exception and
 * without ending the process. Returns the UTF-8 path of the file, or "" when no folder could be written. */
const char* port_crash_write_test_report(void)
{
    EXCEPTION_RECORD rec;
    CONTEXT ctx;

    memset(&rec, 0, sizeof(rec));
    rec.ExceptionCode = EXCEPTION_ACCESS_VIOLATION;
    rec.ExceptionAddress = (PVOID)(uintptr_t)&port_crash_write_test_report;
    rec.NumberParameters = 2;
    rec.ExceptionInformation[0] = 1;
    rec.ExceptionInformation[1] = 0x10;
    RtlCaptureContext(&ctx);
    g_report_tid = 0;
    run_report("self test report (nothing crashed)", &rec, &ctx);
    return g_last_report;
}

__declspec(noinline) int port_crash_test_unwind_null_call(void)
{
    CONTEXT ctx;
    DWORD64 fake_stack[8];
    void* frames[8];
    DWORD64 ret;
    int n;

    RtlCaptureContext(&ctx);
    ret = ctx.Rip;               /* an address inside this function: the "caller" of the null pointer */
    memset(fake_stack, 0, sizeof(fake_stack));
    fake_stack[0] = ret;         /* what a `call` through the null pointer pushed */
    ctx.Rip = 0;
    ctx.Rsp = (DWORD64)(uintptr_t)&fake_stack[0];
    n = unwind(&ctx, frames, 8);
    return n >= 2 && frames[0] == NULL && (DWORD64)(uintptr_t)frames[1] == ret;
}

/* ---- diagnostics used elsewhere ------------------------------------------------------------------------------------------------ */

static void print_stack(CONTEXT ctx)
{
    HANDLE process = GetCurrentProcess();
    HANDLE thread = GetCurrentThread();
    STACKFRAME64 frame = { 0 };
    int depth;

    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES);
    SymInitialize(process, NULL, TRUE);

    frame.AddrPC.Offset = ctx.Rip;
    frame.AddrPC.Mode = AddrModeFlat;
    frame.AddrFrame.Offset = ctx.Rbp;
    frame.AddrFrame.Mode = AddrModeFlat;
    frame.AddrStack.Offset = ctx.Rsp;
    frame.AddrStack.Mode = AddrModeFlat;

    for (depth = 0; depth < 48; depth++) {
        char buffer[sizeof(SYMBOL_INFO) + 256];
        SYMBOL_INFO* sym = (SYMBOL_INFO*)buffer;
        DWORD64 disp = 0;
        DWORD line_disp = 0;
        IMAGEHLP_LINE64 line = { sizeof(line) };

        if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, process, thread, &frame, &ctx, NULL, SymFunctionTableAccess64,
                         SymGetModuleBase64, NULL) ||
            frame.AddrPC.Offset == 0) {
            break;
        }
        sym->SizeOfStruct = sizeof(SYMBOL_INFO);
        sym->MaxNameLen = 255;
        if (SymFromAddr(process, frame.AddrPC.Offset, &disp, sym)) {
            if (SymGetLineFromAddr64(process, frame.AddrPC.Offset, &line_disp, &line)) {
                fprintf(stderr, "  #%02d %s+0x%llx  (%s:%lu)\n", depth, sym->Name, (unsigned long long)disp, line.FileName,
                        (unsigned long)line.LineNumber);
            } else {
                fprintf(stderr, "  #%02d %s+0x%llx\n", depth, sym->Name, (unsigned long long)disp);
            }
        } else {
            fprintf(stderr, "  #%02d 0x%llx\n", depth, (unsigned long long)frame.AddrPC.Offset);
        }
    }
    fflush(stderr);
}

void port_print_stack(void)
{
    CONTEXT ctx;

    RtlCaptureContext(&ctx);
    print_stack(ctx);
}

void port_symbol_name(const void* addr, char* out, int outlen)
{
    HANDLE process = GetCurrentProcess();
    char buffer[sizeof(SYMBOL_INFO) + 256];
    SYMBOL_INFO* sym = (SYMBOL_INFO*)buffer;
    DWORD64 disp = 0;
    static int initialised;

    if (!initialised) {
        SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
        SymInitialize(process, NULL, TRUE);
        initialised = 1;
    }
    sym->SizeOfStruct = sizeof(SYMBOL_INFO);
    sym->MaxNameLen = 255;
    if (SymFromAddr(process, (DWORD64)(uintptr_t)addr, &disp, sym)) {
        snprintf(out, (size_t)outlen, "%s+0x%llx", sym->Name, (unsigned long long)disp);
    } else {
        snprintf(out, (size_t)outlen, "?");
    }
}

int port_stack_addresses(void** out, int max)
{
    void* frames[32];
    int n, i;

    if (max > 28) {
        max = 28;
    }
    n = (int)RtlCaptureStackBackTrace(2, (DWORD)max, frames, NULL);
    for (i = 0; i < n; i++) {
        out[i] = frames[i];
    }
    return n;
}

#elif !defined(__linux__) /* Linux: crash_handler_posix.c */

void port_install_crash_handler(void) {}
void port_print_stack(void) {}
void port_symbol_name(const void* addr, char* out, int outlen)
{
    (void)addr;
    snprintf(out, (size_t)outlen, "?");
}
int port_stack_addresses(void** out, int max)
{
    (void)out;
    (void)max;
    return 0;
}
void port_crash_log_line(const char* line) { (void)line; }
void port_crash_logf(const char* fmt, ...) { (void)fmt; }
const char* port_crash_report_dir(void) { return ""; }
void port_crash_set_version(const char* version) { (void)version; }
void port_crash_set_phase(const char* phase) { (void)phase; }
void port_crash_frame_note(int frame, int scene) { (void)frame; (void)scene; }
unsigned port_crash_error_mode(void) { return 0; }
void port_crash_set_dirs_for_test(const char* primary, const char* fallback) { (void)primary; (void)fallback; }
void port_crash_reset_dirs(void) {}
const char* port_crash_write_test_report(void) { return ""; }
int port_crash_test_unwind_null_call(void) { return 1; }

#endif
