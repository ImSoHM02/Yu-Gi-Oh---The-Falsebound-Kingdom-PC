/*
 * Crash reporter for the Linux build (crash_handler.c is the Windows one; the API is crash_handler.h). port/docs/linux.md.
 *
 * A fatal signal (SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT, so abort() too) writes a report like the Windows one: what happened, the
 * faulting address (and, for SIGSEGV, the address it touched and whether it was a read or a write), the registers, the stack as
 * module+offset and with the names dladdr() knows (the executable is linked with -rdynamic, so every non-static function has one;
 * `addr2line -e yugioh_fk <offset>` names the rest from the debug info), the game frame and scene, the phase, the settings that matter
 * and the last lines of the log. Then the process exits with status 3, as on Windows.
 *
 * Where the report goes: stderr, and `crash/crash-<date>-<time>.txt` next to the executable, else crash/ in the per-user folder
 * (port_paths.h); PORT_CRASH_DIR=<folder> overrides both. The handler runs on its own signal stack (a stack overflow still reports)
 * and writes with write(2) from a static buffer; the symbol lookup (dladdr, which may take a loader lock) comes last, after
 * everything else is on disk, and alarm() ends the process if the report hangs.
 *
 * Not ported from Windows: the Error Reporting dialog switch (no such thing here; port_crash_error_mode() is 0) and the CRT
 * invalid-parameter and /GS hooks (no equivalent in glibc). PORT_CRASH_TEST takes av, null, thread, abort, stack and div.
 */
#if defined(__linux__)

#ifndef _GNU_SOURCE
#define _GNU_SOURCE 1 /* also set by port/CMakeLists.txt: the decomp prelude includes libc headers first */
#endif
#include "crash_handler.h"

#include <dlfcn.h>
#include <errno.h>
#include <execinfo.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

#include "port_paths.h"
#include "port_settings.h"

#define CRASH_LOG_LINES 256 /* a power of two */
#define CRASH_LOG_LEN 192
#define CRASH_MAX_FRAMES 48
#define CRASH_PATH_CHARS 1024

/* ---- state, all static: nothing is allocated while crashing ------------------------------------------------------------------ */

static char g_dirs[2][CRASH_PATH_CHARS]; /* candidate folders, tried in order */
static int g_dir_count;
static char g_version[64] = "unknown";
static char g_info[2][768]; /* settings snapshot, double buffered */
static volatile int g_info_idx;
static unsigned g_info_gen = ~0u;
static volatile int g_ctx_frame = -1;
static volatile int g_ctx_scene = -1;
static const char* volatile g_phase = "start-up, before the crash handler was told more"; /* port_crash_set_phase */
static pid_t g_main_tid;
static struct timespec g_start;
static volatile int g_in_crash;
static int g_quiet; /* the self test: no copy on stderr */
static char g_last_report[CRASH_PATH_CHARS + 64];
static const char* g_test_kind;
static int g_test_frame;
static char g_altstack[64 * 1024];

static char g_log[CRASH_LOG_LINES][CRASH_LOG_LEN];
static volatile int g_log_head; /* lines written so far */
static pthread_mutex_t g_log_lock = PTHREAD_MUTEX_INITIALIZER;

static struct {
    char buf[4096];
    size_t len;
    int file; /* -1 when none */
    int err;  /* -1 when quiet */
} g_out = { { 0 }, 0, -1, -1 };

static pid_t current_tid(void)
{
    return (pid_t)syscall(SYS_gettid);
}

/* ---- output (async-signal-safe: write(2) only) ------------------------------------------------------------------------------- */

static void write_all(int fd, const char* s, size_t n)
{
    while (fd >= 0 && n > 0) {
        ssize_t w = write(fd, s, n);

        if (w < 0 && errno == EINTR) {
            continue;
        }
        if (w <= 0) {
            return;
        }
        s += w;
        n -= (size_t)w;
    }
}

static void out_flush(void)
{
    write_all(g_out.file, g_out.buf, g_out.len);
    write_all(g_out.err, g_out.buf, g_out.len);
    g_out.len = 0;
}

