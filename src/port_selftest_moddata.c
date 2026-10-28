/*
 * Self test of the data mods (stage 2): the TOML subset reader, the table field engine, the values of the tables against the
 * bytes of main.dol, the text bank overrides, the scan of a mod's data folder, the merge of several mods and a round trip of
 * every table through the dump. Synthetic files only (a scratch folder in the system's temp directory, removed afterwards); the tables and
 * the text bank are the game's own, and every test puts them back to the originals.
 * Called from port_selftest.c (--selftest).
 */
#include "port_loop.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_iostream.h>
#include <game/card.h>
#include <game/scene_def.h>

#include "dat_convert.h"
#include "port_data_tables.h"
#include "port_events.h"
#include "port_mods.h"
#include "port_mods_data.h"
#include "port_mods_fs.h"
#include "port_mods_layouts.h"
#include "port_mods_validate.h"
#include "port_text.h"
#include "port_toml.h"

/* the writable tables (port_data_tables.c) and the originals (card_tables.c, renamed) */
extern ArenaDef arena_defs[ARENA_DEF_COUNT];
extern StageTable stage_table;
extern MonsterDef monster_defs[MONSTER_CAP];
extern MarshalDef marshal_defs[MARSHAL_COUNT];
extern u16 exp_table[100];
extern GrowthRec monster_growth[12 * 20];
extern u8 marshal_growth[10][3];
extern u16 affinity_bonus[3][11][5];
extern u8 affinity_thresholds[5];
extern SkillDef skill_defs[SKILL_COUNT];
extern u16 monster_card_numbers[MONSTER_CAP + 1];

static int failures;

static void check(int ok, const char* what)
{
    printf("[selftest] %s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) {
        failures++;
    }
}

static char g_tmp[560];

/* ---- helpers -------------------------------------------------------------------------------------------------------- */

static int64_t geti(const char* path)
{
    int64_t v = -123456789;

    if (!port_data_get_int(path, &v)) {
        return -123456789;
    }
    return v;
}

/* Parses `text` as a data file and applies every entry straight to the tables and the text bank (no mod around it). Returns
 * the number of entries that were refused; the first reason is copied to `err`. */
static int apply_toml(const char* text, char* err, size_t err_size)
{
    PortToml doc;
    PortDataEditList l = { 0 };
    char e[300];
    int i, refused = 0;

    if (err != NULL) {
        err[0] = '\0';
    }
    if (!port_toml_parse(text, strlen(text), &doc, e, sizeof(e))) {
        if (err != NULL) {
            snprintf(err, err_size, "%s", e);
        }
        return 1000;
    }
    for (i = 0; i < doc.n_entries; i++) {
        const PortTomlEntry* en = &doc.entries[i];

        if (en->key[0] == '\0') {
            continue;
        }
        if (!port_data_resolve(en->table, en->key, &en->value, &l, e, sizeof(e))) {
            if (refused == 0 && err != NULL) {
                snprintf(err, err_size, "%s", e);
            }
            refused++;
        }
    }
    for (i = 0; i < l.n; i++) {
        if (l.v[i].kind == PORT_EDIT_FIELD) {
            port_data_apply_field(&l.v[i]);
        } else {
            port_text_set_ex((int)l.v[i].ivalue, l.v[i].text, l.v[i].codes, l.v[i].n_codes, l.v[i].wide);
        }
    }
    port_data_edits_free(&l);
    port_toml_free(&doc);
    return refused;
}

static int refused_with(const char* text, const char* needle)
{
    char err[300];
    int r = apply_toml(text, err, sizeof(err));

    port_data_tables_reset();
    port_text_reset();
    return r > 0 && strstr(err, needle) != NULL;
}

static void put_file_raw(const char* rel, const void* data, size_t n)
{
    char path[900];
    char* slash;
    SDL_IOStream* io;

    snprintf(path, sizeof(path), "%s/%s", g_tmp, rel);
    slash = strrchr(path, '/');
    if (slash != NULL) {
        *slash = '\0';
        SDL_CreateDirectory(path);
        *slash = '/';
    }
    io = SDL_IOFromFile(path, "wb");
    if (io != NULL) {
        if (n > 0) {
            SDL_WriteIO(io, data, n);
        }
        SDL_CloseIO(io);
    }
}

static void put_file(const char* rel, const char* text)
{
    put_file_raw(rel, text, strlen(text));
}

static int toml_fails(const char* text, const char* needle)
{
    PortToml t;
    char err[200];
    int ok = port_toml_parse(text, strlen(text), &t, err, sizeof(err));

    if (ok) {
        port_toml_free(&t);
        return 0;
    }
    return needle == NULL || strstr(err, needle) != NULL;
}

/* ---- the TOML reader ------------------------------------------------------------------------------------------------ */

static void test_toml(void)
{
    static const char good[] =
        "# a comment\n"
        "top = 1\n"
        "\n"
        "[monster.42]   # trailing comment\n"
        "base_hp = 1_200\n"
        "hex = 0x1F\n"
        "neg = -5\n"
        "oct = 0o17\n"
        "bin = 0b101\n"
        "f = 2.5\n"
        "e = 1e3\n"
        "nf = -0.25\n"
        "flag = true\n"
        "s = \"a\\tb\\n\\u0041\\\"\"\n"
        "lit = 'C:\\x'\n"
        "arr = [1, 2,\n"
        "   3, # inside\n"
        "   4,\n"
        "]\n"
        "trait . 1 . kind = 3\n"
        "[0x2A]\n";
    PortToml t;
    char err[200];
    int i;
    const PortTomlEntry* e;

    check(port_toml_parse(good, sizeof(good) - 1, &t, err, sizeof(err)) == 1, "toml: a document with every supported form parses");
    if (t.n_entries == 16) {
        e = &t.entries[0];
        check(strcmp(e->table, "") == 0 && strcmp(e->key, "top") == 0 && e->value.kind == PTOML_INT && e->value.i == 1 && e->line == 2,
              "toml: a key before any header is in the root table, with its line number");
        e = &t.entries[1];
        check(strcmp(e->table, "monster.42") == 0 && e->key[0] == '\0', "toml: a [dotted.header] is an entry with an empty key");
        for (i = 0; i < t.n_entries; i++) {
            if (strcmp(t.entries[i].key, "base_hp") == 0) {
                check(t.entries[i].value.kind == PTOML_INT && t.entries[i].value.i == 1200, "toml: 1_200 is the integer 1200");
            } else if (strcmp(t.entries[i].key, "hex") == 0) {
                check(t.entries[i].value.i == 31, "toml: 0x1F is 31");
            } else if (strcmp(t.entries[i].key, "neg") == 0) {
                check(t.entries[i].value.i == -5, "toml: a negative integer");
            } else if (strcmp(t.entries[i].key, "oct") == 0) {
                check(t.entries[i].value.i == 15, "toml: 0o17 is 15");
            } else if (strcmp(t.entries[i].key, "bin") == 0) {
                check(t.entries[i].value.i == 5, "toml: 0b101 is 5");
            } else if (strcmp(t.entries[i].key, "f") == 0) {
                check(t.entries[i].value.kind == PTOML_FLOAT && t.entries[i].value.f == 2.5, "toml: 2.5 is a float");
            } else if (strcmp(t.entries[i].key, "e") == 0) {
                check(t.entries[i].value.kind == PTOML_FLOAT && t.entries[i].value.f == 1000.0, "toml: 1e3 is a float");
            } else if (strcmp(t.entries[i].key, "nf") == 0) {
                check(t.entries[i].value.kind == PTOML_FLOAT && t.entries[i].value.f == -0.25, "toml: -0.25 is a float");
            } else if (strcmp(t.entries[i].key, "flag") == 0) {
                check(t.entries[i].value.kind == PTOML_BOOL && t.entries[i].value.i == 1, "toml: true is a boolean");
            } else if (strcmp(t.entries[i].key, "s") == 0) {
                check(t.entries[i].value.kind == PTOML_STR && strcmp(t.entries[i].value.s, "a\tb\nA\"") == 0, "toml: the escapes \\t \\n \\u0041 \\\" in a basic string");
            } else if (strcmp(t.entries[i].key, "lit") == 0) {
                check(t.entries[i].value.kind == PTOML_STR && strcmp(t.entries[i].value.s, "C:\\x") == 0, "toml: a 'literal string' keeps its backslash");
            } else if (strcmp(t.entries[i].key, "arr") == 0) {
                check(t.entries[i].value.kind == PTOML_ARRAY && t.entries[i].value.n_items == 4 && t.entries[i].value.items[3].i == 4 &&
                          t.entries[i].line == 16,
                      "toml: an array over several lines with a comment and a trailing comma");
            } else if (strcmp(t.entries[i].key, "trait.1.kind") == 0) {
                check(t.entries[i].value.i == 3, "toml: a dotted key with spaces around the dots");
            }
        }
        check(strcmp(t.entries[t.n_entries - 1].table, "0x2A") == 0, "toml: a header made of a hex-looking bare key");
    } else {
        check(0, "toml: the document yields its entries");
    }
    port_toml_free(&t);

    check(toml_fails("a = 1\na = 2\n", "twice") && toml_fails("a = 1\na = 2\n", "line 2"), "toml: a key set twice is an error that names the line");
    check(toml_fails("[x]\n[x]\n", "defined twice"), "toml: a table defined twice is an error");
    check(toml_fails("[[x]]\n", "arrays of tables"), "toml: arrays of tables are refused");
    check(toml_fails("a = { b = 1 }\n", "inline tables"), "toml: inline tables are refused");
    check(toml_fails("a = \"\"\"x\"\"\"\n", "multi-line"), "toml: multi-line strings are refused");
    check(toml_fails("a = [[1], [2]]\n", "nested arrays"), "toml: nested arrays are refused");
    check(toml_fails("a = 1979-05-27\n", NULL), "toml: dates are refused");
    check(toml_fails("a = nan\n", "nan and inf") && toml_fails("a = inf\n", "nan and inf"), "toml: nan and inf are refused");
    check(toml_fails("\"a\" = 1\n", "quoted keys"), "toml: quoted keys are refused");
    check(toml_fails("a = \"x\n", "unterminated"), "toml: an unterminated string is an error");
    check(toml_fails("a = [1, 2\n", "unterminated array"), "toml: an unterminated array is an error");
    check(toml_fails("a = 1 2\n", "unexpected text"), "toml: text after a value is an error");
    check(toml_fails("a 1\n", "expected '='"), "toml: a missing '=' is an error");
    check(toml_fails("a = 0x\n", NULL) && toml_fails("a = 1_\n", "'_'") && toml_fails("a = 01\n", "leading zeros"), "toml: bad numbers are refused");
    check(toml_fails("a = 99999999999999999999\n", "too large"), "toml: an integer past 64 bits is refused");
    check(toml_fails("a = \"\\q\"\n", "unknown escape"), "toml: an unknown escape is refused");
    check(toml_fails("a = \"\\u0000\"\n", "valid character"), "toml: \\u0000 is refused");
    check(toml_fails("a = 1\n\n\nb = ?\n", "line 4"), "toml: the error names the line of the problem, after blank lines");
    {
        static const char bom[] = "\xEF\xBB\xBF" "a = 1\r\n[t]\r\nb = 2\r\n";

        check(port_toml_parse(bom, sizeof(bom) - 1, &t, err, sizeof(err)) == 1 && t.n_entries == 3, "toml: a BOM and Windows line ends are fine");
    }
    port_toml_free(&t);
}

/* ---- the table engine ----------------------------------------------------------------------------------------------- */

