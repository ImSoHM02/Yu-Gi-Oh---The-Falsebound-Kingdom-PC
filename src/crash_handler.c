/*
 * Crash reporter for the PC build (Windows only; a no-op elsewhere).
 *
 * The decomp is being run on a host for the first time, so early failures are mostly wild pointers in game
 * code. An unhandled exception prints the exception code, the faulting address (and, for an access
 * violation, the address it touched) and a symbolised stack walk from the executable's PDB, then exits with
 * status 3. Nothing is installed: DbgHelp ships with Windows, the PDB sits next to the executable.
 */
#include "crash_handler.h"

#ifdef _WIN32

#include <stdio.h>
#include <stdlib.h>

#include <windows.h>
#include <dbghelp.h>

static LONG WINAPI crash_filter(EXCEPTION_POINTERS* info)
{
    HANDLE process = GetCurrentProcess();
    HANDLE thread = GetCurrentThread();
    CONTEXT ctx = *info->ContextRecord;
    STACKFRAME64 frame = { 0 };
    const EXCEPTION_RECORD* rec = info->ExceptionRecord;
    int depth;

    fflush(stdout);
    fprintf(stderr, "\n*** CRASH: exception 0x%08lX at %p", (unsigned long)rec->ExceptionCode, rec->ExceptionAddress);
    if (rec->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && rec->NumberParameters >= 2) {
        fprintf(stderr, " (%s address %p)", rec->ExceptionInformation[0] == 0 ? "reading" :
                rec->ExceptionInformation[0] == 1 ? "writing" : "executing", (void*)rec->ExceptionInformation[1]);
    }
    fputc('\n', stderr);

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
    ExitProcess(3);
    return EXCEPTION_EXECUTE_HANDLER;
}

void port_install_crash_handler(void)
{
    SetUnhandledExceptionFilter(crash_filter);
}

#else

void port_install_crash_handler(void) {}

#endif
