/*
 * Dolphin OS symbols that Aurora declares but does not define (link bring-up).
 *
 * Real: OSReport, OSPanic, the interrupt calls, OSGetSoundMode/OSSetSoundMode, OSGetResetSwitchState.
 * Minimal, marked TODO(port-runtime): the thread calls, OSResetSystem, OSLink/OSUnlink.
 *
 * Aurora declares OSReport/OSPanic weak and expects the game to supply them.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#include <dolphin/os.h>

/* ---- reporting ------------------------------------------------------------ */

void OSVReport(const char* msg, va_list list)
{
    vprintf(msg, list);
    fflush(stdout);
}

void OSReport(const char* msg, ...)
{
    va_list args;

    va_start(args, msg);
    OSVReport(msg, args);
    va_end(args);
}

void OSPanic(const char* file, int line, const char* msg, ...)
{
    va_list args;

    fflush(stdout);
    fprintf(stderr, "PANIC in \"%s\" on line %d.\n", file, line);
    va_start(args, msg);
    vfprintf(stderr, msg, args);
    va_end(args);
    fputc('\n', stderr);
    fflush(stderr);
    abort();
}

/* ---- interrupts ----------------------------------------------------------- */

/*
 * The port has no interrupt context to mask: retrace callbacks and DVD/AI completions run on the
 * thread that polls for them (see sdk_vi.c). The calls keep the SDK's contract, which the game
 * relies on for nesting: each one returns the previous state and Restore puts a saved state back.
 */
static BOOL interrupts_enabled = TRUE;

BOOL OSDisableInterrupts(void)
{
    BOOL old = interrupts_enabled;

    interrupts_enabled = FALSE;
    return old;
}

/* The console takes a pending interrupt the moment interrupts are enabled again. The only one the port models is the
 * AX frame, and only where code is known to wait for it inside a loop that has no call in it (the sound driver's shutdown,
 * snd_host.cpp); everywhere else AX frames run from VIWaitForRetrace. */
extern void port_snd_interrupts_enabled(void);

BOOL OSEnableInterrupts(void)
{
    BOOL old = interrupts_enabled;

    interrupts_enabled = TRUE;
    if (!old) {
        port_snd_interrupts_enabled();
    }
    return old;
}

BOOL OSRestoreInterrupts(BOOL level)
{
    BOOL old = interrupts_enabled;

    interrupts_enabled = level;
    if (level && !old) {
        port_snd_interrupts_enabled();
    }
    return old;
}

/* ---- threads --------------------------------------------------------------- */

/*
 * TODO(port-runtime): the game starts two worker threads and never runs anything else in parallel.
 * dvd_file.c (priority 8, entry fn_8009230C) loops "service the DVD queue; OSSuspendThread(self) when
 * it is empty", and the main loop wakes it with OSResumeThread; thp.c (priority 9, entry fn_800CC614)
 * is the movie decode thread. These stubs only keep the bookkeeping the callers read (suspend count,
 * current thread); no thread ever runs, so DVD reads queued through dvd_file.c never complete until
 * the host replacement of that unit (or a real thread here) exists.
 */
static OSThread main_thread;

BOOL OSCreateThread(OSThread* thread, void* (*func)(void*), void* param, void* stack, u32 stackSize,
                    OSPriority priority, u16 attr)
{
    (void)func;
    (void)param;
    thread->state = OS_THREAD_STATE_READY;
    thread->attr = attr;
    thread->suspend = 1; /* created suspended, as in the SDK */
    thread->priority = priority;
    thread->base = priority;
    thread->val = NULL;
    thread->stackBase = (u8*)stack;
    thread->stackEnd = (u8*)stack - stackSize;
    return TRUE;
}

s32 OSSuspendThread(OSThread* thread)
{
    return thread->suspend++;
}

s32 OSResumeThread(OSThread* thread)
{
    s32 old = thread->suspend;

    if (old > 0) {
        thread->suspend = old - 1;
    }
    return old;
}

OSThread* OSGetCurrentThread(void)
{
    return &main_thread;
}

void OSCancelThread(OSThread* thread)
{
    thread->state = OS_THREAD_STATE_MORIBUND;
}

/* ---- reset ------------------------------------------------------------------ */

BOOL OSGetResetSwitchState(void)
{
    return FALSE;
}

/*
 * TODO(port-runtime): main.c calls this for a soft reset (the reset button with no memory card write
 * pending, or a missing disc) and expects the console to restart the game or return to the menu.
 * The port quits; a restart path would re-run the game's init instead.
 */
void OSResetSystem(int reset, u32 resetCode, BOOL forceMenu)
{
    (void)reset;
    (void)resetCode;
    (void)forceMenu;
    fflush(stdout);
    exit(0);
}

/* ---- sound mode (NVRAM setting) ------------------------------------------- */

/* 0 = mono, 1 = stereo; the sound driver reads it at start-up and sets it from its own option. */
static u32 sound_mode = 1;

u32 OSGetSoundMode(void)
{
    return sound_mode;
}

void OSSetSoundMode(u32 mode)
{
    sound_mode = mode;
}

/* ---- REL modules ------------------------------------------------------------ */

/*
 * TODO(port-runtime): effect_module.c loads an effect REL module with the DVD loader, calls OSLink and
 * then runs the module's prolog/epilog through the OSModuleInfo it linked. The module code is PowerPC
 * and cannot run here: the port's effect loader replaces that unit's behaviour (a module is reported
 * finished at once), so OSLink must never be reached with a real module. It reports failure.
 */
BOOL OSLink(OSModuleInfo* newModule, void* bss)
{
    (void)newModule;
    (void)bss;
    return FALSE;
}

BOOL OSUnlink(OSModuleInfo* oldModule)
{
    (void)oldModule;
    return TRUE;
}
