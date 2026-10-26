/*
 * Self test of the guarded integer divisions (--selftest, called from port_selftest.c). The game code, the sound driver and
 * the effect library divide by values that a data file or a corner case can make zero (include/game/gdiv.h, FX_DIV in
 * effect/lib/fxdiv.h). On the console divw/divwu do not trap: a zero divisor (and INT_MIN / -1) gives -1 for a negative
 * dividend and 0 otherwise (unsigned: 0), and the remainder, computed as a - (a / n) * n, is then the dividend. x64 traps.
 * The test compares GAME_DIV / GAME_MOD / GAME_DIVU / GAME_MODU and FX_DIV / FX_MOD with a reference written out from the
 * instruction's definition over a grid of dividends and divisors that includes 0, -1 and the extremes. The sound driver's
 * guarded random range (sd_rand_range with hi = lo - 1, a zero divisor in real code) is checked in port_selftest_snd.cpp, which
 * needs the driver running.
 */
#include "port_loop.h"

#include <stdint.h>
#include <stdio.h>

#include <effect/lib/fxdiv.h>
#include <game/gdiv.h>

static int failures;

static void check(int ok, const char* what)
{
    printf("[selftest] %s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) {
        failures++;
    }
}

/* Reference quotient of divw (Dolphin's Interpreter::divwx) and divwu. */
static int32_t ref_div(int32_t a, int32_t n)
{
    if (n == 0 || (a == INT32_MIN && n == -1)) {
        return a < 0 ? -1 : 0;
    }
    return a / n;
}

static uint32_t ref_divu(uint32_t a, uint32_t n)
{
    return n == 0 ? 0 : a / n;
}

int port_selftest_div(void)
{
    static const int32_t sv[] = { 0, 1, -1, 5, -5, 127, -128, 0x7FFF, 0x10000, INT32_MAX, INT32_MIN, INT32_MIN + 1 };
    static const uint32_t uv[] = { 0u, 1u, 5u, 0x80u, 0xFFFFu, 0x7FFFFFFFu, 0x80000000u, 0xFFFFFFFFu };
    int bad_div = 0, bad_mod = 0, bad_fx = 0, bad_divu = 0, bad_modu = 0, zero_seen = 0;
    size_t i, j;

    failures = 0;
    for (i = 0; i < sizeof(sv) / sizeof(sv[0]); i++) {
        for (j = 0; j < sizeof(sv) / sizeof(sv[0]); j++) {
            int32_t a = sv[i];
            int32_t n = sv[j];
            int32_t q = ref_div(a, n);
            int32_t r = (int32_t)((uint32_t)a - (uint32_t)q * (uint32_t)n);
            if (GAME_DIV(a, n) != q) {
                bad_div++;
            }
            if (GAME_MOD(a, n) != r) {
                bad_mod++;
            }
            if (FX_DIV(a, n) != q || FX_MOD(a, n) != r) {
                bad_fx++;
            }
            if (n == 0) {
                zero_seen++;
            }
        }
    }
    for (i = 0; i < sizeof(uv) / sizeof(uv[0]); i++) {
        for (j = 0; j < sizeof(uv) / sizeof(uv[0]); j++) {
            uint32_t a = uv[i];
            uint32_t n = uv[j];
            uint32_t q = ref_divu(a, n);
            uint32_t r = a - q * n;
            if (GAME_DIVU(a, n) != q) {
                bad_divu++;
            }
            if (GAME_MODU(a, n) != r) {
                bad_modu++;
            }
        }
    }
    check(zero_seen > 0 && bad_div == 0, "GAME_DIV matches divw (zero divisor, INT_MIN / -1, signs)");
    check(bad_mod == 0, "GAME_MOD matches divw + mullw + subf (remainder of a zero divisor is the dividend)");
    check(bad_fx == 0, "FX_DIV / FX_MOD (effect library) give the same values");
    check(bad_divu == 0, "GAME_DIVU matches divwu (zero divisor gives 0)");
    check(bad_modu == 0, "GAME_MODU matches divwu + mullw + subf");
    check(GAME_DIV(7, 0) == 0 && GAME_DIV(-7, 0) == -1 && GAME_MOD(7, 0) == 7 && GAME_MOD(-7, 0) == -7,
          "a zero divisor: quotient 0 / -1, remainder = dividend");

    return failures;
}
