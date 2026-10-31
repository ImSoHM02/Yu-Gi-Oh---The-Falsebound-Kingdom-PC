/*
 * Self test of the game data read from the disc's main.dol (port_dol_data.c, port/docs/dol-data.md): SHA-1, the decode of the retail
 * main.dol checked against the SHA-1 of its values (the program has no copy of the tables to compare with), a changed main.dol made here
 * (tables, a text bank in another layout), the refusal of a damaged table with its reason, and the order disc < data mods.
 *
 * The main.dol is the opened disc's (Aurora); it must be the retail one, else the tests that need it are skipped.
 */
#include "port_loop.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <game/card.h>
#include <game/card_data.h>
#include <game/marshal.h>
#include <game/scene_def.h>

#include "port_data_tables.h"
#include "port_dol_data.h"
#include "port_text.h"
#include "port_toml.h"

const u8* DVDGetDOLLocation(s32* out_size);

extern const MissionDef* mission_defs[3];
extern UnitSetup start_units[3][10];
extern BattleSetup debug_duels[2][10];
extern u8 mission_counts[3];

/* The game's headers declare the tables `const`; the port writes them. Reads here go through a pointer the compiler cannot see through, so
 * a value read before a reset is not reused after it. */
static void* volatile g_launder;
static const void* launder(const void* p)
{
    g_launder = (void*)p;
    return g_launder;
}
#define MON ((const MonsterDef*)launder(monster_defs))
#define ARENA ((const ArenaDef*)launder(arena_defs))
#define EXPT ((const u16*)launder(exp_table))

#define TEXT_COUNT (0x4ADC / 4)
#define TEXT_UNITS (0x57940 / 2)

/*
 * What the retail main.dol decodes to, as SHA-1 of the values (not the data): the mod-format dump of every table (port_data_dump: every
 * member of every element by name, the same text on any host) and of the text bank (port_text_dump), and the host copy of the skill card
 * names (char fields). Established 2026-10-29 from the last build that still compiled the tables in (card_tables.c, card_data.c and the
 * configure-time text bank): its `--dump-data` of the built-in tables hashes to the first two, member for member the same as this
 * build's dump of the retail disc; the third is the 61 names of the retail main.dol read by a separate script.
 */
#define RETAIL_TABLES_DUMP_SHA1 "cac96e4e02629750ea4d463f16a96e2532efa040"
#define RETAIL_TEXT_DUMP_SHA1 "20152b4d24aea743203ec02c9c5ee90d8a1e506a"
#define RETAIL_SKILL_NAMES_SHA1 "b7e69fc632f4ea0249eca7e0a26e8f09dae1f81c"

static int failures;

static void check(int ok, const char* what)
{
    printf("[selftest] %s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) {
        failures++;
    }
}

/* ---- the main.dol under test ------------------------------------------------------------------------------------------------ */

static uint8_t* g_dol;
static size_t g_size;

static int load_retail(void)
{
    s32 n = 0;
    const u8* disc = DVDGetDOLLocation(&n);
    char sha[41];

    if (disc == NULL || n <= 0) {
        return 0;
    }
    port_sha1_hex(disc, (size_t)n, sha);
    if (strcmp(sha, PORT_DOL_RETAIL_SHA1) != 0) {
        printf("[selftest] doldata: the disc's main.dol is not the retail one (%s): the tests that need it are skipped\n", sha);
        return 0;
    }
    g_dol = (uint8_t*)malloc((size_t)n);
    if (g_dol == NULL) {
        return 0;
    }
    memcpy(g_dol, disc, (size_t)n);
    g_size = (size_t)n;
    return 1;
}

static uint8_t* copy_dol(void)
{
    uint8_t* d = (uint8_t*)malloc(g_size);

    memcpy(d, g_dol, g_size);
    return d;
}

static uint8_t* at(uint8_t* dol, uint32_t addr, uint32_t len)
{
    return (uint8_t*)port_dol_at(dol, g_size, addr, len);
}