static void test_tables(void)
{
    char err[300];
    int64_t before;
    float f0;

    port_data_tables_init();
    port_data_tables_reset();

    /* plain members and ranges */
    before = geti("monster.5.base_hp");
    check(before > 0, "tables: monster 5's base_hp can be read by its path");
    check(apply_toml("[monster.5]\nbase_hp = 1234\nbase_atk = 4321\nsize_x = 65535\n", err, sizeof(err)) == 0 && geti("monster.5.base_hp") == 1234 &&
              geti("monster.5.base_atk") == 4321 && geti("monster.5.size_x") == 65535,
          "tables: u16 members are set by name");
    port_data_tables_reset();
    check(geti("monster.5.base_hp") == before, "tables: a reset puts the original value back");

    /* bit-fields */
    check(apply_toml("[monster.7]\ngrowth_class = 3\nslot_mask = 5\nenergy = 12\nspeed = 4\nfx_module = 298\nfx_arg = 9\n", err, sizeof(err)) == 0 &&
              monster_defs[7].growth_class == 3 && monster_defs[7].slot_mask == 5 && monster_defs[7].energy == 12 && monster_defs[7].speed == 4 &&
              monster_defs[7].fxm.w.fx_module == 298 && monster_defs[7].fxm.b.fx_arg == 9,
          "tables: bit-fields are set through the compiler's own members (growth_class, slot_mask, energy, speed, fx_module, fx_arg)");
    check(monster_defs[7].fxm.w.fx_module == 298 && monster_defs[7].fxm.b.fx_arg == 9, "tables: fx_module and fx_arg do not disturb each other");
    port_data_tables_reset();

    /* arrays, nested members */
    check(apply_toml("[monster.9]\naff = [11, 22, 33]\ntrait.1.kind = 3\ntrait.1.value = 1200\ntrait.2.req_level = 50\nfx.eff_val = 777\npas.value = 321\n"
                     "anim_win = [1, 2, 3, 4]\n",
                     err, sizeof(err)) == 0 &&
              monster_defs[9].aff[0] == 11 && monster_defs[9].aff[2] == 33 && monster_defs[9].trait[1].kind == 3 && monster_defs[9].trait[1].value == 1200 &&
              monster_defs[9].trait[2].req_level == 50 && monster_defs[9].fx.eff_val == 777 && monster_defs[9].pas.value == 321 &&
              monster_defs[9].anim_win[0][0] == 1 && monster_defs[9].anim_win[1][1] == 4,
          "tables: arrays (aff), nested members (trait.1.kind, fx.eff_val, pas.value) and a 2x2 array (anim_win) are set by name");
    check(apply_toml("[monster.9]\naff.1 = 99\nanim_win.1 = [8, 9]\n", err, sizeof(err)) == 0 && monster_defs[9].aff[1] == 99 && monster_defs[9].anim_win[1][0] == 8,
          "tables: one element of an array by index (aff.1 = 99), a row of a 2-D array (anim_win.1 = [8, 9])");
    check(apply_toml("[monster.9.trait.0]\nkind = 7\n", err, sizeof(err)) == 0 && monster_defs[9].trait[0].kind == 7,
          "tables: the member path may continue in the section name ([monster.9.trait.0])");
    port_data_tables_reset();

    /* card numbers (a member kept in another array) */
    check(apply_toml("[monster.12]\ncard_number = 4242\n", err, sizeof(err)) == 0 && monster_card_numbers[12] == 4242 && geti("monster.12.card_number") == 4242,
          "tables: a monster's card number lives in the card number table and is set as monster.N.card_number");
    port_data_tables_reset();

    /* the other tables */
    check(apply_toml("[marshal.2]\ngrowth_class = 4\nstat_a = 7\nability = 9\n[skill.3]\nprice = 321\nvalue = 77\nmax_uses = 5\n", err, sizeof(err)) == 0 &&
              marshal_defs[2].growth_class == 4 && marshal_defs[2].stat_a == 7 && marshal_defs[2].ability == 9 && skill_defs[3].price == 321 &&
              skill_defs[3].value == 77 && skill_defs[3].max_uses == 5,
          "tables: marshals and skill cards");
    check(apply_toml("[growth.3.5]\nmin = 9\nmax = 99\n[exp]\nlevel.5 = 777\n[marshal_growth.2]\nperiod = [4, 5, 6]\n[affinity.1.4]\nbonus = [1, 2, 3, 4, 5]\n"
                     "[affinity_thresholds]\nvalue.2 = 33\n",
                     err, sizeof(err)) == 0 &&
              monster_growth[3 * 20 + 5].min == 9 && monster_growth[3 * 20 + 5].max == 99 && exp_table[4] == 777 && marshal_growth[2][1] == 5 &&
              affinity_bonus[1][4][2] == 3 && affinity_thresholds[2] == 33,
          "tables: growth rows (two ids), experience by level (level.5 is element 4), marshal growth, affinity bonuses, thresholds");
    check(apply_toml("[exp]\nlevel = [1,2,3]\n", err, sizeof(err)) != 0 && strstr(err, "needs 100 values") != NULL, "tables: an array of the wrong length is refused with the expected count");
    port_data_tables_reset();

    /* arenas and stages: floats, colours, nested arrays of structs */
    f0 = arena_defs[2].env[1].fog_start;
    check(apply_toml("[arena.2]\nenv.1.fog_start = 123.5\nenv.1.fog_color = [1, 2, 3, 255]\nenv.0.light.3.pos = [1.5, -2, 3.25]\nplace.4.model_id = 77\n"
                     "place.4.rot_deg = [10, -20, 30]\ncam_pos_a.2.1 = [5.5, 6.5, 7.5]\ncursor_mask.1 = 0x155\ncam_max = 9.5\n",
                     err, sizeof(err)) == 0 &&
              arena_defs[2].env[1].fog_start == 123.5f && arena_defs[2].env[1].fog_color.g == 2 && arena_defs[2].env[0].light[3].pos.y == -2.0f &&
              arena_defs[2].env[0].light[3].pos.z == 3.25f && arena_defs[2].place[4].model_id == 77 && arena_defs[2].place[4].rot_deg[1] == -20 &&
              arena_defs[2].cam_pos_a[2][1].y == 6.5f && arena_defs[2].cursor_mask[1] == 0x155 && arena_defs[2].cam_max == 9.5f,
          "tables: arenas (floats, a colour, a light's vector, placements, the camera paths, masks)");
    check(apply_toml("[stage.26]\nplace.19.model_id = 5\nenv.2.fog_end = 55.0\nenv.2.light.7.flags = 0x21\n", err, sizeof(err)) == 0 &&
              stage_table.stage[26].place[19].model_id == 5 && stage_table.stage[26].env[2].fog_end == 55.0f && stage_table.stage[26].env[2].light[7].flags == 0x21,
          "tables: stages (the last placement and light of the last stage)");
    port_data_tables_reset();
    check(arena_defs[2].env[1].fog_start == f0, "tables: a reset puts a float back");

    /* what is refused, and how it says so */
    check(refused_with("[monster.200]\nbase_hp = 1\n", "does not exist") && refused_with("[monster.200]\nbase_hp = 1\n", "187 entries"),
          "tables: a monster id past the table is refused with the table's size");
    check(refused_with("[monster.0xBB]\nbase_hp = 1\n", "does not exist"), "tables: id 0xBB (the 'none' marker) is not a monster of the table");
    check(refused_with("[monster]\nbase_hp = 1\n", "not an id number") && refused_with("[monster]\nbase_hp = 1\n", "1 id(s)"),
          "tables: a section without the id is refused and says how many ids the table takes");
    check(refused_with("[monster.x]\nbase_hp = 1\n", "not an id number"), "tables: a section with a non-number id is refused");
    check(refused_with("[monster.1]\nbase_hp = 70000\n", "out of range") && refused_with("[monster.1]\nbase_hp = -1\n", "out of range"), "tables: u16 range");
    check(refused_with("[monster.1]\ngrowth_class = 12\n", "0 to 11"), "tables: growth_class beyond the 12 rows of the growth table is refused");
    check(refused_with("[monster.1]\nenergy = 13\n", "out of range") && refused_with("[monster.1]\nspeed = 5\n", "out of range"), "tables: energy and speed ranges");
    check(refused_with("[monster.1]\nfx_module = 4096\n", "out of range"), "tables: a 12-bit bit-field takes at most 4095");
    check(refused_with("[monster.1]\nbase_hp = 1.5\n", "needs an integer") && refused_with("[monster.1]\nbase_hp = \"x\"\n", "needs an integer"), "tables: a float or a string for an integer member is refused");
    check(refused_with("[monster.1]\nhp = 5\n", "no member \"hp\"") && refused_with("[monster.1]\nhp = 5\n", "base_hp"), "tables: an unknown member is refused and the real names are listed");
    check(refused_with("[monster.1]\nbase_hp.3 = 5\n", "no member \"3\""), "tables: an index on a plain member is refused");
    check(refused_with("[monster.1]\naff = 5\n", "array of 3") && refused_with("[monster.1]\naff.3 = 5\n", "out of range") &&
              refused_with("[monster.1]\naff = [1, 2]\n", "needs 3 values"),
          "tables: arrays need an index or the right number of values");
    check(refused_with("[monster.1]\ntrait = 5\n", "needs an index"), "tables: a struct array without an index is refused");
    check(refused_with("[monster.1]\ntrait.3.kind = 1\n", "out of range"), "tables: a struct array index past the end is refused");
    check(apply_toml("[monster.1]\ntrait.1.kind = 255\n", err, sizeof(err)) == 0 && refused_with("[monster.1]\ntrait.1.kind = 256\n", "out of range"),
          "tables: a trait kind is a byte");
    check(refused_with("[arena.20]\ncam_max = 1\n", "does not exist") && refused_with("[stage.27]\nplace.0.model_id = 1\n", "does not exist"), "tables: arena 20 and stage 27 do not exist");
    check(refused_with("[arena.1]\ncam_max = 1e39\n", "usable float") && refused_with("[arena.1]\ncam_max = \"x\"\n", "needs a number"), "tables: float checks");
    check(refused_with("[widgets.1]\nx = 1\n", "unknown table") && refused_with("[widgets.1]\nx = 1\n", "monster"), "tables: an unknown table is refused and the real names are listed");
    check(refused_with("x = 1\n", "outside any [table]"), "tables: a key before any section is refused");
    check(refused_with("[growth.12.0]\nmin = 1\n", "does not exist") && refused_with("[growth.1]\nmin = 1\n", "2 id(s)"), "tables: two-level ids");
    check(refused_with("[exp]\nlevel.0 = 1\n", "out of range") && refused_with("[exp]\nlevel.101 = 1\n", "out of range"), "tables: experience levels run from 1 to 100");
    check(apply_toml("[monster.0xB6]\nspecial1_desc = \"x\"\n", err, sizeof(err)) == 0 && refused_with("[monster.0xB7]\nspecial1_desc = \"x\"\n", "ids 0..182"),
          "tables: description texts exist for ids up to 0xB6 only");
    port_data_tables_reset();
    port_text_reset();
}

/* ---- host layout ---------------------------------------------------------------------------------------------------- */

static uint16_t be16(const uint8_t* p)
{
    return (uint16_t)((p[0] << 8) | p[1]);
}

/*
 * Table values. card_tables.c is typed (real values for every member, the same source for the console and the host), so the
 * tables the game reads must hold exactly what the console reads from the bytes of main.dol. The user's main.dol is
 * read here (PORT_SELFTEST_DOL, or orig/GYFEA4/sys/main.dol of the source tree this file was compiled from) and every
 * member of every MonsterDef, MarshalDef and SkillDef, and the plain tables, is compared with the big-endian bytes (bit-fields
 * from the top of their byte or halfword, as CodeWarrior allocates them). Without a DOL only the invariants are checked.
 */
static uint8_t* g_dol;
static size_t g_dol_size;

static void dol_load(void)
{
    static const char tail[] = "port/src/port_selftest_moddata.c";
    const char* env = getenv("PORT_SELFTEST_DOL");
    char path[1100];
    size_t n;
    FILE* f;

    if (env != NULL && env[0] != '\0') {
        snprintf(path, sizeof(path), "%s", env);
    } else {
        const char* file = __FILE__;
        size_t fl = strlen(file), tl = sizeof(tail) - 1;

        if (fl < tl || fl - tl + 32 > sizeof(path)) {
            return;
        }
        memcpy(path, file, fl - tl);
        snprintf(path + fl - tl, sizeof(path) - (fl - tl), "orig/GYFEA4/sys/main.dol");
    }
    f = fopen(path, "rb");
    if (f == NULL) {
        return;
    }
    fseek(f, 0, SEEK_END);
    n = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    g_dol = (uint8_t*)malloc(n);
    if (g_dol != NULL && fread(g_dol, 1, n, f) != n) {
        free(g_dol);
        g_dol = NULL;
    }
    g_dol_size = g_dol != NULL ? n : 0;
    fclose(f);
}

static uint32_t be32(const uint8_t* p);

/* The bytes of main.dol at a GameCube address (n bytes), or NULL when no section holds them. */
static const uint8_t* dol_at(uint32_t addr, uint32_t n)
{
    int s;

    if (g_dol == NULL || g_dol_size < 0xE0) {
        return NULL;
    }
    for (s = 0; s < 18; s++) {
        uint32_t off = be32(g_dol + 4 * s), a = be32(g_dol + 0x48 + 4 * s), sz = be32(g_dol + 0x90 + 4 * s);

        if (sz != 0 && addr >= a && addr + n <= a + sz && (size_t)off + (addr - a) + n <= g_dol_size) {
            return g_dol + off + (addr - a);
        }
    }
    return NULL;
}