static void out_raw(const char* s, size_t n)
{
    while (n > 0) {
        size_t room = sizeof(g_out.buf) - g_out.len;
        size_t k = n < room ? n : room;

        memcpy(g_out.buf + g_out.len, s, k);
        g_out.len += k;
        s += k;
        n -= k;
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
    int n = 0;

    out_s("0x");
    do {
        t[n++] = "0123456789ABCDEF"[v & 15];
        v >>= 4;
    } while (v != 0 || n < min_digits);
    while (n > 0) {
        out_raw(&t[--n], 1);
    }
}

static void out_dec(int64_t v)
{
    char t[24];
    int n = 0;
    uint64_t u = v < 0 ? (uint64_t)(-(v + 1)) + 1 : (uint64_t)v;

    if (v < 0) {
        out_raw("-", 1);
    }
    do {
        t[n++] = (char)('0' + u % 10);
        u /= 10;
    } while (u != 0);
    while (n > 0) {
        out_raw(&t[--n], 1);
    }
}

static void out_dec2(unsigned v)
{
    char t[2] = { (char)('0' + v / 10 % 10), (char)('0' + v % 10) };

    out_raw(t, 2);
}

/* ---- the log ring -------------------------------------------------------------------------------------------------------------- */

void port_crash_log_line(const char* line)
{
    int slot;
    size_t n;

    if (line == NULL || g_in_crash) {
        return;
    }
    pthread_mutex_lock(&g_log_lock);
    slot = g_log_head & (CRASH_LOG_LINES - 1);
    n = strlen(line);
    while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) {
        n--;
    }
    if (n >= CRASH_LOG_LEN) {
        n = CRASH_LOG_LEN - 1;
    }
    memcpy(g_log[slot], line, n);
    g_log[slot][n] = '\0';
    __atomic_store_n(&g_log_head, g_log_head + 1, __ATOMIC_RELEASE);
    pthread_mutex_unlock(&g_log_lock);
}

void port_crash_logf(const char* fmt, ...)
{
    char line[CRASH_LOG_LEN];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    port_crash_log_line(line);
}

/* ---- the report ---------------------------------------------------------------------------------------------------------------- */

static const char* signal_name(int sig)
{
    switch (sig) {
    case SIGSEGV: return "SIGSEGV, invalid memory access";
    case SIGBUS: return "SIGBUS, bus error";
    case SIGFPE: return "SIGFPE, arithmetic error (an integer division by zero?)";
    case SIGILL: return "SIGILL, illegal instruction";
    case SIGABRT: return "SIGABRT, abort()";
    default: return "signal";
    }
}

/* "yugioh_fk+0x1234" (the file name without its folder). dladdr is not on the async-signal-safe list; it only reads the loader's
 * tables, which is what every crash reporter on Linux does. */
static void out_module_offset(uint64_t addr)
{
    Dl_info info;

    if (addr != 0 && dladdr((void*)(uintptr_t)addr, &info) != 0 && info.dli_fname != NULL) {
        const char* base = strrchr(info.dli_fname, '/');

        out_s(base != NULL ? base + 1 : info.dli_fname);
        out_s("+");
        out_hex(addr - (uint64_t)(uintptr_t)info.dli_fbase, 1);
    } else {
        out_s("?");
    }
}

static void out_time(void)
{
    time_t now = time(NULL);
    struct tm tm;

    localtime_r(&now, &tm);
    out_dec(tm.tm_year + 1900);
    out_s("-");
    out_dec2((unsigned)tm.tm_mon + 1);
    out_s("-");
    out_dec2((unsigned)tm.tm_mday);
    out_s(" ");
    out_dec2((unsigned)tm.tm_hour);
    out_s(":");
    out_dec2((unsigned)tm.tm_min);
    out_s(":");
    out_dec2((unsigned)tm.tm_sec);
}

static void out_file(const char* path, int replace_nul)
{
    char buf[1024];
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    ssize_t n;

    if (fd < 0) {
        return;
    }
    while ((n = read(fd, buf, sizeof(buf))) > 0) {
        ssize_t i;

        if (replace_nul) {
            for (i = 0; i < n; i++) {
                if (buf[i] == '\0') {
                    buf[i] = ' ';
                }
            }
        }
        out_raw(buf, (size_t)n);
    }
    close(fd);
}

