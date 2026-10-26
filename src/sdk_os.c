/*
 * Dolphin OS symbols that Aurora declares but does not define (link bring-up).
 *
 * Real: OSReport, OSPanic, the interrupt calls, OSGetSoundMode/OSSetSoundMode, OSGetResetSwitchState, and the
 * movie player's thread (run to its next self-suspend on the main thread, see "threads" below).
 * Minimal, marked TODO(port-runtime): the other thread calls, OSResetSystem, OSLink/OSUnlink.
 *
 * Aurora declares OSReport/OSPanic weak and expects the game to supply them.
 */
#include <setjmp.h>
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
 * The game starts two worker threads and never runs anything else in parallel.
 * dvd_file.c (priority 8, entry dvd_loader_thread) loops "service the DVD queue; OSSuspendThread(self) when
 * it is empty", and the main loop wakes it with OSResumeThread; thp.c (priority 9, entry movie_thread_main)
 * is the movie player thread (a state machine: each wake does one step, then suspends itself).
 *
 * The functions keep the bookkeeping the callers read (suspend count, current thread). The DVD loader's
 * thread never runs: dvd_host.c replaces its work (port_dvd_pump). A thread whose entry was registered
 * with port_os_register_host_thread_entry() does run, on the main thread and only where the port says so
 * (port_os_run_threads, called from the DVD pump and so once per game frame and after every request): when
 * it has been resumed (suspend count 0) its entry function is called, and its own OSSuspendThread ends
 * that run by jumping back to the scheduler. That is the whole of its life on the console as well: the
 * movie thread has no state on its stack between two wakes (it restarts its loop at the top), so running
 * it from the top at every wake is the same thing. It runs where the console's scheduler would have
 * switched to it (it is above the main thread in priority, so right after the interrupt that resumed it
 * returned), but never inside the call that resumed it.
 *
 * TODO(port-runtime): a game thread that keeps state on its stack across a suspend would need a real
 * context (a fiber); none exists.
 */
static OSThread main_thread;

typedef void* (*HostThreadEntry)(void*);

#define HOST_ENTRY_MAX 4
#define HOST_THREAD_MAX 4

typedef struct HostThread {
    OSThread* thread;
    HostThreadEntry entry;
    void* arg;
} HostThread;

static HostThreadEntry host_entries[HOST_ENTRY_MAX];
static HostThread host_threads[HOST_THREAD_MAX];
static OSThread* running_thread; /* the host thread that port_os_run_threads is running now */
static jmp_buf scheduler_env;

void port_os_register_host_thread_entry(void* (*entry)(void*))
{
    int i;

    for (i = 0; i < HOST_ENTRY_MAX; i++) {
        if (host_entries[i] == entry) {
            return;
        }
    }
    for (i = 0; i < HOST_ENTRY_MAX; i++) {
        if (host_entries[i] == NULL) {
            host_entries[i] = entry;
            return;
        }
    }
}

static HostThread* find_host_thread(const OSThread* thread)
{
    int i;

    for (i = 0; i < HOST_THREAD_MAX; i++) {
        if (host_threads[i].thread == thread) {
            return &host_threads[i];
        }
    }
    return NULL;
}

BOOL OSCreateThread(OSThread* thread, void* (*func)(void*), void* param, void* stack, u32 stackSize,
                    OSPriority priority, u16 attr)
{
    int i;

    thread->state = OS_THREAD_STATE_READY;
    thread->attr = attr;
    thread->suspend = 1; /* created suspended, as in the SDK */
    thread->priority = priority;
    thread->base = priority;
    thread->val = NULL;
    thread->stackBase = (u8*)stack;
    thread->stackEnd = (u8*)stack - stackSize;
    for (i = 0; i < HOST_ENTRY_MAX; i++) {
        if (func != NULL && host_entries[i] == func) {
            HostThread* ht = find_host_thread(thread);

            if (ht == NULL) {
                ht = find_host_thread(NULL);
            }
            if (ht == NULL) {
                return FALSE; /* more host threads than the port was written for */
            }
            ht->thread = thread;
            ht->entry = func;
            ht->arg = param;
            break;
        }
    }
    return TRUE;
}

s32 OSSuspendThread(OSThread* thread)
{
    s32 old = thread->suspend++;

    if (thread == running_thread) {
        longjmp(scheduler_env, 1); /* the thread suspends itself: its run is over */
    }
    return old;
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
    return running_thread != NULL ? running_thread : &main_thread;
}

void OSCancelThread(OSThread* thread)
{
    HostThread* ht = find_host_thread(thread);

    thread->state = OS_THREAD_STATE_MORIBUND;
    if (ht != NULL) {
        ht->thread = NULL;
    }
}

static void run_host_thread(HostThread* ht)
{
    OSThread* thread = ht->thread;

    running_thread = thread;
    thread->state = OS_THREAD_STATE_RUNNING;
    if (setjmp(scheduler_env) == 0) {
        ht->entry(ht->arg);
        /* The entry returned: the thread is finished. */
        thread->state = OS_THREAD_STATE_MORIBUND;
        ht->thread = NULL;
    }
    running_thread = NULL;
    if (thread->state == OS_THREAD_STATE_RUNNING) {
        thread->state = OS_THREAD_STATE_READY;
    }
}

/* Runs every host thread that is resumed, until none is (a run can resume another). Returns how many runs there were. */
int port_os_run_threads(void)
{
    int runs = 0;
    int again;

    if (running_thread != NULL) {
        return 0; /* a host thread's own code calling a loader step: the scheduler is not re-entered */
    }
    do {
        int i;

        again = 0;
        for (i = 0; i < HOST_THREAD_MAX; i++) {
            HostThread* ht = &host_threads[i];

            if (ht->thread != NULL && ht->thread->state != OS_THREAD_STATE_MORIBUND && ht->thread->suspend == 0) {
                run_host_thread(ht);
                runs++;
                again = runs < 64;
            }
        }
    } while (again);
    return runs;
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
