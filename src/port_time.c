#include "port_time.h"

#ifdef _WIN32
#include <windows.h>
#include <timeapi.h>

uint64_t port_clock_ns(void)
{
    static LARGE_INTEGER freq;
    LARGE_INTEGER now;

    if (freq.QuadPart == 0) {
        QueryPerformanceFrequency(&freq);
    }
    QueryPerformanceCounter(&now);
    /* Split to stay exact: now * 1e9 can overflow 64 bits. */
    return (uint64_t)(now.QuadPart / freq.QuadPart) * 1000000000ull +
           (uint64_t)(now.QuadPart % freq.QuadPart) * 1000000000ull / (uint64_t)freq.QuadPart;
}

void port_sleep_until_ns(uint64_t deadline_ns)
{
    static int timer_raised;
    uint64_t now;

    if (!timer_raised) {
        timeBeginPeriod(1); /* Sleep() granularity 1 ms instead of 15.6 ms */
        timer_raised = 1;
    }
    for (;;) {
        now = port_clock_ns();
        if (now >= deadline_ns) {
            return;
        }
        if (deadline_ns - now > 2000000ull) {
            Sleep((DWORD)((deadline_ns - now - 1500000ull) / 1000000ull));
        } else {
            YieldProcessor();
        }
    }
}

#else
#include <time.h>

uint64_t port_clock_ns(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

void port_sleep_until_ns(uint64_t deadline_ns)
{
    uint64_t now;

    while ((now = port_clock_ns()) < deadline_ns) {
        if (deadline_ns - now > 2000000ull) {
            struct timespec ts;
            uint64_t d = deadline_ns - now - 1500000ull;

            ts.tv_sec = (time_t)(d / 1000000000ull);
            ts.tv_nsec = (long)(d % 1000000000ull);
            nanosleep(&ts, NULL);
        }
    }
}
#endif