/* The stack from the signal frame outwards. glibc's backtrace() unwinds through the kernel's signal trampoline with the
 * unwind tables; the frames up to and including the trampoline are the handler's own and are dropped, so frame 0 is the
 * faulting instruction (or, for abort(), the libc call that raised the signal). */
static int stack_from(const ucontext_t* uc, void** out, int max)
{
    void* raw[CRASH_MAX_FRAMES + 8];
    int n = backtrace(raw, CRASH_MAX_FRAMES + 8), i, first = 0, k = 0;
    uintptr_t pc = 0;

#if defined(__x86_64__)
    if (uc != NULL) {
        pc = (uintptr_t)uc->uc_mcontext.gregs[REG_RIP];
    }
#endif
    for (i = 0; i < n; i++) {
        if ((uintptr_t)raw[i] == pc) {
            first = i;
            break;
        }
    }
    if (pc != 0 && first == 0 && n > 0 && (uintptr_t)raw[0] != pc) {
        /* the faulting pc is not in the walk (a call through a null pointer: the unwinder stops at pc 0): report it first and the
         * rest of what the walk found after this file's frames */
        out[k++] = (void*)pc;
        first = n > 3 ? 3 : n;
    }
    for (i = first; i < n && k < max; i++) {
        out[k++] = raw[i];
    }
    return k;
}

static void symbolise(void* const* frames, int count)
{
    int i;

    out_s("Stack with symbols (dladdr: functions the executable exports; addr2line -f -e <file> <offset> for the rest):\n");
    for (i = 0; i < count; i++) {
        Dl_info info;
        /* frames after the first are return addresses: the call is the byte before (a call to a noreturn function such as abort() is
         * often a function's last instruction, so the return address itself is already the next function) */
        const char* at = (const char*)frames[i] - (i > 0 ? 1 : 0);

        out_s("  #");
        out_dec2((unsigned)i);
        out_s(" ");
        if (dladdr(at, &info) != 0 && info.dli_sname != NULL) {
            out_s(info.dli_sname);
            out_s("+");
            out_hex((uint64_t)((uintptr_t)frames[i] - (uintptr_t)info.dli_saddr), 1);
        } else {
            out_s("?");
        }
        out_s("\n");
    }
    out_flush();
}