static void put16(uint8_t* p, unsigned v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static void put32(uint8_t* p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static unsigned get16(const uint8_t* p)
{
    return ((unsigned)p[0] << 8) | p[1];
}

static uint32_t get32(const uint8_t* p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static void apply_all(void)
{
    port_data_tables_reset();
    port_text_reset();
}

/* SHA-1 of what a dump function writes. */
static void dump_sha1(int text, char out[41])
{
    FILE* f = tmpfile();
    long n;
    uint8_t* buf;

    out[0] = '\0';
    if (f == NULL) {
        return;
    }
    if (text) {
        port_text_dump(f);
    } else {
        port_data_dump(f, NULL);
    }
    n = ftell(f);
    buf = (uint8_t*)malloc(n > 0 ? (size_t)n : 1);
    fseek(f, 0, SEEK_SET);
    if (buf != NULL && n > 0 && fread(buf, 1, (size_t)n, f) == (size_t)n) {
        port_sha1_hex(buf, (size_t)n, out);
    }
    free(buf);
    fclose(f);
}

/* ---- tests ------------------------------------------------------------------------------------------------------------------- */

static void test_sha1(void)
{
    char h[41];
    static const char q[] = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    uint8_t* big = (uint8_t*)malloc(1000000);

    port_sha1_hex((const uint8_t*)"", 0, h);
    check(strcmp(h, "da39a3ee5e6b4b0d3255bfef95601890afd80709") == 0, "doldata: SHA-1 of nothing");
    port_sha1_hex((const uint8_t*)"abc", 3, h);
    check(strcmp(h, "a9993e364706816aba3e25717850c26c9cd0d89d") == 0, "doldata: SHA-1 of \"abc\"");
    port_sha1_hex((const uint8_t*)q, sizeof(q) - 1, h);
    check(strcmp(h, "84983e441c3bd26ebaae4aa1f95129e5e54670f1") == 0, "doldata: SHA-1 of the 56-byte test vector (two blocks of padding)");
    memset(big, 'a', 1000000);
    port_sha1_hex(big, 1000000, h);
    check(strcmp(h, "34aa973cd4c4daa4f61eeb2bdbad27316534016f") == 0, "doldata: SHA-1 of a million 'a'");
    free(big);
}

/* A host UnitSetup back into the console's 0x11 bytes (monster ids are 16-bit on PC: a retail id fits a byte). */
static void enc_unit(const UnitSetup* u, uint8_t* b)
{
    int k, s;

    b[0] = u->marshal_exp;
    b[1] = u->marshal;
    for (k = 0; k < ARMY_MONSTERS; k++) {
        b[2 + 5 * k] = u->monster[k].exp;
        b[3 + 5 * k] = (uint8_t)u->monster[k].id;
        for (s = 0; s < 3; s++) {
            b[4 + 5 * k + s] = u->monster[k].skill[s];
        }
    }
}

/* The decoded missions, start units and debug duels, written back in the console's layout, equal the main.dol's bytes (the decoders copy
 * field by field into the host layout: port/docs/monster-limit.md 3.3). */
static void test_unit_tables(void)
{
    static const uint32_t addr[3] = { 0x80159118u, 0x80159D4Cu, 0x8015A8F4u };
    static const int rows[3] = { 22, 21, 10 };
    const MissionDef* mt = (const MissionDef*)port_doldata_table(PDT_MISSION);
    const UnitSetup* su = (const UnitSetup*)port_doldata_table(PDT_START_UNIT);
    const BattleSetup* dd = (const BattleSetup*)port_doldata_table(PDT_DEBUG_DUEL);
    uint8_t b[0x8E];
    int s, i, e, first = 0, ok = mt != NULL && su != NULL && dd != NULL;

    for (s = 0; ok && s < 3; s++) {
        for (i = 0; i < rows[s]; i++) {
            const MissionDef* m = &mt[first + i];

            b[0] = m->stage;
            b[1] = m->deploy_max;
            put16(b + 2, m->allowed);
            put16(b + 4, m->required);
            for (e = 0; e < ARMY_SLOTS; e++) {
                enc_unit(&m->enemy[e], b + 6 + 0x11 * e);
            }
            ok &= memcmp(b, port_dol_at(g_dol, g_size, addr[s] + (uint32_t)i * 0x8E, 0x8E), 0x8E) == 0;
        }
        first += rows[s];
    }
    for (i = 0; ok && i < 30; i++) {
        enc_unit(&su[i], b);
        ok &= memcmp(b, port_dol_at(g_dol, g_size, 0x8015B000u + (uint32_t)i * 0x11, 0x11), 0x11) == 0;
    }
    for (i = 0; ok && i < 20; i++) {
        b[0] = dd[i].scene_arg;
        b[1] = dd[i].variant;
        enc_unit(&dd[i].foe, b + 2);
        ok &= memcmp(b, port_dol_at(g_dol, g_size, 0x8015AE80u + (uint32_t)i * 0x13, 0x13), 0x13) == 0;
    }
    check(ok, "doldata: the missions, start units and debug duels, written back in the console's layout, equal the main.dol's bytes field by field");
}

static void test_retail(void)
{
    int t, n, all_taken = 1, none_changed = 1, raw_ok = 1;
    char why[200], h[41];

    n = port_doldata_load(g_dol, g_size);
    check(port_doldata_source() == PORT_DOL_RETAIL && strcmp(port_doldata_sha1(), PORT_DOL_RETAIL_SHA1) == 0,
          "doldata: the retail main.dol is recognised by its SHA-1");
    for (t = 0; t < PDT_COUNT; t++) {
        const PortDolTableInfo* in = port_doldata_info(t);

        port_doldata_raw_sha1(t, g_dol, g_size, h);
        if (!in->from_disc) {
            printf("[selftest] doldata: %s not decoded: %s\n", in->title, in->why);
            all_taken = 0;
        } else if (in->changed) {
            printf("[selftest] doldata: %s of the retail main.dol is marked changed\n", in->title);
            none_changed = 0;
        }
        if (strcmp(h, port_doldata_retail_sha1(t)) != 0) {
            printf("[selftest] doldata: %s: SHA-1 of its bytes %s, expected %s\n", in->title, h, port_doldata_retail_sha1(t));
            raw_ok = 0;
        }
    }
    check(n == PDT_COUNT && all_taken, "doldata: every table of the retail main.dol decodes and passes its checks (17 tables)");
    check(raw_ok && none_changed, "doldata: the bytes of every table in the retail main.dol have the retail SHA-1, so none is marked changed");

    /* the decode against the SHA-1 of the retail values */
    apply_all();
    dump_sha1(0, h);
    if (strcmp(h, RETAIL_TABLES_DUMP_SHA1) != 0) {
        printf("[selftest] doldata: SHA-1 of the dump of every table: %s\n", h);
    }
    check(strcmp(h, RETAIL_TABLES_DUMP_SHA1) == 0, "doldata: the tables decoded from the retail main.dol hold the retail values (SHA-1 of the dump of every "
                                                   "member: monsters, marshals, skills, growth, experience, affinity, arenas, stages, missions, start units, "
                                                   "debug duels, card numbers)");
    dump_sha1(1, h);
    if (strcmp(h, RETAIL_TEXT_DUMP_SHA1) != 0) {
        printf("[selftest] doldata: SHA-1 of the dump of the text bank: %s\n", h);
    }
    check(strcmp(h, RETAIL_TEXT_DUMP_SHA1) == 0, "doldata: the text bank decoded from the retail main.dol reads the retail messages (SHA-1 of the dump of all 4,791)");
    {
        const void* names = port_doldata_table(PDT_SKILL_NAMES);

        h[0] = '\0';
        if (names != NULL) {
            port_sha1_hex((const uint8_t*)names, port_doldata_table_size(PDT_SKILL_NAMES), h);
        }
        if (strcmp(h, RETAIL_SKILL_NAMES_SHA1) != 0) {
            printf("[selftest] doldata: SHA-1 of the skill card names: %s\n", h);
        }
        check(strcmp(h, RETAIL_SKILL_NAMES_SHA1) == 0 && skill_dev_names[0] != NULL && skill_dev_names[0][0] != '\0' &&
                  strlen(skill_dev_names[SKILL_COUNT - 1]) > 0,
              "doldata: the skill card names come from the retail main.dol (SHA-1 of the 61 names; the game's skill_dev_names point at them)");
    }
    check(port_doldata_font() != NULL && memcmp(port_doldata_font(), port_dol_at(g_dol, g_size, 0x80148EBCu, 0x10084u), 0x10084u) == 0,
          "doldata: the font is the retail main.dol's TPL, byte for byte");
    test_unit_tables();
    check(mission_counts[0] == 22 && mission_counts[1] == 21 && mission_counts[2] == 10, "doldata: the mission counts are the disc's (22, 21, 10)");
    /* one decode on its own */
    {
        size_t sz = port_doldata_table_size(PDT_MONSTER);
        MonsterDef* m = (MonsterDef*)malloc(sz);

        check(port_doldata_decode(PDT_MONSTER, g_dol, g_size, m, why, sizeof(why)) && m[0].base_atk == 3000 && m[0].base_hp == 1900,
              "doldata: monster 0 decodes with ATK 3000 and HP 1900");
        free(m);
    }
}

/* Rewrites the text bank in reverse message order (each distinct run once, entries that shared a run still share it): the layout changes
 * completely, every message stays the same. */
static void reverse_text_layout(uint8_t* dol)
{
    uint8_t* idx = at(dol, 0x800ECAA0u, TEXT_COUNT * 4);
    uint8_t* blob = at(dol, 0x800F157Cu, TEXT_UNITS * 2);
    uint8_t* old = (uint8_t*)malloc(TEXT_UNITS * 2);
    uint32_t* moved = (uint32_t*)malloc(TEXT_UNITS * sizeof(uint32_t));
    uint32_t pos = 0;
    int i;

    memcpy(old, blob, TEXT_UNITS * 2);
    for (i = 0; i < TEXT_UNITS; i++) {
        moved[i] = 0xFFFFFFFFu;
    }
    for (i = TEXT_COUNT - 1; i >= 0; i--) {
        uint32_t s = get32(idx + 4 * i), e = s;

        if (moved[s] == 0xFFFFFFFFu) {
            while (!(get16(old + 2 * e) & 0x8000)) {
                e++;
            }
            memcpy(blob + 2 * pos, old + 2 * s, (e - s + 1) * 2);
            moved[s] = pos;
            pos += e - s + 1;
        }
        put32(idx + 4 * i, moved[s]);
    }
    memset(blob + 2 * pos, 0, (TEXT_UNITS - pos) * 2);
    free(old);
    free(moved);
}

static void test_changed(void)
{
    uint8_t* d = copy_dol();
    uint8_t* p;
    int i, same_text = 1, n;
    uint16_t a[300];
    uint16_t* retail_codes = (uint16_t*)malloc(sizeof(uint16_t) * 300 * TEXT_COUNT);
    int* retail_n = (int*)malloc(sizeof(int) * TEXT_COUNT);

    port_doldata_load(g_dol, g_size);
    apply_all(); /* the retail bank: every message's glyph codes, to compare with the bank in another layout */
    for (i = 0; i < TEXT_COUNT; i++) {
        retail_n[i] = port_text_codes(i, retail_codes + 300 * i, 299);
    }
    /* a monster's attack and growth class, an arena light colour, a mission's unit limit, an enemy unit's monster, a start unit's level, a
     * debug duel's variant, the experience table; the text bank in another layout */
    p = at(d, 0x80175540u, MONSTER_COUNT * 0x3A);
    put16(p + 0x10, 1234);                   /* monster 0 base_atk */
    p[0x3A * 1] = (uint8_t)((p[0x3A] & 0xF0) | 7); /* monster 1 growth_class 7 */
    p = at(d, 0x8015B230u, 0x990);
    p[0x230 + 0x1D0 + 0x10 + 1] = 0xFF; /* arena 0, time of day 1, light 0: red 255 */
    p[0x230 + 0x1D0 + 0x10 + 2] = 0x00;
    p[0x230 + 0x1D0 + 0x10 + 3] = 0x00;
    p = at(d, 0x80159118u, 53 * 0x8E);
    p[1] = 7;                          /* mission 0.0 deploy_max */
    p[0x8E * 22 + 6 + 3] = 0x2A;       /* mission 1.0, enemy 0, monster 0 id */
    p = at(d, 0x8015B000u, 30 * 0x11);
    p[0x11 * 10 + 2] = 42;             /* start unit 1.0, monster 0 level */
    p = at(d, 0x8015AE80u, 20 * 0x13);
    p[1] = 2;                          /* debug duel 0.0 variant */
    p = at(d, 0x801781D8u, 200);
    put16(p + 2, 77);                  /* experience for level 2 */
    reverse_text_layout(d);

    n = port_doldata_load(d, g_size);
    check(port_doldata_source() == PORT_DOL_CHANGED && n == PDT_COUNT, "doldata: a changed main.dol: every table is read from it");
    check(port_doldata_info(PDT_MONSTER)->changed && port_doldata_info(PDT_TEXT)->changed && port_doldata_info(PDT_MISSION)->changed &&
              !port_doldata_info(PDT_SKILL)->changed && !port_doldata_info(PDT_FONT)->changed,
          "doldata: the readout marks the changed tables (monsters, text, missions) and not the others (skills, font)");
    apply_all();
    check(MON[0].base_atk == 1234 && MON[0].base_hp == 1900 && MON[1].growth_class == 7,
          "doldata: the game's monster table holds the disc's values");
    check(ARENA[0].env[1].light[0].color.r == 0xFF && ARENA[0].env[1].light[0].color.g == 0, "doldata: the arena light is the disc's red");
    check(mission_defs[0][0].deploy_max == 7 && mission_defs[1][0].enemy[0].monster[0].id == 0x2A,
          "doldata: the missions the game reaches through mission_defs are the disc's (unit limit, enemy monster)");
    check(start_units[1][0].monster[0].exp == 42 && debug_duels[0][0].variant == 2, "doldata: the start units and debug duels are the disc's");
    check(EXPT[1] == 77, "doldata: the experience table is the disc's");
    for (i = 0; i < TEXT_COUNT; i++) {
        int m = port_text_codes(i, a, 299);

        same_text = same_text && m == retail_n[i] && memcmp(a, retail_codes + 300 * i, (size_t)m * 2) == 0;
    }
    check(same_text, "doldata: a text bank written in another layout (reverse order, shared runs kept shared) reads the same 4,791 messages");

    /* order: a data mod wins over the disc for the members it sets, the disc's values stay for the others, and a reset goes back to the
     * disc's values */
    {
        PortDataEditList l = { 0 };
        PortTomlValue v;
        char err[200];
        int ok;

        memset(&v, 0, sizeof(v));
        v.kind = PTOML_INT;
        v.i = 2000;
        ok = port_data_resolve("monster.0", "base_atk", &v, &l, err, sizeof(err));
        if (ok) {
            port_data_apply_field(&l.v[0]);
        }
        port_data_edits_free(&l);
        check(ok && MON[0].base_atk == 2000 && MON[1].growth_class == 7,
              "doldata: order: a data mod's member wins over the disc, the disc's other changes stay");
        v.i = 9;
        ok = port_data_resolve("mission.0.0", "deploy_max", &v, &l, err, sizeof(err));
        if (ok) {
            port_data_apply_field(&l.v[0]);
        }
        port_data_edits_free(&l);
        check(ok && mission_defs[0][0].deploy_max == 9, "doldata: a data mod can change a mission ([mission.0.0] deploy_max)");
        port_text_set(183, "MOD NAME", NULL, 0);
        port_text_decode(183, (char*)a, sizeof(a), NULL);
        check(strcmp((char*)a, "MOD NAME") == 0, "doldata: order: a text mod wins over the disc's text");
        apply_all();
        check(MON[0].base_atk == 1234 && mission_defs[0][0].deploy_max == 7, "doldata: order: a reset goes back to the disc's values");
    }
    port_doldata_load(g_dol, g_size);
    apply_all();
    check(MON[0].base_atk == 3000 && mission_defs[0][0].deploy_max != 7 && debug_duels[0][0].variant != 2,
          "doldata: with the retail main.dol again its values are back");
    free(retail_codes);
    free(retail_n);
    free(d);
}

/* A damaged table is refused with its reason, the others are still read, and the start check names it. */
static void test_refusal(void)
{
    uint8_t* d = copy_dol();
    uint8_t* p;
    const PortDolTableInfo* in;
    char msg[1200];

    p = at(d, 0x80175540u, MONSTER_COUNT * 0x3A);
    put16(p + 0x10, 1234);
    p[5 * 0x3A] = (uint8_t)((p[5 * 0x3A] & 0xF0) | 0xF); /* monster 5: growth class 15 (the growth table has 12 rows) */
    p = at(d, 0x801781D8u, 200);
    put16(p + 2, 77);
    p = at(d, 0x800ECAA0u, TEXT_COUNT * 4);
    put32(p + 4 * 100, TEXT_UNITS + 5); /* message 100 starts past the region */
    p = at(d, 0x8015AFFCu, 3);
    p[0] = 23; /* 23 missions in story 0: not the arrays' size */
    p = at(d, 0x80148EBCu, 4);
    p[0] ^= 0xFF; /* the font's TPL magic */
    p = at(d, 0x8015B230u, 0x990);
    p[0x230] = 9; /* arena 0, fog type 9 */
    p = at(d, 0x8015B000u, 30 * 0x11);
    p[3] = 0xC8; /* start unit 0.0, monster 0: id 200 */
    p = at(d, 0x80178C14u, 4);
    put32(p, 0x80001000u); /* skill card 0's name: an address in no data section */

    port_doldata_load(d, g_size);
    in = port_doldata_info(PDT_MONSTER);
    check(!in->from_disc && strstr(in->why, "monster 5") != NULL, "doldata: a monster table with a growth class of 15 is refused, with the reason");
    check(!port_doldata_info(PDT_TEXT)->from_disc && strstr(port_doldata_info(PDT_TEXT)->why, "message 100") != NULL,
          "doldata: a text bank with a message start past the region is refused");
    check(!port_doldata_info(PDT_MISSION)->from_disc, "doldata: missions with a changed mission count are refused");
    check(!port_doldata_info(PDT_FONT)->from_disc, "doldata: a font that is not a TPL is refused");
    check(!port_doldata_info(PDT_ARENA)->from_disc, "doldata: an arena with fog type 9 is refused");
    check(!port_doldata_info(PDT_START_UNIT)->from_disc, "doldata: a start unit with monster 200 is refused");
    check(!port_doldata_info(PDT_SKILL_NAMES)->from_disc && strstr(port_doldata_info(PDT_SKILL_NAMES)->why, "skill card 0") != NULL,
          "doldata: a skill card name outside main.dol is refused");
    check(port_doldata_info(PDT_EXP)->from_disc && port_doldata_info(PDT_STAGE)->from_disc, "doldata: the undamaged tables are still read");
    check(!port_doldata_start_check(msg, sizeof(msg)) && strstr(msg, "\"Monsters\"") != NULL && strstr(msg, "monster 5: growth class 15") != NULL &&
              strstr(msg, "Text bank") != NULL && strstr(msg, "Skill card names") != NULL,
          "doldata: the start check refuses the disc, naming the first table that fails (Monsters) with its reason and the others");
    printf("[selftest] doldata: the start check's message: %s\n", msg);
    port_doldata_load(g_dol, g_size);
    check(port_doldata_start_check(msg, sizeof(msg)), "doldata: the start check accepts the retail main.dol");

    /* the text checker: a quote of a message that does not exist, a message without an end mark at the end of the region, a quote loop */
    {
        uint8_t* e = copy_dol();
        uint8_t* idx = at(e, 0x800ECAA0u, TEXT_COUNT * 4);
        uint8_t* blob = at(e, 0x800F157Cu, TEXT_UNITS * 2);
        uint32_t s = get32(idx + 4 * 200);
        char why[200];
        void* buf = malloc(port_doldata_table_size(PDT_TEXT));

        put16(blob + 2 * s, 0x4000 | 3);
        put16(blob + 2 * s + 2, 0x3FFF); /* quotes message 16383 */
        check(!port_doldata_decode(PDT_TEXT, e, g_size, buf, why, sizeof(why)) && strstr(why, "quotes") != NULL,
              "doldata: text: a quote of a message that does not exist is refused");
        memcpy(e, g_dol, g_size);
        put32(idx + 4 * 201, TEXT_UNITS - 1);
        put16(blob + 2 * (TEXT_UNITS - 1), 0x0041); /* no end mark in the last code */
        check(!port_doldata_decode(PDT_TEXT, e, g_size, buf, why, sizeof(why)), "doldata: text: a message that runs off the region is refused");
        memcpy(e, g_dol, g_size);
        s = get32(idx + 4 * 202);
        put16(blob + 2 * s, 0x4000 | 2);
        put16(blob + 2 * s + 2, 0x8000 | 202); /* message 202 quotes itself */
        check(!port_doldata_decode(PDT_TEXT, e, g_size, buf, why, sizeof(why)), "doldata: text: a message that quotes itself is refused");
        free(buf);
        free(e);
    }

    /* a DOL too short, and one whose sections do not hold the tables */
    {
        uint8_t small[0x100];

        memset(small, 0, sizeof(small));
        check(port_doldata_load(small, sizeof(small)) == 0 && port_doldata_counts(NULL) == 0 && !port_doldata_start_check(msg, sizeof(msg)),
              "doldata: an empty DOL gives no table, and the start check refuses it");
        check(port_doldata_load(g_dol, 0x50) == 0, "doldata: a cut-off DOL gives no table");
    }

    /* random damage inside the tables: never a crash, and every table that is taken passed its checks */
    {
        static const uint32_t areas[][2] = { { 0x80175540u, MONSTER_COUNT * 0x3A }, { 0x8015B230u, 20 * 0x990 }, { 0x80159118u, 53 * 0x8E },
                                             { 0x800ECAA0u, TEXT_COUNT * 4 }, { 0x800F157Cu, TEXT_UNITS * 2 }, { 0x8015B000u, 30 * 0x11 } };
        unsigned seed = 12345;
        int round, taken = 0;
        uint8_t* e = copy_dol();

        for (round = 0; round < 60; round++) {
            int k;

            memcpy(e, g_dol, g_size);
            for (k = 0; k < 40; k++) {
                int which;
                uint32_t off;

                seed = seed * 1103515245u + 12345u;
                which = (int)((seed >> 16) % 6);
                seed = seed * 1103515245u + 12345u;
                off = (seed >> 8) % areas[which][1];
                seed = seed * 1103515245u + 12345u;
                at(e, areas[which][0], areas[which][1])[off] = (uint8_t)(seed >> 16);
            }
            taken += port_doldata_load(e, g_size);
        }
        check(taken > 0, "doldata: 60 randomly damaged main.dols load without a crash (damaged tables are refused)");
        free(e);
    }
    free(d);
}

int port_selftest_doldata(void)
{
    failures = 0;
    test_sha1();
    if (!load_retail()) {
        printf("[selftest] doldata: no retail main.dol on the disc image: the decoder tests are skipped\n");
    } else {
        test_retail();
        test_changed();
        test_refusal();
        free(g_dol);
        g_dol = NULL;
    }
    /* back to the real state: the disc's main.dol as at start */
    port_doldata_reinit();
    apply_all();
    printf("[selftest] doldata: %d failure(s)\n", failures);
    return failures;
}