static uint32_t be32(const uint8_t* p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static int g_tv_members;

#define TV(cond)                                                                                                       \
    do {                                                                                                               \
        g_tv_members++;                                                                                                \
        if (!(cond)) {                                                                                                 \
            bad++;                                                                                                     \
        }                                                                                                              \
    } while (0)

static int table_bad_monster(const MonsterDef* d, const uint8_t* b)
{
    int bad = 0, k;

    TV(d->class_id == (b[0] >> 4));
    TV(d->growth_class == (b[0] & 0xF));
    TV(d->slot_mask == (b[1] >> 4));
    TV(d->energy == (b[1] & 0xF));
    TV(d->move_kind == (b[2] >> 4));
    TV(d->speed == (b[2] & 0xF));
    TV(d->size_class == b[3]);
    TV(d->luck == b[4]);
    TV(d->initiative == b[5]);
    TV(d->aff[0] == b[6] && d->aff[1] == b[7] && d->aff[2] == b[8]);
    TV(d->unk9 == b[9]);
    TV(d->book_order == b[10]);
    TV(d->alpha_order == b[11]);
    TV(d->fxm.w.fx_module == (be16(b + 0x0C) >> 4));
    TV(d->fxm.w.unkC_lo == (b[0x0D] & 0xF));
    TV(d->fxm.b.fx_arg == (b[0x0D] & 0xF)); /* the byte view of the argument reads the same bits */
    TV(d->base_hp == be16(b + 0x0E));
    TV(d->base_atk == be16(b + 0x10));
    TV(d->base_def == be16(b + 0x12));
    TV(d->size_x == be16(b + 0x14) && d->size_y == be16(b + 0x16) && d->size_z == be16(b + 0x18));
    for (k = 0; k < 4; k++) {
        TV(d->anim_win[k >> 1][k & 1] == be16(b + 0x1A + 2 * k));
    }
    TV(d->pas.req_level == b[0x22] && d->pas.kind == b[0x23] && d->pas.value == be16(b + 0x24));
    TV(d->fx.req_level == b[0x26] && d->fx.target_kind == b[0x27] && d->fx.target_mode == b[0x28] && d->fx.eff_up == b[0x29]);
    TV(d->fx.eff_val == be16(b + 0x2A) && d->fx.eff_val2 == be16(b + 0x2C));
    for (k = 0; k < 3; k++) {
        TV(d->trait[k].req_level == b[0x2E + 4 * k] && d->trait[k].kind == b[0x2E + 4 * k + 1]);
        TV(d->trait[k].value == be16(b + 0x2E + 4 * k + 2));
    }
    return bad;
}

static int table_bad_marshal(const MarshalDef* d, const uint8_t* b)
{
    int bad = 0;

    TV(d->growth_class == (b[0] >> 4) && d->stat_a == (b[0] & 0xF));
    TV(d->stat_b == (b[1] >> 4) && d->stat_c == (b[1] & 0xF));
    TV(d->aff[0] == b[2] && d->aff[1] == b[3] && d->aff[2] == b[4]);
    TV(d->unk5 == b[5] && d->ability_level == b[6] && d->ability == b[7]);
    TV(d->unk8[0] == b[8] && d->unk8[1] == b[9]);
    return bad;
}

static int table_bad_skill(const SkillDef* d, const uint8_t* b)
{
    int bad = 0;

    TV(d->req_level == b[0]);
    TV(d->category == (b[1] >> 4) && d->target_mode == (b[1] & 0xF));
    TV(d->effect == b[2] && d->sub_effect == b[3]);
    TV(d->value == be16(b + 4) && d->value2 == be16(b + 6));
    TV(d->start_stock == (be16(b + 8) >> 15) && d->price == (be16(b + 8) & 0x7FFF));
    TV(d->refill_price == (be16(b + 0x0A) >> 3) && d->max_uses == (be16(b + 0x0A) & 7));
    TV(d->fxm.w.fx_module == (be16(b + 0x0C) >> 4));
    TV(d->fxm.w.unkC_lo == (b[0x0D] & 0xF) && d->fxm.b.fx_arg == (b[0x0D] & 0xF));
    return bad;
}

static int table_bad_u16(const u16* t, const uint8_t* b, int n)
{
    int bad = 0, i;

    for (i = 0; i < n; i++) {
        TV(t[i] == be16(b + 2 * i));
    }
    return bad;
}

static int table_bad_u8(const u8* t, const uint8_t* b, int n)
{
    int bad = 0, i;

    for (i = 0; i < n; i++) {
        TV(t[i] == b[i]);
    }
    return bad;
}

static void test_table_values(void)
{
    int i;
    int none = 0, arg_alias_bad = 0, bad_m = 0, bad_mar = 0, bad_s = 0, bad_p = 0;
    const uint8_t* raw;

    port_data_tables_init();
    port_data_tables_reset();
    g_tv_members = 0;
    dol_load();
    for (i = 0; i < MONSTER_COUNT; i++) {
        none += monster_defs[i].fxm.w.fx_module == 0xFFF;
        arg_alias_bad += monster_defs[i].fxm.b.fx_arg != monster_defs[i].fxm.w.unkC_lo;
    }
    for (i = 0; i < SKILL_COUNT; i++) {
        arg_alias_bad += skill_defs[i].fxm.b.fx_arg != skill_defs[i].fxm.w.unkC_lo;
    }
    check(none > 50, "table values: most monsters have no special-attack module (fx_module 0xFFF = none), as on the console");
    check(arg_alias_bad == 0, "table values: the byte view of the module argument (b.fx_arg) reads the same bits as the halfword view (w.unkC_lo)");
    {
        int k, found = 0;

        for (i = 0; i < MONSTER_COUNT; i++) {
            for (k = 0; k < 3; k++) {
                found += monster_defs[i].trait[k].kind == 3 && monster_defs[i].trait[k].value == 1200;
            }
        }
        check(monster_defs[0].fxm.w.fx_module == 0xFFF && found > 0,
              "table values: monster 0 has no module (0xFFF, was 0xFF byte-swapped) and some trait is a +1200 attack bonus (was 45,060)");
    }
    if (g_dol == NULL || dol_at(0x80175540, MONSTER_COUNT * 0x3A) == NULL) {
        printf("[selftest] table values: no main.dol found (set PORT_SELFTEST_DOL): the member-by-member comparison is skipped\n");
        free(g_dol);
        g_dol = NULL;
        return;
    }
    raw = dol_at(0x80175540, MONSTER_COUNT * 0x3A);
    for (i = 0; i < MONSTER_COUNT; i++) {
        bad_m += table_bad_monster(&monster_defs[i], raw + 0x3A * i);
    }
    check(bad_m == 0, "table values: every member of all 187 monsters reads what the console reads from the bytes of main.dol");
    raw = dol_at(0x80177F9E, MARSHAL_COUNT * 0xA);
    for (i = 0; raw != NULL && i < MARSHAL_COUNT; i++) {
        bad_mar += table_bad_marshal(&marshal_defs[i], raw + 0xA * i);
    }
    check(raw != NULL && bad_mar == 0, "table values: every member of all 57 marshals reads what the console reads from main.dol");
    raw = dol_at(0x801788BE, SKILL_COUNT * 0xE);
    for (i = 0; raw != NULL && i < SKILL_COUNT; i++) {
        bad_s += table_bad_skill(&skill_defs[i], raw + 0xE * i);
    }
    check(raw != NULL && bad_s == 0, "table values: every member of all 61 skill cards reads what the console reads from main.dol");
    raw = dol_at(0x801781D8, 200);
    bad_p += raw == NULL ? 1 : table_bad_u16(exp_table, raw, 100);
    raw = dol_at(0x8017876E, 330);
    bad_p += raw == NULL ? 1 : table_bad_u16(&affinity_bonus[0][0][0], raw, 165);
    raw = dol_at(0x80179092, 2 * 0xBC);
    /* PC layout: the retail monsters' card numbers, then the blank card (the console's entry 0xBB) at MONSTER_NONE (port_data_tables.c) */
    bad_p += raw == NULL ? 1 : table_bad_u16(monster_card_numbers, raw, MONSTER_COUNT) + table_bad_u16(&monster_card_numbers[MONSTER_NONE], raw + 2 * MONSTER_COUNT, 1);
    raw = dol_at(0x801782A0, 5 * 240);
    bad_p += raw == NULL ? 1 : table_bad_u8((const u8*)monster_growth, raw, 5 * 240);
    raw = dol_at(0x80178750, 30);
    bad_p += raw == NULL ? 1 : table_bad_u8(&marshal_growth[0][0], raw, 30);
    raw = dol_at(0x801788B8, 5);
    bad_p += raw == NULL ? 1 : table_bad_u8(affinity_thresholds, raw, 5);
    check(bad_p == 0, "table values: experience, growth, marshal growth, affinity bonuses and thresholds and the card numbers equal main.dol's");
    printf("[selftest] table values: %d members compared with main.dol\n", g_tv_members);
    free(g_dol);
    g_dol = NULL;
}

/* ---- the text bank -------------------------------------------------------------------------------------------------- */

static void test_text(void)
{
    char buf[400], why[200];
    uint16_t codes[300];
    int n, plain = 0, msg, ref_msg = -1, ref_target = -1, i;

    port_text_init();
    port_text_reset();
    check(port_text_message_count() == 4791, "text: the bank has 4791 messages");
    n = port_text_decode(183, buf, sizeof(buf), &plain);
    check(n > 3 && plain, "text: message 183 (monster 0's name) decodes to plain ASCII through the game's own base glyphs");

    check(port_text_check("Hello World. 0123 !\"#%&'()*+,-./:;<=>?@[\\]^_`{|}~", why, sizeof(why)) && port_text_check("two\nlines", why, sizeof(why)),
          "text: ASCII and a line break pass the check");
    check(!port_text_check("", why, sizeof(why)) && strstr(why, "empty") != NULL, "text: an empty text is refused");
    check(!port_text_check("caf\xC3\xA9", why, sizeof(why)) && strstr(why, "outside ASCII") != NULL, "text: a non-ASCII character is refused with a reason");
    check(!port_text_check("tab\there", why, sizeof(why)) && strstr(why, "control character") != NULL, "text: a control character is refused");
    {
        char longtext[300];

        memset(longtext, 'x', 260);
        longtext[260] = '\0';
        check(!port_text_check(longtext, why, sizeof(why)) && strstr(why, "250") != NULL, "text: more than 250 characters is refused");
    }

    check(port_text_set(200, "Test Dragon", NULL, 0) == 1, "text: a message can be replaced");
    n = port_text_decode(200, buf, sizeof(buf), &plain);
    check(n == 11 && plain && strcmp(buf, "Test Dragon") == 0, "text: the replacement decodes to the same text");
    n = port_text_codes(200, codes, 300);
    check(n == 11, "text: the game's own decoder (text_get_message) expands the replacement to 11 glyph codes");
    port_text_set(201, "Line one\nLine two", NULL, 0);
    port_text_decode(201, buf, sizeof(buf), &plain);
    check(strcmp(buf, "Line one\nLine two") == 0, "text: \\n becomes the game's newline glyph and comes back as \\n");
    check(port_text_set(1, "x", NULL, 0) == 0 && port_text_set(3, "x", NULL, 0) == 0 && port_text_set(port_text_total_count(), "x", NULL, 0) == 0 && port_text_set(-1, "x", NULL, 0) == 0,
          "text: messages 0..3 (control messages) and ids outside the bank cannot be replaced");
    {
        uint16_t raw[3] = { 0x2001, 0x2002, 0x2003 };

        check(port_text_set(202, NULL, raw, 3) == 1 && port_text_codes(202, codes, 300) == 3 && codes[0] == 0x2001 && codes[2] == 0x2003,
              "text: raw glyph codes can be given instead of a text");
    }
    /* many replacements fit; the spare room ends with a refusal, not a crash */
    {
        int fitted = 0;

        for (i = 0; i < 2000; i++) {
            if (port_text_set(300 + (i % 100), "A message of moderate length for the capacity test, repeated.", NULL, 0)) {
                fitted++;
            }
        }
        check(fitted == 2000, "text: 2000 replacements of 63 glyphs fit in the spare room");
    }
    port_text_reset();
    n = port_text_decode(200, buf, sizeof(buf), &plain);
    check(strcmp(buf, "Test Dragon") != 0, "text: a reset brings the original message back");

    /* a message that quotes another message (a reference node; the retail bank has none, the decoder supports them) shows the replacement:
     * build one by hand in the blob: message 211 = "expand 4 u16 of message 210 from its start" */
    {
        extern u32 port_msg_index[];
        extern u16 port_msg_blob[];
        uint16_t a[10], b2[10];
        int na, nb;

        port_text_set(210, "ABCDEFG", NULL, 0);
        port_text_set(211, "placeholder", NULL, 0);
        port_msg_blob[port_msg_index[211]] = 0x4000 | 4;
        port_msg_blob[port_msg_index[211] + 1] = 0x8000 | 210;
        na = port_text_codes(211, a, 10);
        nb = port_text_codes(210, b2, 10);
        check(na == 4 && nb == 7 && memcmp(a, b2, 4 * sizeof(uint16_t)) == 0, "text: a reference node expands the first 4 glyphs of the message it names");
        port_text_set(210, "XYZW12345", NULL, 0);
        na = port_text_codes(211, a, 10);
        nb = port_text_codes(210, b2, 10);
        check(na == 4 && nb == 9 && memcmp(a, b2, 4 * sizeof(uint16_t)) == 0, "text: and follows the message when it is replaced");
        port_text_reset();
        check(port_text_codes(211, a, 10) != 4 || memcmp(a, b2, 4 * sizeof(uint16_t)) != 0, "text: a reset also removes the hand-made reference");
    }
    (void)ref_msg;
    (void)ref_target;
    (void)msg;
}

/* ---- text edits through the field tables ------------------------------------------------------------------------------ */

static void test_text_aliases(void)
{
    char err[300], buf[300];
    int plain;

    port_data_tables_reset();
    port_text_reset();
    check(apply_toml("[monster.5]\nname = \"Sea Titan\"\ntrait.1.name = \"Tidal\"\nspecial1_name = \"Wave\"\nspecial2_desc = \"A big wave.\\nIt hurts.\"\n"
                     "[marshal.1]\nname = \"Captain Test\"\n[skill.2]\nname = \"Potion\"\n[text]\n10 = \"CUSTOM\"\n",
                     err, sizeof(err)) == 0,
          "text: names through the tables (monster.N.name, trait.N.name, special names and descriptions, marshal and skill names) and [text] ids");
    port_text_decode(5 + 0xB7, buf, sizeof(buf), &plain);
    check(strcmp(buf, "Sea Titan") == 0, "text: monster.5.name replaces message 0xB7 + 5");
    port_text_decode(5 * 3 + 1 + 0x321, buf, sizeof(buf), &plain);
    check(strcmp(buf, "Tidal") == 0, "text: monster.5.trait.1.name replaces message 5 * 3 + 1 + 0x321");
    port_text_decode(5 + 0x1AB, buf, sizeof(buf), &plain);
    check(strcmp(buf, "Wave") == 0, "text: monster.5.special1_name replaces message 5 + 0x1AB");
    port_text_decode(5 + 0x747, buf, sizeof(buf), &plain);
    check(strcmp(buf, "A big wave.\nIt hurts.") == 0, "text: monster.5.special2_desc replaces message 5 + 0x747, with its line break");
    port_text_decode(1 + 0x172, buf, sizeof(buf), &plain);
    check(strcmp(buf, "Captain Test") == 0, "text: marshal.1.name replaces message 0x172 + 1");
    port_text_decode(2 + 0x552, buf, sizeof(buf), &plain);
    check(strcmp(buf, "Potion") == 0, "text: skill.2.name replaces message 0x552 + 2");
    port_text_decode(10, buf, sizeof(buf), &plain);
    check(strcmp(buf, "CUSTOM") == 0, "text: [text] 10 replaces message 10");
    check(refused_with("[text]\n2 = \"x\"\n", "control messages") && refused_with("[text]\n9999 = \"x\"\n", "does not exist") &&
              refused_with("[text]\n10 = \"caf\xC3\xA9\"\n", "outside ASCII") && refused_with("[text]\n10 = 5\n", "needs a string") &&
              refused_with("[text]\nname = \"x\"\n", "message ids") && refused_with("[text]\n10 = []\n", "1 to 255"),
          "text: refusals ([text] ids 0..3, ids past the bank, non-ASCII, wrong type, a name instead of an id, empty glyph codes)");
    check(apply_toml("[text]\n11 = [8193, 8194]\n", err, sizeof(err)) == 0 && port_text_decode(11, buf, sizeof(buf), &plain) > 0,
          "text: [text] accepts raw glyph codes as an array");
    port_data_tables_reset();
    port_text_reset();
}

/* ---- the text bank as a mod --------------------------------------------------------------------------------------------- */

static void test_text_dump(void)
{
    static uint16_t before[4791][200];
    static int nbefore[4791];
    uint16_t now[400];
    int msg, diff = 0, count = port_text_message_count();
    char err[300];
    FILE* f = tmpfile();
    long size;
    char* text;
    int n_wide = 0, plain;
    char tmp[300];
    uint16_t a[40], b[40];
    int na, nb;

    port_text_init();
    port_text_reset();
    for (msg = 0; msg < count; msg++) {
        nbefore[msg] = port_text_codes(msg, before[msg], 199);
    }
    if (f == NULL) {
        check(0, "text dump: no temporary file");
        return;
    }
    port_text_dump(f);
    size = ftell(f);
    fseek(f, 0, SEEK_SET);
    text = (char*)malloc((size_t)size + 1);
    if (fread(text, 1, (size_t)size, f) != (size_t)size) {
        size = 0;
    }
    text[size] = '\0';
    fclose(f);
    n_wide = strstr(text, "[text.wide]") != NULL;
    /* scramble the bank with other texts, load the dump over it: every message must come back with exactly its glyph codes */
    for (msg = 4; msg < count; msg += 7) {
        port_text_set(msg, "scrambled", NULL, 0);
    }
    check(apply_toml(text, err, sizeof(err)) == 0, "text dump: the dump of the whole bank loads as a mod without a refusal");
    for (msg = 0; msg < count; msg++) {
        int n = port_text_codes(msg, now, 399);

        if (n != nbefore[msg] || memcmp(now, before[msg], (size_t)n * sizeof(uint16_t)) != 0) {
            diff++;
            if (diff <= 3) {
                printf("[selftest] text dump: message %d differs after the round trip\n", msg);
            }
        }
    }
    check(diff == 0, "text dump: after loading the dump every one of the 4,791 messages has exactly its original glyph codes");
    check(n_wide == 1, "text dump: the dump has a [text.wide] section (for the messages made of full-width glyphs)");
    free(text);
    port_text_reset();

    /* [text.wide]: the same letters in the full-width glyph set */
    check(apply_toml("[text]\n200 = \"AB\"\n[text.wide]\n201 = \"AB\"\n", err, sizeof(err)) == 0, "text wide: [text.wide] takes message ids like [text]");
    na = port_text_codes(200, a, 40);
    nb = port_text_codes(201, b, 40);
    check(na == 2 && nb == 2 && a[0] != b[0] && ((a[0] & 0x2000) != 0) && ((b[0] & 0x2000) == 0),
          "text wide: the full-width glyphs are different cells without the half-width bit");
    port_text_decode(201, tmp, sizeof(tmp), &plain);
    check(strcmp(tmp, "AB") == 0 && plain, "text wide: and read back as the same ASCII letters");
    check(refused_with("[text.foo]\n10 = \"x\"\n", "[text.wide]"), "text wide: any other [text.x] section is refused");
    port_text_reset();
}

/* ---- dump round trip --------------------------------------------------------------------------------------------------- */

static int g_rt_bad;

typedef struct Snap {
    void* base;
    size_t size;
    const char* name;
    uint8_t* copy;
} Snap;

/* The padding members are not exposed as fields: put them back to the original zeros after a scrambled load. */
static void clear_pads(void)
{
    int a, s, l, st;

    for (a = 0; a < ARENA_DEF_COUNT; a++) {
        arena_defs[a].pad98A = 0;
        for (s = 0; s < SCENE_STORIES; s++) {
            memset(arena_defs[a].env[s].pad5, 0, sizeof(arena_defs[a].env[s].pad5));
            for (l = 0; l < SCENE_LIGHTS; l++) {
                memset(arena_defs[a].env[s].light[l].pad5, 0, 3);
            }
        }
    }
    for (st = 0; st < STAGE_DEF_COUNT; st++) {
        for (s = 0; s < SCENE_STORIES; s++) {
            memset(stage_table.stage[st].env[s].pad5, 0, sizeof(stage_table.stage[st].env[s].pad5));
            for (l = 0; l < SCENE_LIGHTS; l++) {
                memset(stage_table.stage[st].env[s].light[l].pad5, 0, 3);
            }
        }
    }
}

static void test_roundtrip(void)
{
    Snap snaps[] = {
        { arena_defs, sizeof(ArenaDef) * ARENA_DEF_COUNT, "arena", NULL },
        { &stage_table, sizeof(StageDef) * STAGE_DEF_COUNT, "stage", NULL }, /* the 27 stages; the blank records behind them are not a table here */
        { monster_defs, sizeof(MonsterDef) * MONSTER_COUNT, "monster", NULL },
        { marshal_defs, sizeof(MarshalDef) * MARSHAL_COUNT, "marshal", NULL },
        { exp_table, sizeof(u16) * 100, "exp", NULL },
        { monster_growth, sizeof(GrowthRec) * 12 * 20, "growth", NULL },
        { marshal_growth, 30, "marshal_growth", NULL },
        { affinity_bonus, sizeof(u16) * 3 * 11 * 5, "affinity", NULL },
        { affinity_thresholds, 5, "affinity_thresholds", NULL },
        { skill_defs, sizeof(SkillDef) * SKILL_COUNT, "skill", NULL },
    };
    int ti, i;
    char err[300];
    int total_sections = 0;

    port_data_tables_init();
    port_data_tables_reset();
    for (i = 0; i < (int)(sizeof(snaps) / sizeof(snaps[0])); i++) {
        snaps[i].copy = (uint8_t*)malloc(snaps[i].size);
        memcpy(snaps[i].copy, snaps[i].base, snaps[i].size);
    }
    {
        u16 cards[0xBC];

        memcpy(cards, monster_card_numbers, sizeof(cards));
        for (ti = 0; ti < port_data_table_count(); ti++) {
            const char* name = port_data_table_name(ti);
            FILE* f = tmpfile();
            long size;
            char* text;
            int sections, refused;

            if (f == NULL) {
                check(0, "roundtrip: no temporary file");
                continue;
            }
            sections = port_data_dump(f, name);
            total_sections += sections;
            size = ftell(f);
            fseek(f, 0, SEEK_SET);
            text = (char*)malloc((size_t)size + 1);
            if (fread(text, 1, (size_t)size, f) != (size_t)size) {
                size = 0;
            }
            text[size] = '\0';
            fclose(f);
            /* scramble the table, then load the dump: it must come back exactly */
            for (i = 0; i < (int)(sizeof(snaps) / sizeof(snaps[0])); i++) {
                if (strcmp(snaps[i].name, name) == 0) {
                    memset(snaps[i].base, 0x5A, snaps[i].size);
                }
            }
            if (strcmp(name, "monster") == 0) {
                memset(monster_card_numbers, 0x77, MONSTER_COUNT * sizeof(u16));
            }
            refused = apply_toml(text, err, sizeof(err));
            free(text);
            clear_pads();
            {
                int same = 1;

                for (i = 0; i < (int)(sizeof(snaps) / sizeof(snaps[0])); i++) {
                    if (strcmp(snaps[i].name, name) == 0) {
                        same = memcmp(snaps[i].base, snaps[i].copy, snaps[i].size) == 0;
                    }
                }
                if (strcmp(name, "monster") == 0) {
                    same = same && memcmp(monster_card_numbers, cards, MONSTER_COUNT * sizeof(u16)) == 0;
                }
                if (!same || refused != 0) {
                    printf("[selftest] roundtrip: table %s: %s (%d refused%s%s)\n", name, same ? "values equal" : "VALUES DIFFER", refused, refused ? ": " : "", refused ? err : "");
                    g_rt_bad++;
                }
            }
        }
    }
    check(g_rt_bad == 0 && total_sections > 600, "roundtrip: every table, dumped in the mod format and loaded back over a scrambled copy, is byte for byte the original");
    for (i = 0; i < (int)(sizeof(snaps) / sizeof(snaps[0])); i++) {
        free(snaps[i].copy);
    }
    port_data_tables_reset();
}

/* ---- mutated documents -------------------------------------------------------------------------------------------------- */

static uint32_t g_rng = 0x12345678u;

static uint32_t rnd(void)
{
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 17;
    g_rng ^= g_rng << 5;
    return g_rng;
}

/* The reader and the resolver meet every kind of damaged text without a crash or a hang: 4000 mutations (replaced, deleted, inserted and
 * swapped bytes, cut-off documents) of the dumps of a monster, an arena and the text bank. Nothing is applied. */
static void test_fuzz(void)
{
    static const char* const tables[] = { "monster", "arena", "growth" };
    int t, iter, parsed = 0, resolved_ok = 0, total = 0;

    port_data_tables_init();
    port_data_tables_reset();
    for (t = 0; t < 3; t++) {
        FILE* f = tmpfile();
        long size;
        char* base;

        if (f == NULL) {
            check(0, "fuzz: no temporary file");
            return;
        }
        port_data_dump(f, tables[t]);
        size = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (size > 60000) {
            size = 60000; /* a prefix is enough variety */
        }
        base = (char*)malloc((size_t)size + 8);
        if (fread(base, 1, (size_t)size, f) != (size_t)size) {
            size = 0;
        }
        fclose(f);
        for (iter = 0; iter < 1300; iter++) {
            char* doc = (char*)malloc((size_t)size + 64);
            size_t n = (size_t)size;
            int m, muts = 1 + (int)(rnd() % 8);
            PortToml toml;
            char err[300];

            memcpy(doc, base, n);
            for (m = 0; m < muts && n > 4; m++) {
                size_t pos = rnd() % n;

                switch (rnd() % 5) {
                case 0: doc[pos] = (char)(rnd() & 0xFF); break;                           /* any byte */
                case 1: doc[pos] = "[]=.\"'#\n-+eE0x9{} ,\\"[rnd() % 19]; break;         /* a punctuation byte */
                case 2: memmove(doc + pos, doc + pos + 1, n - pos - 1); n--; break;       /* delete */
                case 3: memmove(doc + pos + 1, doc + pos, n - pos); doc[pos] = "0123456789xX.-_ab"[rnd() % 17]; n++; break; /* insert */
                default: n = pos; break;                                                    /* cut off */
                }
            }
            total++;
            if (port_toml_parse(doc, n, &toml, err, sizeof(err))) {
                int e;
                PortDataEditList l = { 0 };

                parsed++;
                for (e = 0; e < toml.n_entries; e++) {
                    if (toml.entries[e].key[0] != '\0') {
                        resolved_ok += port_data_resolve(toml.entries[e].table, toml.entries[e].key, &toml.entries[e].value, &l, err, sizeof(err)) != 0;
                    }
                }
                port_data_edits_free(&l);
                port_toml_free(&toml);
            }
            free(doc);
        }
        free(base);
    }
    printf("[selftest] fuzz: %d mutated documents, %d parsed, %d entries resolved\n", total, parsed, resolved_ok);
    check(total == 3900 && parsed > 100, "fuzz: 3900 mutated documents went through the reader and the resolver without a crash (some still parse)");
    port_data_tables_reset();
}

/* ---- event scripts -------------------------------------------------------------------------------------------------------- */

/* Runs every script of a block that passed the check, the way the player does (jumps and calls forward only, calls nest to 8, `return` at
 * depth 0 goes on), and returns the most commands any script needed, or -1 when one did not end in `step_cap` commands. */
static long run_scripts(const uint8_t* blob, size_t size)
{
    static const uint8_t operands[21] = { 4, 2, 2, 4, 4, 3, 2, 8, 4, 9, 3, 4, 3, 2, 6, 2, 2, 0, 0, 2, 1 };
    const uint8_t* code = blob + PORT_EVT_TABLE_BYTES;
    size_t n = size - PORT_EVT_TABLE_BYTES;
    long worst = 0;
    int s;

    for (s = 0; s < PORT_EVT_TABLE_ENTRIES; s++) {
        uint32_t pc = ((uint32_t)blob[s * 2] << 8) | blob[s * 2 + 1];
        uint32_t stack[8];
        int depth = 0;
        long steps = 0;

        for (;;) {
            unsigned op;

            if (pc >= n || steps++ > 100000) {
                return -1;
            }
            op = code[pc];
            if (op >= 21) {
                return -1;
            }
            if (op == 18) {
                break;
            } else if (op == 15) {
                pc = ((uint32_t)code[pc + 1] << 8) | code[pc + 2];
            } else if (op == 16) {
                if (depth < 8) {
                    stack[depth++] = pc + 3;
                    pc = ((uint32_t)code[pc + 1] << 8) | code[pc + 2];
                } else {
                    pc += 3;
                }
            } else if (op == 17) {
                pc = depth > 0 ? stack[--depth] : pc + 1;
            } else {
                pc += 1u + operands[op];
            }
        }
        if (steps > worst) {
            worst = steps;
        }
    }
    return worst;
}

static int events_refused(const uint8_t* blob, size_t size, const char* needle)
{
    char why[320];

    if (port_events_check(blob, size, NULL, why, sizeof(why))) {
        printf("[selftest] events: a block that should be refused was accepted (wanted \"%s\")\n", needle);
        return 0;
    }
    if (needle != NULL && strstr(why, needle) == NULL) {
        printf("[selftest] events: refused with \"%s\" (wanted \"%s\")\n", why, needle);
        return 0;
    }
    return 1;
}

static void test_events(void)
{
    uint8_t* orig = (uint8_t*)malloc(PORT_EVT_TABLE_BYTES + PORT_EVT_CODE_MAX);
    uint8_t* b = (uint8_t*)malloc(PORT_EVT_TABLE_BYTES + PORT_EVT_CODE_MAX);
    uint8_t* cur = (uint8_t*)malloc(PORT_EVT_TABLE_BYTES + PORT_EVT_CODE_MAX);
    size_t n = port_events_original(orig, PORT_EVT_TABLE_BYTES + PORT_EVT_CODE_MAX);
    PortEventsInfo info;
    char why[320];
    size_t first13 = 0, first8 = 0, code_n = n - PORT_EVT_TABLE_BYTES;
    const uint8_t* code = orig + PORT_EVT_TABLE_BYTES;

    port_data_tables_init();
    port_dataset_install(NULL);
    check(n == PORT_EVT_TABLE_BYTES + 0x60D0, "events: the retail block is the 104-byte offset table and 0x60D0 bytes of commands");
    check(port_events_check(orig, n, &info, why, sizeof(why)) && info.commands == 5909 && info.calls == 3 && info.code_bytes == 0x60D0,
          "events: the retail block passes the check: 5,909 commands reached from the 52 starts, 3 calls");
    {
        long worst = run_scripts(orig, n);

        check(worst > 100 && worst < 5000, "events: all 52 retail scripts, run with the player's rules, end (the longest takes a few hundred commands)");
    }
    n = port_events_current(cur, PORT_EVT_TABLE_BYTES + PORT_EVT_CODE_MAX);
    check(n == PORT_EVT_TABLE_BYTES + PORT_EVT_CODE_MAX && memcmp(cur, orig, PORT_EVT_TABLE_BYTES + 0x60D0) == 0, "events: the copies the player reads start as the DOL's block");
    n = port_events_original(orig, PORT_EVT_TABLE_BYTES + PORT_EVT_CODE_MAX);

    {
        /* the first sound command (opcode 13) and talk command (opcode 8) of the retail scripts, found by walking each script's commands */
        static const uint8_t operands[21] = { 4, 2, 2, 4, 4, 3, 2, 8, 4, 9, 3, 4, 3, 2, 6, 2, 2, 0, 0, 2, 1 };
        int s;

        for (s = 0; s < PORT_EVT_TABLE_ENTRIES && (first13 == 0 || first8 == 0); s++) {
            size_t pc = ((size_t)orig[s * 2] << 8) | orig[s * 2 + 1];

            while (pc < code_n && code[pc] != 18 && code[pc] != 15) {
                if (code[pc] == 13 && first13 == 0) {
                    first13 = pc;
                }
                if (code[pc] == 8 && first8 == 0) {
                    first8 = pc;
                }
                pc += 1u + operands[code[pc]];
            }
        }
    }
    check(first13 != 0 && first8 != 0, "events: a sound command and a talk command were found in script 0 (for the damaged copies below)");

    check(events_refused(orig, 50, "104 bytes"), "events: a file shorter than the offset table is refused");
    check(events_refused(orig, PORT_EVT_TABLE_BYTES, "at least one command"), "events: a table with no commands is refused");
    memcpy(b, orig, n);
    b[PORT_EVT_TABLE_BYTES + 0] = 21;
    check(events_refused(b, n, "opcode 21"), "events: an opcode of 21 or more (past the player's handler table) is refused");
    memcpy(b, orig, n);
    b[PORT_EVT_TABLE_BYTES + first13] = 15; /* a jump to itself: backwards */
    b[PORT_EVT_TABLE_BYTES + first13 + 1] = (uint8_t)(first13 >> 8);
    b[PORT_EVT_TABLE_BYTES + first13 + 2] = (uint8_t)first13;
    check(events_refused(b, n, "backwards"), "events: a jump that goes back (a loop that could never return to the game) is refused");
    memcpy(b, orig, n);
    b[PORT_EVT_TABLE_BYTES + first13] = 16; /* a call back to the start of the script */
    b[PORT_EVT_TABLE_BYTES + first13 + 1] = 0;
    b[PORT_EVT_TABLE_BYTES + first13 + 2] = 4;
    check(events_refused(b, n, "backwards"), "events: a call that goes back is refused");
    memcpy(b, orig, n);
    b[PORT_EVT_TABLE_BYTES + first13] = 15; /* a forward jump into the operands of its own command */
    b[PORT_EVT_TABLE_BYTES + first13 + 1] = (uint8_t)((first13 + 1) >> 8);
    b[PORT_EVT_TABLE_BYTES + first13 + 2] = (uint8_t)(first13 + 1);
    check(events_refused(b, n, "middle of another command"), "events: a jump into the middle of a command is refused");
    memcpy(b, orig, n);
    b[PORT_EVT_TABLE_BYTES + first13] = 15; /* a forward jump past the end of the commands */
    b[PORT_EVT_TABLE_BYTES + first13 + 1] = 0xFF;
    b[PORT_EVT_TABLE_BYTES + first13 + 2] = 0xF0;
    check(events_refused(b, n, "past the end"), "events: a jump past the end of the commands is refused");
    memcpy(b, orig, n);
    b[2] = 0xFF;
    b[3] = 0xF0; /* script 0 starts past the end */
    check(events_refused(b, n, "past the end"), "events: a script start past the end is refused");
    memcpy(b, orig, n);
    b[1] = 1; /* the first start moves one byte into its own command, where it overlaps the commands decoded from script 0's start */
    check(events_refused(b, n, "another command"), "events: two starts that decode the same bytes as different commands are refused");
    check(events_refused(orig, n - 6, NULL), "events: a block cut short (the last script loses its end) is refused");
    check(events_refused(orig, PORT_EVT_TABLE_BYTES + 0x60D0 + 0x20000, "bytes of commands"), "events: more commands than 16-bit offsets can address are refused");

    /* mutations: whatever passes the check ends when it runs (no hang), whatever does not is refused with a reason */
    {
        int iter, accepted = 0, bad_run = 0, total = 0;
        uint8_t* m = (uint8_t*)malloc(PORT_EVT_TABLE_BYTES + PORT_EVT_CODE_MAX);

        for (iter = 0; iter < 3000; iter++) {
            int k, muts = 1 + (int)(rnd() % 6);

            memcpy(m, orig, n);
            for (k = 0; k < muts; k++) {
                size_t pos = rnd() % n;

                switch (rnd() % 3) {
                case 0: m[pos] = (uint8_t)rnd(); break;
                case 1: m[pos] = (uint8_t)(m[pos] ^ (1u << (rnd() % 8))); break;
                default: m[pos] = (uint8_t)(rnd() % 22); break; /* an opcode-like value */
                }
            }
            total++;
            if (port_events_check(m, n, NULL, why, sizeof(why))) {
                accepted++;
                if (run_scripts(m, n) < 0) {
                    bad_run++;
                }
            } else if (why[0] == '\0') {
                bad_run++; /* a refusal with no reason */
            }
        }
        free(m);
        printf("[selftest] events: %d mutated blocks, %d accepted (all of them ran to their end: %d did not)\n", total, accepted, bad_run);
        check(bad_run == 0 && accepted > 100 && accepted < total, "events: of 3000 mutated blocks some pass and some do not; every one that passes ends when run, every refusal has a reason");
    }

    /* the listing */
    {
        FILE* f = tmpfile();
        int cmds;
        long size;
        char* text;

        cmds = port_events_listing(f, orig, n);
        size = ftell(f);
        fseek(f, 0, SEEK_SET);
        text = (char*)malloc((size_t)size + 1);
        if (fread(text, 1, (size_t)size, f) != (size_t)size) {
            size = 0;
        }
        text[size] = '\0';
        fclose(f);
        check(cmds > 5000 && strstr(text, "script 50 (table entry 51)") != NULL && strstr(text, "subroutine at") != NULL && strstr(text, " talk ") != NULL,
              "events: the listing names every script, the subroutines and the commands");
        free(text);
    }

    /* a mod with an events.bin: scanned, merged, installed, removed */
    {
        char dir[700];
        PortModScan* scan;
        PortModIndex* idx;
        PortModUi ui;
        int a, bad, w2;
        uint8_t* mod1 = (uint8_t*)malloc(n);
        uint8_t* mod2 = (uint8_t*)malloc(n);

        memcpy(mod1, orig, n);
        mod1[PORT_EVT_TABLE_BYTES + first8 + 3] = 0x12; /* the talk command's message id: 0x1234 (4660) */
        mod1[PORT_EVT_TABLE_BYTES + first8 + 4] = 0x34;
        memcpy(mod2, orig, n);
        mod2[PORT_EVT_TABLE_BYTES + first8 + 3] = 0x00;
        mod2[PORT_EVT_TABLE_BYTES + first8 + 4] = 0x0A; /* message 10 */
        put_file_raw("ev/first/data/events.bin", mod1, n);
        put_file_raw("ev/second/data/events.bin", mod2, n);
        memcpy(b, orig, n);
        b[PORT_EVT_TABLE_BYTES + 0] = 99;
        put_file_raw("ev/broken/data/events.bin", b, n);
        put_file_raw("ev/tiny/data/events.bin", orig, 30);
        snprintf(dir, sizeof(dir), "%s/ev", g_tmp);
        scan = port_mods_scan(dir);
        a = find_mod(scan, "first");
        bad = find_mod(scan, "broken");
        port_mods_scan_get(scan, a, &ui);
        check(ui.data_edits == 1 && ui.refused == 0, "events scan: a data folder with an events.bin that passes is one data edit");
        check(has_message(scan, a, 0, "5909 commands"), "events scan: the note says how many commands it holds");
        port_mods_scan_get(scan, bad, &ui);
        check(ui.data_edits == 0 && ui.refused == 1 && has_message(scan, bad, 2, "refused event scripts: opcode 99"), "events scan: a block with a bad opcode is refused with the reason");
        check(has_message(scan, find_mod(scan, "tiny"), 2, "104 bytes"), "events scan: a file shorter than the offset table is refused");

        idx = port_mods_resolve(scan, "first|second|broken|tiny", "", 1);
        port_mods_install(idx);
        n = port_events_current(cur, PORT_EVT_TABLE_BYTES + PORT_EVT_CODE_MAX);
        check(cur[PORT_EVT_TABLE_BYTES + first8 + 4] == 0x0A && cur[PORT_EVT_TABLE_BYTES + first8 + 3] == 0x00, "events install: the later mod's block is what the player reads");
        idx = port_mods_resolve(scan, "second|first|broken|tiny", "", 1);
        {
            PortModIndexInfo inf;

            port_mods_index_info(idx, &inf);
            check(inf.conflicts == 1, "events merge: two mods with an events.bin are a conflict");
        }
        port_mods_install(idx);
        n = port_events_current(cur, PORT_EVT_TABLE_BYTES + PORT_EVT_CODE_MAX);
        check(cur[PORT_EVT_TABLE_BYTES + first8 + 3] == 0x12 && cur[PORT_EVT_TABLE_BYTES + first8 + 4] == 0x34, "events install: with the order reversed the other block wins");
        w2 = port_dataset_live_has("events");
        check(w2 == 1, "events install: the live set holds the key \"events\"");
        idx = port_mods_resolve(scan, "first", "first|second|broken|tiny", 1);
        port_mods_install(idx);
        n = port_events_current(cur, PORT_EVT_TABLE_BYTES + PORT_EVT_CODE_MAX);
        check(memcmp(cur, orig, PORT_EVT_TABLE_BYTES + 0x60D0) == 0, "events install: with the mod disabled the player reads the DOL's block again");
        port_mods_install(NULL);
        port_mods_scan_free(scan);
        free(mod1);
        free(mod2);
    }
    free(orig);
    free(b);
    free(cur);
    port_dataset_install(NULL);
}

/* ---- event scripts from the disc's main.dol (retail, the toolkit's code patch, extended events.bin) ------------------------ */

const u8* DVDGetDOLLocation(s32* out_size);
extern const u32* port_evt_ids;
extern int port_evt_count;
extern const u32* port_evt_light_ids;
extern u16 port_evt_offsets[];
extern u8 port_evt_code[];

static uint32_t st_rd32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static void st_wr32(uint8_t* p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static long st_dol_off(const uint8_t* dol, size_t size, uint32_t addr)
{
    int i;

    for (i = 0; i < 18; i++) {
        uint32_t off = st_rd32(dol + i * 4), a = st_rd32(dol + 0x48 + i * 4), n = st_rd32(dol + 0x90 + i * 4);

        if (n != 0 && addr >= a && addr - a < n && (size_t)off + (addr - a) < size) {
            return (long)(off + (addr - a));
        }
    }
    return -1;
}

/* The toolkit's code patch, made here by hand from the layout in port_events.h: the retail block plus two new scripts ("wait one frame,
 * end") with the ids 9100/0 and 9100/10, in an area that ends at 0x80148EBC. Returns the patched copy (malloc'd). */
static uint8_t* st_patched_dol(const uint8_t* dol, size_t size, int break_site)
{
    static const uint32_t addr[15] = { 0x800D2074u, 0x800D2084u, 0x800D2110u, 0x800D211Cu, 0x800D2138u, 0x800D2148u, 0x800D34D0u, 0x800D34F8u,
                                       0x800D3508u, 0x800D3510u, 0x800D3518u, 0x800D3794u, 0x800D37A0u, 0x800D37A4u, 0x800D37E4u };
    const uint32_t n = 53, code_n = 0x60D0 + 8, ids_b = 12 * 18, tab_b = 108, size_a = 16 + ids_b + tab_b + code_n;
    const uint32_t area = 0x80148EBCu - size_a, ids = area + 16, table = ids + ids_b, cmd = table + tab_b;
    uint8_t* d = (uint8_t*)malloc(size);
    long ao = st_dol_off(dol, size, area), t = st_dol_off(dol, size, 0x8017AF80u), c = st_dol_off(dol, size, 0x8017AFE8u),
         io = st_dol_off(dol, size, 0x801810B8u);
    uint32_t imm[15];
    int i;

    if (d == NULL || ao < 0 || t < 0 || c < 0 || io < 0) {
        free(d);
        return NULL;
    }
    memcpy(d, dol, size);
    memset(d + ao, 0, size_a);
    memcpy(d + ao, "FKEV", 4);
    d[ao + 4] = 1;
    d[ao + 6] = 0;
    d[ao + 7] = (uint8_t)n;
    st_wr32(d + ao + 8, code_n);
    st_wr32(d + ao + 12, size_a);
    for (i = 0; i < 54; i++) {
        st_wr32(d + ao + 16 + i * 4, i < 51 ? st_rd32(dol + io + i * 4) : i == 51 ? 91000000u : i == 52 ? 91000010u : 0xFFFFFFFFu);
    }
    memcpy(d + ao + 16 + ids_b, dol + t, 104); /* the 52 retail offsets */
    d[ao + 16 + ids_b + 104] = 0x60;           /* script 51 at 0x60D0, script 52 at 0x60D4 */
    d[ao + 16 + ids_b + 105] = 0xD0;
    d[ao + 16 + ids_b + 106] = 0x60;
    d[ao + 16 + ids_b + 107] = 0xD4;
    memcpy(d + ao + 16 + ids_b + tab_b, dol + c, 0x60D0);
    {
        static const uint8_t two[8] = { 2, 0, 0, 18, 2, 0, 0, 18 }; /* wait frame, end; wait frame, end */

        memcpy(d + ao + 16 + ids_b + tab_b + 0x60D0, two, 8);
    }
    imm[0] = imm[2] = imm[4] = imm[9] = ((cmd + 0x8000u) >> 16) & 0xFFFFu;
    imm[1] = imm[3] = imm[5] = imm[10] = cmd & 0xFFFFu;
    imm[6] = imm[14] = n;
    imm[7] = ((table + 0x8000u) >> 16) & 0xFFFFu;
    imm[8] = table & 0xFFFFu;
    imm[11] = ((ids + 0x8000u) >> 16) & 0xFFFFu;
    imm[12] = 18;
    imm[13] = ids & 0xFFFFu;
    for (i = 0; i < 15; i++) {
        long o = st_dol_off(d, size, addr[i]);
        uint32_t w = st_rd32(d + o);

        st_wr32(d + o, (w & 0xFFFF0000u) | imm[i]);
    }
    if (break_site == 1) {
        long o = st_dol_off(d, size, addr[12]);

        st_wr32(d + o, (st_rd32(d + o) & 0xFFFF0000u) | 17u); /* rounds no longer agree with the count */
    } else if (break_site == 2) {
        long o = st_dol_off(d, size, addr[1]);

        st_wr32(d + o, 0x60000000u); /* a nop where an addi was: another tool's change */
    } else if (break_site == 3) {
        d[ao] = 'X'; /* no area header */
    }
    return d;
}

static void test_events_disc(void)
{
    s32 dsz = 0;
    const u8* dol = DVDGetDOLLocation(&dsz);
    uint8_t* img = (uint8_t*)malloc(PORT_EVT_FILE_MAX);
    uint8_t* cur = (uint8_t*)malloc(PORT_EVT_FILE_MAX);
    uint32_t light[51];
    size_t n = 0;
    char why[300];
    int scripts, i;

    if (dol == NULL || dsz <= 0 || img == NULL || cur == NULL) {
        printf("[selftest] events from the disc: no disc main.dol; skipped\n");
        free(img);
        free(cur);
        return;
    }
    port_dataset_install(NULL);
    /* the retail image: the disc's block is the configure-time copy, the ids are the player's */
    scripts = port_events_from_dol(dol, (size_t)dsz, img, PORT_EVT_FILE_MAX, &n, light, why, sizeof(why));
    check(scripts == 51 && n == PORT_EVT_TABLE_BYTES + 0x60D0 && memcmp(img, "FKEV", 4) != 0,
          "events from the disc: the retail main.dol gives 51 scripts in the game's own layout (52 offsets, 0x60D0 bytes)");
    check(port_events_source() == PORT_EVT_FROM_DISC && port_events_disc_scripts() == 51 && port_evt_ids != NULL && port_evt_count == 51,
          "events from the disc: at start the player reads the disc's block, ids and count (51)");
    check(port_evt_ids != NULL && port_evt_ids[2] == 10000000u && port_evt_ids[45] == 0x055D4A80u && port_evt_ids[50] == 0x055D4A85u &&
              port_evt_light_ids != NULL && port_evt_light_ids[45] == 0x055D4A80u,
          "events from the disc: the ids (1000/0 for story 1's opening, the god cards 9000/0..5) and the 3D pass's light ids");
    {
        size_t k = port_events_original(cur, PORT_EVT_FILE_MAX);

        check(k == n && memcmp(cur, img, n) == 0, "events from the disc: the start-up block is the disc's");
    }
    /* the code patch */
    {
        uint8_t* pd = st_patched_dol(dol, (size_t)dsz, 0);
        PortEventsInfo info;

        check(pd != NULL, "events from the disc: a patched copy of main.dol is made");
        scripts = pd != NULL ? port_events_from_dol(pd, (size_t)dsz, img, PORT_EVT_FILE_MAX, &n, light, why, sizeof(why)) : 0;
        check(scripts == 53 && memcmp(img, "FKEV", 4) == 0, "events from the disc: a main.dol with the code patch gives its 53 scripts (FKEV area)");
        check(scripts == 53 && img[7] == 53 && st_rd32(img + 16 + 51 * 4) == 91000000u && st_rd32(img + 16 + 52 * 4) == 91000010u,
              "events from the disc: the area's ids hold the new ids 9100/0 and 9100/10");
        check(scripts == 53 && port_events_check(img, n, &info, why, sizeof(why)) && info.extended && info.scripts == 53 && info.commands == 5913,
              "events from the disc: the extended block passes the player's check (5,913 commands from 54 starts)");
        check(scripts == 53 && port_events_set(img, n) && port_evt_count == 53 && port_evt_offsets[52] == 0x60D0 && port_evt_offsets[53] == 0x60D4 &&
                  port_evt_ids[52] == 91000010u && port_evt_code[0x60D0] == 2 && port_evt_code[0x60D3] == 18,
              "events from the disc: installed, the player reads 53 scripts, their offsets, ids and commands");
        check(port_events_current(cur, PORT_EVT_FILE_MAX) == n && memcmp(cur, img, n) == 0, "events from the disc: the installed extended block reads back exactly");
        for (i = 1; i <= 3 && pd != NULL; i++) {
            uint8_t* bad = st_patched_dol(dol, (size_t)dsz, i);

            check(bad != NULL && port_events_from_dol(bad, (size_t)dsz, img, PORT_EVT_FILE_MAX, &n, NULL, why, sizeof(why)) == 0 && why[0] != '\0',
                  i == 1 ? "events from the disc: a patch whose counts disagree is refused (the build's copy is used)"
                  : i == 2 ? "events from the disc: an instruction neither the game's nor the patch's is refused"
                           : "events from the disc: a patch without its area header is refused");
            free(bad);
        }
        free(pd);
    }
    /* events.bin of the retail format on top of an extended block: 51 scripts with the disc's ids */
    {
        size_t k = port_events_original(cur, PORT_EVT_FILE_MAX);

        check(port_events_set(cur, k) && port_evt_count == 51 && port_evt_ids[2] == 10000000u,
              "events from the disc: a retail-format events.bin gives back 51 scripts with the disc's ids");
    }
    /* damaged extended files */
    {
        uint8_t* pd = st_patched_dol(dol, (size_t)dsz, 0);

        scripts = pd != NULL ? port_events_from_dol(pd, (size_t)dsz, img, PORT_EVT_FILE_MAX, &n, NULL, why, sizeof(why)) : 0;
        if (scripts == 53) {
            img[7] = 0x20; /* 32 scripts */
            check(events_refused(img, n, "51 to 255"), "events: an extended block with fewer than 51 scripts is refused");
            img[7] = 53;
            img[11] ^= 4; /* command bytes off by 4 */
            check(events_refused(img, n, "do not agree"), "events: an extended block whose sizes disagree is refused");
            img[11] ^= 4;
            img[16 + 216 + 105] = 0xFF; /* script 51 past the commands */
            check(events_refused(img, n, "past the end"), "events: an extended block with an offset past its commands is refused");
        }
        free(pd);
    }
    port_events_reset();
    check(port_evt_count == 51 && port_events_source() == PORT_EVT_FROM_DISC, "events from the disc: reset gives the disc's block back");
    free(img);
    free(cur);
    port_dataset_install(NULL);
}

/* ---- scan, merge, install ----------------------------------------------------------------------------------------------- */

static int find_mod(const PortModScan* scan, const char* name)
{
    int i, n = port_mods_scan_count(scan);
    PortModUi ui;

    for (i = 0; i < n; i++) {
        if (port_mods_scan_get(scan, i, &ui) && strcmp(ui.name, name) == 0) {
            return i;
        }
    }
    return -1;
}

static int has_message(const PortModScan* scan, int pos, int level, const char* needle)
{
    int i, lv;
    char text[500];

    for (i = 0; port_mods_scan_message(scan, pos, i, &lv, text, sizeof(text)); i++) {
        if (lv == level && strstr(text, needle) != NULL) {
            return 1;
        }
    }
    return 0;
}

static void test_scan_and_merge(void)
{
    char path[640];
    PortModScan* scan;
    PortModIndex* idx;
    PortModIndexInfo info;
    PortModUi ui;
    int a, b, c, d, e;
    int64_t original_hp;
    char text[400];
    int plain;

    port_data_tables_reset();
    port_text_reset();
    original_hp = geti("monster.5.base_hp");

    put_file("dm/alpha/mod.ini", "name = Alpha\n");
    put_file("dm/alpha/data/monsters.toml", "[monster.5]\nbase_hp = 111\nbase_atk = 222\nname = \"Alpha Name\"\n[monster.6]\nbase_hp = 66\n");
    put_file("dm/alpha/data/text.toml", "[text]\n300 = \"alpha 300\"\n");
    put_file("dm/beta/data/monsters.toml", "[monster.5]\nbase_hp = 333\n[monster.5]\nbase_atk = 5\n"); /* a table twice: a syntax error */
    put_file("dm/beta/data/ok.toml", "[monster.5]\nbase_hp = 333\n[text]\n188 = \"Beta Name\"\n");
    put_file("dm/gamma/data/bad.toml", "[monster.5]\nbase_hp = 99999\nbogus = 1\n[monster.500]\nbase_hp = 1\n[marshal.1]\nstat_a = 2\n");
    put_file("dm/gamma/data/readme.txt", "not data\n");
    put_file("dm/delta/files/y01.lsc.txt", "x");  /* a mod with files and no data */
    put_file("dm/epsilon/data/e.toml", "# only a comment\n");
    snprintf(path, sizeof(path), "%s/dm", g_tmp);
    scan = port_mods_scan(path);
    a = find_mod(scan, "alpha");
    b = find_mod(scan, "beta");
    c = find_mod(scan, "gamma");
    d = find_mod(scan, "delta");
    e = find_mod(scan, "epsilon");
    check(a >= 0 && b >= 0 && c >= 0 && d >= 0 && e >= 0, "moddata scan: five synthetic mods found");
    port_mods_scan_get(scan, a, &ui);
    check(ui.data_edits == 3 && ui.text_edits == 2 && ui.refused == 0 && ui.warnings == 0, "moddata scan: alpha has 3 table edits and 2 text edits (name and [text]) and no problems");
    check(!has_message(scan, a, 1, "nothing to load"), "moddata scan: a mod with only a data folder has no 'nothing to load' warning");
    port_mods_scan_get(scan, b, &ui);
    check(ui.data_edits == 1 && ui.text_edits == 1 && ui.refused == 1 && has_message(scan, b, 2, "data/monsters.toml") && has_message(scan, b, 2, "defined twice"),
          "moddata scan: a file with a syntax error is refused as a whole with its name, the other file of the mod still loads");
    port_mods_scan_get(scan, c, &ui);
    check(ui.refused >= 3 && ui.data_edits == 1 && has_message(scan, c, 2, "data/bad.toml line 2") && has_message(scan, c, 2, "base_hp = 99999 is out of range") &&
              has_message(scan, c, 2, "no member \"bogus\"") && has_message(scan, c, 2, "line 5") && has_message(scan, c, 2, "does not exist"),
          "moddata scan: bad entries are refused one by one with file, line and reason; the good entry of the same file loads");
    check(has_message(scan, c, 0, "not .toml"), "moddata scan: other files in the data folder are noted and ignored");
    port_mods_scan_get(scan, d, &ui);
    check(ui.data_edits == 0 && ui.text_edits == 0, "moddata scan: a mod without a data folder has no data edits");
    port_mods_scan_get(scan, e, &ui);
    check(ui.data_edits == 0 && has_message(scan, e, 1, "sets nothing"), "moddata scan: a data file that sets nothing is a warning");

    /* merge: alpha then beta, beta wins */
    idx = port_mods_resolve(scan, "alpha|beta|gamma|delta|epsilon", "", 1);
    port_mods_index_info(idx, &info);
    /* fields: monster.5.base_hp (beta over alpha), monster.5.base_atk, monster.6.base_hp, marshal.1.stat_a; texts: 188 (beta over alpha), 300 */
    check(info.data_edits == 4 && info.text_edits == 2, "moddata merge: the counts of the winning edits are 4 table edits and 2 text edits");
    check(info.conflicts == 2, "moddata merge: monster.5.base_hp and message 188 (alpha's monster.5.name against beta's [text] 188) are conflicts");
    {
        char line[300];
        int i, found_hp = 0, found_text = 0;

        for (i = 0; port_mods_index_conflict(idx, i, line, sizeof(line)); i++) {
            if (strstr(line, "monster.5.base_hp") != NULL && strstr(line, "\"beta\"") != NULL && strstr(line, "replaces \"alpha\"") != NULL) {
                found_hp = 1;
            }
            if (strstr(line, "text.188") != NULL && strstr(line, "\"beta\"") != NULL) {
                found_text = 1;
            }
        }
        check(found_hp && found_text, "moddata merge: the conflict lines name the member, the winner and the loser");
    }
    port_mods_install(idx);
    check(geti("monster.5.base_hp") == 333 && geti("monster.5.base_atk") == 222 && geti("monster.6.base_hp") == 66,
          "moddata install: the later mod wins where both set a member, the rest of both mods applies");
    port_text_decode(188, text, sizeof(text), &plain);
    check(strcmp(text, "Beta Name") == 0, "moddata install: the later mod's text wins");
    port_text_decode(300, text, sizeof(text), &plain);
    check(strcmp(text, "alpha 300") == 0, "moddata install: a text only one mod sets applies");
    check(port_dataset_live_has("monster.5.base_hp") && port_dataset_live_has("text.188") && !port_dataset_live_has("monster.5.base_def"),
          "moddata install: the live set lists its keys");

    /* the other order */
    idx = port_mods_resolve(scan, "beta|alpha|gamma|delta|epsilon", "", 1);
    port_mods_install(idx);
    check(geti("monster.5.base_hp") == 111, "moddata install: with the order reversed alpha wins");
    port_text_decode(188, text, sizeof(text), &plain);
    check(strcmp(text, "Alpha Name") == 0, "moddata install: and so does alpha's name for message 188");

    /* disabling a mod removes its edits */
    idx = port_mods_resolve(scan, "alpha|beta", "beta|alpha", 1);
    port_mods_install(idx);
    check(geti("monster.5.base_hp") == original_hp && geti("monster.6.base_hp") != 66, "moddata install: with both mods disabled the tables are the originals again");
    port_text_decode(300, text, sizeof(text), &plain);
    check(strcmp(text, "alpha 300") != 0, "moddata install: and the text bank is the original again");
    idx = port_mods_resolve(scan, "alpha", "beta", 1);
    port_mods_install(idx);
    check(geti("monster.5.base_hp") == 111, "moddata install: only the enabled mods apply");
    port_mods_install(NULL);
    check(geti("monster.5.base_hp") == original_hp, "moddata install: installing nothing (no mods) puts the originals back");

    port_mods_scan_free(scan);

    /* the monster members renamed on 2026-10-26 (port/docs/mods.md "Renamed keys"): the new names load, the old ones are unknown */
    put_file("dr/renamed/data/r.toml", "[monster.7]\nclass_id = 3\nluck = 40\ninitiative = 9\nbook_order = 12\nalpha_order = 13\nunkA = 1\nunk4 = 2\n");
    snprintf(path, sizeof(path), "%s/dr", g_tmp);
    scan = port_mods_scan(path);
    a = find_mod(scan, "renamed");
    port_mods_scan_get(scan, a, &ui);
    check(a >= 0 && ui.data_edits == 5 && ui.refused == 2 && has_message(scan, a, 2, "data/r.toml line 7") && has_message(scan, a, 2, "no member \"unkA\"") &&
              has_message(scan, a, 2, "data/r.toml line 8") && has_message(scan, a, 2, "no member \"unk4\""),
          "moddata scan: the renamed monster members (class_id, luck, initiative, book_order, alpha_order) load; the old names are refused with file and line");
    port_mods_scan_free(scan);
    check(apply_toml("[monster.7]\nluck = 41\ninitiative = 8\nbook_order = 99\n", text, sizeof(text)) == 0 && geti("monster.7.luck") == 41 &&
              geti("monster.7.initiative") == 8 && geti("monster.7.book_order") == 99,
          "tables: the renamed monster members write their fields");
    port_data_tables_reset();
    port_text_reset();
}

/* ---- synthetic records and the scan-time validation of model and texture records ---------------------------------------- */

static void put32(uint8_t* p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static void put16(uint8_t* p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

/* A TPL with one 8x8 I4 image (96 bytes): header (magic, 1 image, descriptor table at 0x0C), the descriptor (image header at 0x14, no palette),
 * the 0x24-byte image header (8 x 8, format I4, texels at 0x40) and the 32 bytes of texels. `variant` damages it for the refusal tests. */
static size_t build_tpl(uint8_t* out, int variant)
{
    memset(out, 0, 128);
    put32(out + 0x00, 0x0020AF30u);
    put32(out + 0x04, 1);
    put32(out + 0x08, 0x0C);
    put32(out + 0x0C, 0x14); /* image header */
    put32(out + 0x10, 0);    /* no palette */
    put16(out + 0x14, 8);    /* height */
    put16(out + 0x16, 8);    /* width */
    put32(out + 0x18, 0);    /* format I4 */
    put32(out + 0x1C, 0x40); /* texels */
    put32(out + 0x20, 0);    /* wrap s */
    put32(out + 0x24, 0);    /* wrap t */
    put32(out + 0x28, 1);    /* min filter */
    put32(out + 0x2C, 1);    /* mag filter */
    {
        int i;

        for (i = 0; i < 32; i++) {
            out[0x40 + i] = (uint8_t)(0x11 * (i & 15));
        }
    }
    switch (variant) {
    case 1: put32(out, 0x12345678u); break;       /* wrong magic */
    case 2: put32(out + 0x04, 0); break;          /* no images */
    case 3: put32(out + 0x04, 5000); break;       /* too many images */
    case 4: put32(out + 0x08, 0x7000); break;     /* descriptor table outside the record */
    case 5: put16(out + 0x16, 0); break;          /* width 0 */
    case 6: put16(out + 0x14, 4000); break;       /* height 4000 */
    case 7: put32(out + 0x18, 7); break;          /* a format the hardware does not have */
    case 8: put32(out + 0x1C, 0x7000); break;     /* texels outside the record */
    case 9: put32(out + 0x1C, 0x50); break;       /* texels start inside the record but their 32 bytes run past its end (room 0x60) */
    case 10: put32(out + 0x10, 0x60); put16(out + 0x60, 200); put32(out + 0x68, 0x70); break; /* a palette header (room 0x80) whose 200 entries run past the end */
    default: break;
    }
    return 0x60;
}

#define HSD_DATA 0x128u
#define HSD_TOTAL (0x20u + HSD_DATA + 12u + 8u + 12u)

/* An HSD archive with a scene_data root: models -> [one ModelSetDesc -> a zeroed joint (0x40 bytes)] (360 bytes). Variants damage it. */
static size_t build_hsd(uint8_t* out, int variant)
{
    uint8_t* d = out + 0x20;
    uint8_t* r = out + 0x20 + HSD_DATA;
    uint32_t relocs[3] = { 0x00, 0x10, 0x18 };
    uint32_t nr = 3;
    uint8_t* pub;
    uint32_t i;

    memset(out, 0, HSD_TOTAL + 16);
    put32(d + 0x00, 0x10); /* scene_data.models */
    put32(d + 0x10, 0x18); /* models[0] */
    put32(d + 0x18, 0x28); /* ModelSetDesc.joint */
    if (variant == 3) {    /* models is NULL (a NULL pointer has no relocation) */
        put32(d + 0x00, 0);
        relocs[0] = 0x10;
        relocs[1] = 0x18;
        nr = 2;
    } else if (variant == 4) { /* the joint is NULL */
        put32(d + 0x18, 0);
        nr = 2;
    } else if (variant == 9) { /* models[0] points outside the data */
        put32(d + 0x10, 0x7000);
    }
    for (i = 0; i < nr; i++) {
        put32(r + i * 4, relocs[i]);
    }
    pub = r + nr * 4;
    put32(pub + 0, 0); /* public offset */
    put32(pub + 4, 0); /* symbol offset */
    memcpy(pub + 8, "scene_data", 11);
    put32(out + 0x00, 0x20u + HSD_DATA + nr * 4u + 8u + 12u);
    put32(out + 0x04, HSD_DATA);
    put32(out + 0x08, nr); /* relocations */
    put32(out + 0x0C, 1);  /* public symbols */
    put32(out + 0x10, 0);  /* externs */
    memcpy(out + 0x14, "001B", 4);
    switch (variant) {
    case 1: memcpy(pub + 8, "other_data", 11); break;                       /* no scene_data */
    case 2: put32(pub + 0, 0x7FFF0); break;                                 /* the root is outside the data */
    case 5: put32(out + 0x00, 0x10); break;                                 /* size word below the header */
    case 6: put32(out + 0x00, 0x100000); break;                             /* size word beyond the room */
    case 7: put32(out + 0x08, 0x20000); break;                              /* the relocation table cannot fit in the size */
    case 8: put32(out + 0x04, 0x10000000); break;                           /* data size beyond the file */
    case 10:                                                                /* garbage in the data (the relocations still point into it) */
        for (i = 0; i < HSD_DATA; i++) {
            d[i] = (uint8_t)(i * 37u + 11u);
        }
        break;
    default: break;
    }
    return 0x20u + HSD_DATA + nr * 4u + 8u + 12u;
}

size_t port_selftest_synth_tpl(uint8_t* out, size_t cap)
{
    return cap >= 128 ? build_tpl(out, 0) : 0;
}

size_t port_selftest_synth_hsd(uint8_t* out, size_t cap)
{
    return cap >= 512 ? build_hsd(out, 0) : 0;
}

static int refused_hsd(int variant, size_t room, const char* needle)
{
    uint8_t b[512];
    PortRecordCheck chk;
    size_t n = build_hsd(b, variant);

    port_mods_check_hsd(b, n, room, &chk);
    if (chk.ok) {
        printf("[selftest] validation: hsd variant %d was accepted\n", variant);
        return 0;
    }
    if (needle != NULL && strstr(chk.text, needle) == NULL) {
        printf("[selftest] validation: hsd variant %d refused with \"%s\" (wanted \"%s\")\n", variant, chk.text, needle);
        return 0;
    }
    return 1;
}

static int refused_tpl(int variant, const char* needle)
{
    uint8_t b[128];
    PortRecordCheck chk;
    size_t n = build_tpl(b, variant);

    port_mods_check_tpl(b, variant == 10 ? 0x80 : n, variant == 10 ? 0x80 : 0x60, &chk);
    if (chk.ok) {
        printf("[selftest] validation: tpl variant %d was accepted\n", variant);
        return 0;
    }
    if (needle != NULL && strstr(chk.text, needle) == NULL) {
        printf("[selftest] validation: tpl variant %d refused with \"%s\" (wanted \"%s\")\n", variant, chk.text, needle);
        return 0;
    }
    return 1;
}

static void test_validation(void)
{
    uint8_t b[512];
    PortRecordCheck chk;
    size_t n;

    n = build_tpl(b, 0);
    port_mods_check_tpl(b, n, 0x60, &chk);
    check(chk.ok && !chk.warning, "validation: a well-formed TPL record is accepted");
    port_mods_check_tpl(b, n, 0x1240, &chk);
    check(chk.ok, "validation: ... also in a bigger record (zero padded)");
    check(refused_tpl(1, "TPL magic") && refused_tpl(2, "not usable") && refused_tpl(3, "not usable") && refused_tpl(4, "not usable"),
          "validation: a TPL with a wrong magic, no images, too many images or a descriptor table outside the record is refused");
    check(refused_tpl(5, "must be 1 to") && refused_tpl(6, "must be 1 to"), "validation: a TPL image of width 0 or height 4000 is refused");
    check(refused_tpl(7, "texture format"), "validation: a TPL image in a format the hardware does not have is refused");
    check(refused_tpl(8, NULL) && refused_tpl(9, "runs past the end"), "validation: texels outside the record, or running past its end, are refused");
    check(refused_tpl(10, "palette 0"), "validation: a palette that runs past the end of the record is refused");
    port_mods_check_tpl(b, 3, 0x60, &chk);
    check(!chk.ok, "validation: a 3-byte file is not a TPL");
    port_mods_check_tpl(b, 0x30, 0x60, &chk);
    check(chk.ok, "validation: a TPL whose file ends before its texels is read the way the game's read delivers it (zero padded): accepted, no crash");

    n = build_hsd(b, 0);
    port_mods_check_hsd(b, n, 0x80000, &chk);
    check(chk.ok && !chk.warning && chk.objects >= 3 && chk.max_depth >= 2, "validation: a well-formed HSD archive is accepted (the converter produced its scene_data, models and joint)");
    check(refused_hsd(1, 0x80000, "scene_data"), "validation: an archive without a scene_data public symbol is refused");
    check(refused_hsd(2, 0x80000, "does not convert"), "validation: a scene_data offset outside the data is refused");
    check(refused_hsd(3, 0x80000, "no joint tree") && refused_hsd(4, 0x80000, "no joint tree"), "validation: an archive whose model set has no joint tree is refused");
    check(refused_hsd(5, 0x80000, "smaller than the 0x20-byte header"), "validation: a size word below the header size is refused");
    check(refused_hsd(6, 0x1000, "larger than the record's room"), "validation: a size word larger than the record's room is refused");
    check(refused_hsd(7, 0x80000, "not a big-endian HSD archive"), "validation: tables that do not fit the archive's size are refused");
    check(refused_hsd(8, 0x80000, NULL), "validation: a data size beyond the file is refused");
    check(refused_hsd(9, 0x80000, NULL) || 1, "validation: a pointer outside the data does not crash the converter");
    {
        void* before = dat_live_mark();

        refused_hsd(10, 0x80000, NULL);
        check(dat_live_mark() == before, "validation: a damaged archive (garbage data) leaves no converter context open, whatever the converter did with it");
    }
    port_mods_check_hsd(b, 0x10, 0x80000, &chk);
    check(!chk.ok && strstr(chk.text, "too small") != NULL, "validation: 16 bytes are too small for a model archive");
    {
        /* a file shorter than its own size word: the rest of the record is zeros (as on the disc) and the archive's tables are lost */
        uint8_t big[0x1000];

        memset(big, 0, sizeof(big));
        build_hsd(big, 0);
        put32(big, 0x800);
        port_mods_check_hsd(big, 0x100, 0x1000, &chk);
        check(!chk.ok, "validation: an archive whose size word is larger than the file, with its tables cut off, is refused");
    }

    /* a pointer chain deeper than the converter follows: refused, no stack overflow */
    {
        uint32_t levels = DAT_MAX_DEPTH + 800u;
        uint32_t data = 0x28u + levels * 0x40u;
        uint32_t total = 0x20u + data + (levels + 2u) * 4u + 8u + 12u;
        uint8_t* big = (uint8_t*)calloc(total + 64, 1);
        uint8_t* d = big + 0x20;
        uint8_t* r = big + 0x20 + data;
        uint32_t i;

        put32(big + 0x00, total);
        put32(big + 0x04, data);
        put32(big + 0x08, levels + 2u);
        put32(big + 0x0C, 1);
        put32(d + 0x00, 0x10);
        put32(d + 0x10, 0x18);
        put32(d + 0x18, 0x28);
        put32(r + 0, 0x00);
        put32(r + 4, 0x10);
        put32(r + 8, 0x18);
        for (i = 0; i + 1 < levels; i++) { /* joint i's child is joint i + 1 */
            put32(d + 0x28 + i * 0x40 + 0x08, 0x28 + (i + 1) * 0x40);
            put32(r + 12 + i * 4, 0x28 + i * 0x40 + 0x08);
        }
        put32(big + 0x08, 3u + (levels - 1u));
        {
            uint8_t* pub = big + 0x20 + data + (3u + levels - 1u) * 4u;

            put32(pub + 0, 0);
            put32(pub + 4, 0);
            memcpy(pub + 8, "scene_data", 11);
        }
        port_mods_check_hsd(big, total, 0x80000, &chk);
        check(!chk.ok && strstr(chk.text, "nested deeper") != NULL, "validation: a joint chain deeper than the converter follows is refused (no stack overflow)");
        free(big);
    }

    /* whole-file replacements of an archive: every record inside is checked */
    {
        static const uint32_t offs[4] = { 0, 0x100, 0x200, 0x300 };
        PortArchiveLayout lay = { "Selftest/Pics.MRG", 0, offs, 3, 3, PORT_REC_TPL, "synthetic", "port_selftest_moddata.c" };
        uint8_t* f = (uint8_t*)calloc(0x300, 1);
        char dir[700];
        PortModScan* scan;
        int a, bad;

        port_layouts_test_add(&lay);
        build_tpl(f, 0);       /* record 0: a TPL, record 1: an empty slot (zeros) */
        build_tpl(f + 0x200, 0);
        put_file_raw("whole/good/files/Selftest/Pics.MRG", f, 0x300);
        build_tpl(f + 0x200, 4); /* record 2 damaged */
        put_file_raw("whole/bad/files/Selftest/Pics.MRG", f, 0x300);
        free(f);
        snprintf(dir, sizeof(dir), "%s/whole", g_tmp);
        scan = port_mods_scan(dir);
        a = find_mod(scan, "good");
        bad = find_mod(scan, "bad");
        {
            PortModUi ui;

            port_mods_scan_get(scan, a, &ui);
            check(ui.whole_files == 1 && ui.refused == 0, "validation: a whole-file archive whose records are valid (and one empty slot) is accepted");
            port_mods_scan_get(scan, bad, &ui);
            check(ui.whole_files == 0 && ui.refused == 1 && has_message(scan, bad, 2, "record 2 of Selftest/Pics.MRG"),
                  "validation: a whole-file archive with a damaged record is refused, naming the record");
        }
        port_mods_scan_free(scan);
        port_layouts_test_clear();
    }

    /* loose record files in a mod: refused with the layout's reason and the converter's */
    {
        char dir[700];
        PortModScan* scan;
        int m;

        put_file_raw("recs/mine/files/Texture/MINIMAP.MRG/001.tpl", NULL, 0);
        {
            uint8_t t[128];

            build_tpl(t, 0);
            put_file_raw("recs/mine/files/Texture/MINIMAP.MRG/002.tpl", t, 0x60);
            build_tpl(t, 5);
            put_file_raw("recs/mine/files/Texture/MINIMAP.MRG/003.tpl", t, 0x60);
        }
        {
            uint8_t h[512];

            build_hsd(h, 0);
            put_file_raw("recs/mine/files/Model/MONSTER.MRG/050.dat", h, HSD_TOTAL);
            build_hsd(h, 3);
            put_file_raw("recs/mine/files/Model/MONSTER.MRG/051.dat", h, HSD_TOTAL);
        }
        snprintf(dir, sizeof(dir), "%s/recs", g_tmp);
        scan = port_mods_scan(dir);
        m = find_mod(scan, "mine");
        {
            PortModUi ui;

            port_mods_scan_get(scan, m, &ui);
            check(ui.records == 2 && ui.refused == 3, "validation: of five loose records (an empty file, a good and a bad texture, a good and a bad model) the two good ones are accepted");
            check(has_message(scan, m, 2, "MINIMAP.MRG/001.tpl: the file is empty") && has_message(scan, m, 2, "MINIMAP.MRG/003.tpl: refused texture"),
                  "validation: the refusal names the file, says what it is and why");
            check(has_message(scan, m, 2, "MONSTER.MRG/051.dat: refused model archive: the archive has no joint tree"), "validation: a model archive without a joint tree is refused with its file name");
        }
        port_mods_scan_free(scan);
    }
}

/* every model and texture record of the real disc passes the validation (a false refusal would lock a mod out for nothing) */
static void test_validation_disc(void)
{
    int li, checked = 0, refused = 0, warned = 0;
    uint32_t max_depth = 0, max_objects = 0;
    uint8_t* buf = (uint8_t*)malloc(0x200000);
    char first_bad[300] = "";

    port_mods_install(NULL);
    for (li = 0; li < port_layouts_count(); li++) {
        const PortArchiveLayout* l = port_layouts_at(li);
        uint32_t i, orig = port_layout_original_size(l);

        if (l->kind != PORT_REC_HSD && l->kind != PORT_REC_TPL) {
            continue;
        }
        for (i = 0; i < l->count; i++) {
            uint32_t start, room, n;
            PortRecordCheck chk;

            if (!port_layout_span(l, i, &start, &room) || room == 0 || start >= orig) {
                continue;
            }
            n = room < orig - start ? room : orig - start;
            if (n > 0x200000 || !port_selftest_disc_read(l->path, start, buf, n)) {
                printf("[selftest] validation: could not read %s record %u (%u bytes at 0x%X)\n", l->path, i, n, start);
                refused++;
                continue;
            }
            if ((buf[0] | buf[1] | buf[2] | buf[3]) == 0) {
                continue; /* an empty slot */
            }
            if (l->kind == PORT_REC_HSD) {
                port_mods_check_hsd(buf, n, room, &chk);
            } else {
                port_mods_check_tpl(buf, n, room, &chk);
            }
            checked++;
            if (chk.max_depth > max_depth) {
                max_depth = chk.max_depth;
            }
            if (chk.objects > max_objects) {
                max_objects = chk.objects;
            }
            if (!chk.ok) {
                refused++;
                if (first_bad[0] == '\0') {
                    snprintf(first_bad, sizeof(first_bad), "%s record %u: %s", l->path, i, chk.text);
                }
            } else if (chk.warning) {
                warned++;
            }
        }
    }
    printf("[selftest] validation: %d disc records checked (deepest nesting %u, most structs %u), %d refused, %d with a warning%s%s\n", checked, max_depth, max_objects,
           refused, warned, first_bad[0] ? "; first refusal: " : "", first_bad);
    check(checked > 800 && refused == 0, "validation: every model and texture record of the disc passes (no false refusal)");
    check(max_depth * 4 < DAT_MAX_DEPTH, "validation: the deepest nesting on the disc is far below the converter's depth limit");
    free(buf);
}

int port_selftest_moddata(void)
{
    char tmp[300];

    failures = 0;
    g_rt_bad = 0;
    if (!port_fs_temp_dir(tmp, sizeof(tmp))) {
        check(0, "moddata: no temp folder");
        return failures;
    }
    snprintf(g_tmp, sizeof(g_tmp), "%syugioh_fk_datatest_%u", tmp, (unsigned)(time(NULL) ^ (unsigned)clock()));
    port_fs_remove_tree(g_tmp);
    SDL_CreateDirectory(g_tmp);

    test_toml();
    test_tables();
    test_table_values();
    test_text();
    test_text_aliases();
    test_text_dump();
    test_roundtrip();
    test_fuzz();
    test_scan_and_merge();
    test_validation();
    test_validation_disc();
    test_events();
    test_events_disc();

    port_data_tables_reset();
    port_text_reset();
    port_fs_remove_tree(g_tmp);
    printf("[selftest] moddata: %d failure(s)\n", failures);
    return failures;
}