/* title: one line saying what happened. si/uc are NULL for the self test's made-up report. */
static void write_report(const char* title, int sig, const siginfo_t* si, const ucontext_t* uc, void* const* frames, int count)
{
    pid_t tid = current_tid();
    struct timespec now;
    int idx, i;

    clock_gettime(CLOCK_MONOTONIC, &now);
    out_s("Yu-Gi-Oh! The Falsebound Kingdom, PC port: crash report\n");
    out_s("Version:      ");
    out_s(g_version);
    out_s("\nTime:         ");
    out_time();
    out_s(" (local), ");
    out_dec((int64_t)(now.tv_sec - g_start.tv_sec));
    out_s(" s after start\n");
    out_s("What:         ");
    out_s(title);
    out_s("\n");
    if (sig != 0) {
        out_s("Signal:       ");
        out_dec(sig);
        out_s(" (");
        out_s(signal_name(sig));
        out_s(")");
#if defined(__x86_64__)
        if (uc != NULL) {
            uint64_t pc = (uint64_t)uc->uc_mcontext.gregs[REG_RIP];

            out_s(" at ");
            out_hex(pc, 16);
            out_s(" in ");
            out_module_offset(pc);
        }
#endif
        out_s("\n");
        if (si != NULL && (sig == SIGSEGV || sig == SIGBUS)) {
            out_s("              ");
#if defined(__x86_64__)
            if (uc != NULL && sig == SIGSEGV) {
                uint64_t err = (uint64_t)uc->uc_mcontext.gregs[REG_ERR]; /* the page fault error code: bit 1 write, bit 4 fetch */

                out_s((err & 0x10) != 0 ? "executing" : (err & 2) != 0 ? "writing" : "reading");
            } else
#endif
            {
                out_s("touching");
            }
            out_s(" address ");
            out_hex((uint64_t)(uintptr_t)si->si_addr, 16);
            out_s(sig == SIGSEGV && si->si_code == SEGV_ACCERR ? " (mapped, but not with that access)\n" : "\n");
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
    {
        char exe[CRASH_PATH_CHARS];
        ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);

        if (n > 0) {
            out_raw(exe, (size_t)n);
        }
    }
    out_s(" (pid ");
    out_dec((int64_t)getpid());
    out_s(")\nCommand line: ");
    out_file("/proc/self/cmdline", 1);
    out_s("\nSettings:     ");
    idx = g_info_idx;
    out_s(g_info[idx & 1][0] != '\0' ? g_info[idx & 1] : "(not recorded yet)");
    out_s("\n");
#if defined(__x86_64__)
    if (uc != NULL) {
        const greg_t* r = uc->uc_mcontext.gregs;

        out_s("Registers:    RIP=");
        out_hex((uint64_t)r[REG_RIP], 16);
        out_s(" RSP=");
        out_hex((uint64_t)r[REG_RSP], 16);
        out_s(" RBP=");
        out_hex((uint64_t)r[REG_RBP], 16);
        out_s("\n              RDI=");
        out_hex((uint64_t)r[REG_RDI], 16);
        out_s(" RSI=");
        out_hex((uint64_t)r[REG_RSI], 16);
        out_s(" RDX=");
        out_hex((uint64_t)r[REG_RDX], 16);
        out_s(" RCX=");
        out_hex((uint64_t)r[REG_RCX], 16);
        out_s(" RAX=");
        out_hex((uint64_t)r[REG_RAX], 16);
        out_s("\n");
    }
#endif
    out_s("\nStack (module+offset, for use with addr2line on this build):\n");
    for (i = 0; i < count; i++) {
        out_s("  #");
        out_dec2((unsigned)i);
        out_s(" ");
        out_hex((uint64_t)(uintptr_t)frames[i], 16);
        out_s("  ");
        out_module_offset((uint64_t)(uintptr_t)frames[i]);
        out_s("\n");
    }
    {
        int head = __atomic_load_n(&g_log_head, __ATOMIC_ACQUIRE);
        int first = head > CRASH_LOG_LINES ? head - CRASH_LOG_LINES : 0;
        int n;

        out_s("\nRecent log (the last ");
        out_dec(head - first);
        out_s(" lines of Aurora's log and the port's own notes, oldest first; ordinary console output is not kept):\n");
        for (n = first; n < head; n++) {
            out_s("  ");
            out_s(g_log[(unsigned)n & (CRASH_LOG_LINES - 1)]);
            out_s("\n");
        }
    }
    out_s("\n");
    out_flush(); /* everything that needs no loader lock is out */
    symbolise(frames, count);
}

/* Opens crash-<date>-<time>.txt in the first candidate folder that works (the folder is made when missing). -1 when none works;
 * g_last_report holds the path otherwise. */
static int open_report_file(void)
{
    time_t now = time(NULL);
    struct tm tm;
    int d, attempt;

    localtime_r(&now, &tm);
    for (d = 0; d < g_dir_count; d++) {
        if (g_dirs[d][0] == '\0') {
            continue;
        }
        mkdir(g_dirs[d], 0755); /* fine if it exists */
        for (attempt = 0; attempt < 10; attempt++) {
            char path[sizeof(g_last_report)];
            int fd;

            if (attempt == 0) {
                snprintf(path, sizeof(path), "%s/crash-%04d%02d%02d-%02d%02d%02d.txt", g_dirs[d], tm.tm_year + 1900, tm.tm_mon + 1,
                         tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
            } else {
                snprintf(path, sizeof(path), "%s/crash-%04d%02d%02d-%02d%02d%02d-%d.txt", g_dirs[d], tm.tm_year + 1900, tm.tm_mon + 1,
                         tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec, attempt + 1);
            }
            fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
            if (fd >= 0) {
                memcpy(g_last_report, path, sizeof(path));
                return fd;
            }
            if (errno != EEXIST) {
                break; /* this folder cannot be written: the next candidate */
            }
        }
    }
    return -1;
}

static void run_report(const char* title, int sig, const siginfo_t* si, const ucontext_t* uc)
{
    void* frames[CRASH_MAX_FRAMES];
    int count = stack_from(uc, frames, CRASH_MAX_FRAMES);

    g_last_report[0] = '\0';
    g_out.len = 0;
    g_out.file = open_report_file();
    g_out.err = g_quiet ? -1 : STDERR_FILENO;
    write_report(title, sig, si, uc, frames, count);
    if (g_out.file >= 0) {
        out_s("Report saved as: ");
        out_s(g_last_report);
        out_s("\n");
        out_flush();
        fsync(g_out.file);
        close(g_out.file);
        g_out.file = -1;
    } else {
        out_s("(no crash folder could be written; this report went to stderr only)\n");
        out_flush();
    }
}

static void crash_signal(int sig, siginfo_t* si, void* ctx)
{
    if (__atomic_exchange_n(&g_in_crash, 1, __ATOMIC_ACQ_REL) != 0) {
        _exit(3); /* a second crash while reporting (or on another thread at the same time) */
    }
    alarm(20); /* the watchdog: SIGALRM's default action ends the process if the report hangs */
    run_report(sig == SIGABRT ? "abort() was called (a failed assertion or a fatal error in a library)" : "the program crashed", sig,
               si, (const ucontext_t*)ctx);
    _exit(3);
}

/* ---- folders ------------------------------------------------------------------------------------------------------------------- */

static void set_dirs(void)
{
    const char* env = getenv("PORT_CRASH_DIR");

    memset(g_dirs, 0, sizeof(g_dirs));
    g_dir_count = 0;
    if (env != NULL && env[0] != '\0') {
        snprintf(g_dirs[g_dir_count++], CRASH_PATH_CHARS, "%s", env); /* developer and test override: nothing else is tried */
        return;
    }
    {
        char exe[CRASH_PATH_CHARS];
        ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);

        if (n > 0) {
            char* slash;

            exe[n] = '\0';
            slash = strrchr(exe, '/');
            if (slash != NULL) {
                *slash = '\0';
                if (access(exe[0] != '\0' ? exe : "/", W_OK) == 0) {
                    snprintf(g_dirs[g_dir_count++], CRASH_PATH_CHARS, "%s/crash", exe);
                }
            }
        }
    }
    {
        const char* user = port_paths_user_dir();

        if (user != NULL && user[0] != '\0') {
            size_t n = strlen(user);

            while (n > 0 && user[n - 1] == '/') {
                n--;
            }
            snprintf(g_dirs[g_dir_count++], CRASH_PATH_CHARS, "%.*s/crash", (int)n, user);
        }
    }
}

/* ---- API ------------------------------------------------------------------------------------------------------------------------ */

void port_install_crash_handler(void)
{
    static const int sigs[] = { SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT };
    stack_t ss;
    struct sigaction sa;
    void* warm[2];
    size_t i;

    clock_gettime(CLOCK_MONOTONIC, &g_start);
    g_main_tid = current_tid();
    set_dirs();
    (void)backtrace(warm, 2); /* loads the unwinder now: its first use may allocate, which a crashed heap may not allow */
    memset(&ss, 0, sizeof(ss));
    ss.ss_sp = g_altstack;
    ss.ss_size = sizeof(g_altstack);
    sigaltstack(&ss, NULL); /* a stack overflow still has a stack to report on (the main thread; other threads use their own) */
    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = crash_signal;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_RESETHAND;
    sigemptyset(&sa.sa_mask);
    for (i = 0; i < sizeof(sigs) / sizeof(sigs[0]); i++) {
        sigaction(sigs[i], &sa, NULL);
    }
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
    return g_dirs[0];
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
    int next = (g_info_idx + 1) & 1;
    size_t i;

    g_info[next][0] = '\0';
    for (i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
        add_setting(g_info[next], sizeof(g_info[next]), keys[i]);
    }
    __atomic_store_n(&g_info_idx, next, __ATOMIC_RELEASE);
}

static void run_test_crash(const char* kind);

void port_crash_frame_note(int frame, int scene)
{
    unsigned gen;

    g_ctx_frame = frame;
    g_ctx_scene = scene;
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

static void* crash_thread(void* unused)
{
    (void)unused;
    *(volatile int*)0 = 1;
    return NULL;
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
    port_crash_logf("PORT_CRASH_TEST=%s: crashing on purpose at game frame %d", kind, g_ctx_frame);
    if (strncmp(kind, "av", 2) == 0) {
        *(volatile int*)0 = 1;
    } else if (strncmp(kind, "thread", 6) == 0) {
        pthread_t t;

        if (pthread_create(&t, NULL, crash_thread, NULL) == 0) {
            pthread_join(t, NULL);
        }
    } else if (strncmp(kind, "abort", 5) == 0) {
        abort();
    } else if (strncmp(kind, "stack", 5) == 0) {
        g_sink = recurse(0);
    } else if (strncmp(kind, "null", 4) == 0) {
        void (*volatile fn)(void) = NULL;

        fn();
    } else if (strncmp(kind, "div", 3) == 0) {
        volatile int num = 100;
        volatile int zero = 0;

        g_sink = num / zero;
    } else {
        fprintf(stderr, "PORT_CRASH_TEST: unknown kind '%s' (av, null, thread, abort, stack, div; optionally @<frame>)\n", kind);
    }
}

/* ---- self test hooks ------------------------------------------------------------------------------------------------------------- */

unsigned port_crash_error_mode(void)
{
    return 0;
}

void port_crash_set_dirs_for_test(const char* primary, const char* fallback)
{
    int n = 0;

    memset(g_dirs, 0, sizeof(g_dirs));
    g_quiet = 1;
    if (primary != NULL && primary[0] != '\0') {
        snprintf(g_dirs[n++], CRASH_PATH_CHARS, "%s", primary);
    }
    if (fallback != NULL && fallback[0] != '\0') {
        snprintf(g_dirs[n++], CRASH_PATH_CHARS, "%s", fallback);
    }
    g_dir_count = n;
}

void port_crash_reset_dirs(void)
{
    g_quiet = 0;
    set_dirs();
}

const char* port_crash_write_test_report(void)
{
    run_report("self test report (nothing crashed)", 0, NULL, NULL);
    return g_last_report;
}

int port_crash_test_unwind_null_call(void)
{
    return 1; /* the Windows unwinder's special case; on Linux stack_from() puts the faulting pc first itself */
}

/* ---- diagnostics used elsewhere ------------------------------------------------------------------------------------------------ */

void port_print_stack(void)
{
    void* frames[CRASH_MAX_FRAMES];
    int n = backtrace(frames, CRASH_MAX_FRAMES), i;

    for (i = 1; i < n; i++) {
        Dl_info info;
        int found = dladdr(frames[i], &info) != 0;

        if (found && info.dli_sname != NULL) {
            fprintf(stderr, "  #%02d %s+0x%llx\n", i - 1, info.dli_sname,
                    (unsigned long long)((uintptr_t)frames[i] - (uintptr_t)info.dli_saddr));
        } else if (found && info.dli_fname != NULL) {
            fprintf(stderr, "  #%02d %s+0x%llx\n", i - 1, info.dli_fname,
                    (unsigned long long)((uintptr_t)frames[i] - (uintptr_t)info.dli_fbase));
        } else {
            fprintf(stderr, "  #%02d %p\n", i - 1, frames[i]);
        }
    }
    fflush(stderr);
}

void port_symbol_name(const void* addr, char* out, int outlen)
{
    Dl_info info;

    if (outlen <= 0) {
        return;
    }
    if (addr != NULL && dladdr(addr, &info) != 0 && info.dli_sname != NULL) {
        snprintf(out, (size_t)outlen, "%s", info.dli_sname);
    } else {
        snprintf(out, (size_t)outlen, "?");
    }
}

__attribute__((noinline)) int port_stack_addresses(void** out, int max)
{
    void* frames[CRASH_MAX_FRAMES + 2];
    int want = max + 2 < CRASH_MAX_FRAMES + 2 ? max + 2 : CRASH_MAX_FRAMES + 2;
    int n = backtrace(frames, want), i, k = 0;

    for (i = 2; i < n && k < max; i++) { /* skip this function and the one that called it */
        out[k++] = frames[i];
    }
    return k;
}

#endif /* __linux__ */
