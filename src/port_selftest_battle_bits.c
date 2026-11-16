/*
 * Self test of the battle monster's flag bytes (--selftest, called from port_selftest.c).
 *
 * BattleMonster (include/game/battle_types.h) has four bytes that the battle code reads both through bit-fields (sb.active = 1,
 * stance_bits.guard = 1, ...) and as plain numbers (status_b & 1, (stance >> 3) & 1, the status tint's nibbles). MWCC gives the first
 * bit-field of a byte its top bit, clang its bottom bit, so on PC the bit-fields are declared in reverse under TARGET_PC. Before
 * that (found by the story runs, 2026-10-22) no monster could ever use its special attack on PC (battle_special_ready saw `active` at bit
 * 7 instead of bit 0), the computer player never used one either, every monster counted as guarding in the hit and status chances
 * (bit 3 of stance was the high bit of link_b, 3 = no ally), and the status tints showed the wrong colour.
 *
 * The test sets each bit-field alone and checks the plain byte against the console's bit (the MSB-first places written in the
 * header's comments), then reads the init's values the way battle_special_attack_lands and battle_special_ready read them.
 */
#include "port_loop.h"

#include <stdio.h>
#include <string.h>

#include <game/battle_types.h>
#include <game/battle.h>

static int failures;

static void check(int ok, const char* what)
{
    printf("[selftest] %s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) {
        failures++;
    }
}

int port_selftest_battle_bits(void)
{
    BattleMonster m;
    char what[160];

    failures = 0;
#define BIT(field, member, value, byte, want)                                                                                    \
    do {                                                                                                                         \
        memset(&m, 0, sizeof(m));                                                                                                \
        m.field.member = (value);                                                                                                \
        snprintf(what, sizeof(what), "battle bits: %s.%s = %d is byte 0x%02X as on the console (got 0x%02X)", #field, #member, \
                 (int)(value), (unsigned)(want), (unsigned)m.byte);                                                              \
        check(m.byte == (want), what);                                                                                           \
    } while (0)

    /* stance: link_a bits 7-6, link_b bits 5-4, guard bit 3 */
    BIT(stance_bits, link_a, 3, stance, 0xC0);
    BIT(stance_bits, link_a, 1, stance, 0x40);
    BIT(stance_bits, link_b, 3, stance, 0x30);
    BIT(stance_bits, link_b, 2, stance, 0x20);
    BIT(stance_bits, guard, 1, stance, 0x08);
    /* status_a: status 0 timer in the high nibble, statuses 1..3 bits 3, 2, 1 */
    BIT(sa, timer0, 5, status_a, 0x50);
    BIT(sa, s1, 1, status_a, 0x08);
    BIT(sa, s2, 1, status_a, 0x04);
    BIT(sa, s3, 1, status_a, 0x02);
    /* status_b: status 4 timer in the high nibble, statuses 5..7 bits 3, 2, 1, active bit 0 */
    BIT(sb, timer4, 9, status_b, 0x90);
    BIT(sb, s5, 1, status_b, 0x08);
    BIT(sb, s6, 1, status_b, 0x04);
    BIT(sb, s7, 1, status_b, 0x02);
    BIT(sb, active, 1, status_b, 0x01);
    /* protect: immune bit 7, reduced bit 6 */
    BIT(protect_bits, immune, 1, protect, 0x80);
    BIT(protect_bits, reduced, 1, protect, 0x40);
#undef BIT

    /* the values the battle init sets (links 3 = none, guard 0) read as the code reads them: not guarding */
    memset(&m, 0, sizeof(m));
    m.stance_bits.link_a = 3;
    m.stance_bits.link_b = 3;
    m.stance_bits.guard = 0;
    check(((m.stance >> 3) & 1) == 0, "battle bits: a monster with no linked allies is not guarding ((stance >> 3) & 1, battle_special_attack_lands)");
    m.sb.active = 1;
    check((m.status_b & 1) == 1 && ((m.status_b >> 2) & 1) == 0,
          "battle bits: an active monster without status 6 passes battle_special_ready's two tests (status_b & 1, (status_b >> 2) & 1)");

    printf("[selftest] battle bits: %d failure(s)\n", failures);
    return failures;
}
