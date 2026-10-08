/*
 * Crash reporter for the PC build (Windows only; a no-op elsewhere).
 *
 * The decomp is being run on a host for the first time, so early failures are mostly wild pointers in game
 * code. An unhandled exception prints the exception code, the faulting address (and, for an access
 * violation, the address it touched) and a symbolised stack walk from the executable's PDB, then exits with
 * status 3. Nothing is installed: DbgHelp ships with Windows, the PDB sits next to the executable.
 */
#include "crash_handler.h"

#include <stdio.h>

#ifdef _WIN32

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>

#include <windows.h>
#include <dbghelp.h>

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

/* The data symbol an address falls in (the exe's PDB names every global of the decomp): for an access violation
 * "address 0x7ff6... is lbl_800F157C+0x5a1e0" tells at once which table an index ran off. */
static void describe_address(void* addr)
{
    HANDLE process = GetCurrentProcess();
    char buffer[sizeof(SYMBOL_INFO) + 256];
    SYMBOL_INFO* sym = (SYMBOL_INFO*)buffer;
    DWORD64 disp = 0;

    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES);
    SymInitialize(process, NULL, TRUE);
    sym->SizeOfStruct = sizeof(SYMBOL_INFO);
    sym->MaxNameLen = 255;
    if (SymFromAddr(process, (DWORD64)(uintptr_t)addr, &disp, sym)) {
        fprintf(stderr, "  address %p is %s+0x%llx (symbol size 0x%lx)\n", addr, sym->Name, (unsigned long long)disp,
                (unsigned long)sym->Size);
    }
}

static LONG WINAPI crash_filter(EXCEPTION_POINTERS* info)
{
    const EXCEPTION_RECORD* rec = info->ExceptionRecord;

    fflush(stdout);
    fprintf(stderr, "\n*** CRASH: exception 0x%08lX at %p", (unsigned long)rec->ExceptionCode, rec->ExceptionAddress);
    if (rec->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && rec->NumberParameters >= 2) {
        fprintf(stderr, " (%s address %p)", rec->ExceptionInformation[0] == 0 ? "reading" :
                rec->ExceptionInformation[0] == 1 ? "writing" : "executing", (void*)rec->ExceptionInformation[1]);
    }
    fputc('\n', stderr);
    if (rec->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && rec->NumberParameters >= 2) {
        describe_address((void*)rec->ExceptionInformation[1]);
    }
    print_stack(*info->ContextRecord);
    ExitProcess(3);
    return EXCEPTION_EXECUTE_HANDLER;
}

/* abort() (Aurora's assertions, std::terminate, the log callback on a fatal message) ends in a fail-fast that no
 * exception filter sees; the SIGABRT handler runs first. */
static void abort_handler(int sig)
{
    CONTEXT ctx;

    (void)sig;
    fflush(stdout);
    fprintf(stderr, "\n*** ABORT\n");
    RtlCaptureContext(&ctx);
    print_stack(ctx);
    ExitProcess(3);
}

/* A CRT function called with an invalid argument (a NULL format string, a bad FILE*) fail-fasts without
 * an exception unless this handler is installed. */
static void invalid_parameter_handler(const wchar_t* expression, const wchar_t* function, const wchar_t* file,
                                      unsigned int line, uintptr_t reserved)
{
    CONTEXT ctx;

    (void)reserved;
    fflush(stdout);
    fprintf(stderr, "\n*** CRT INVALID PARAMETER in %ls (%ls:%u): %ls\n", function != NULL ? function : L"?",
            file != NULL ? file : L"?", line, expression != NULL ? expression : L"?");
    RtlCaptureContext(&ctx);
    print_stack(ctx);
    ExitProcess(3);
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
    fflush(stdout);
    fprintf(stderr, "\n*** STACK COOKIE CHECK FAILED: a function wrote past one of its locals; the culprit is the first frame below that is not __security_check_cookie\n");
    RtlCaptureContext(&ctx);
    print_stack(ctx);
    ExitProcess(3);
}
#endif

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

void port_install_crash_handler(void)
{
    SetUnhandledExceptionFilter(crash_filter);
    _set_invalid_parameter_handler(invalid_parameter_handler);
    signal(SIGABRT, abort_handler);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
}

#else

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

#endif
