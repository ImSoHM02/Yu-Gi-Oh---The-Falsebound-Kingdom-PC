/*
 * The game's static data tables, writable on the host, and the typed edits that data mods make to them
 * (port_data_tables.h, docs/mods.md "Stage 2").
 *
 * Contents:
 *   - the writable tables the game reads (`monster_defs` and the others), copies of the disc's tables (port_dol_data.c reads them from
 *     the disc image's main.dol at start; the decomp's card_tables.c and card_data_missions.inc are not compiled on PC, so the program
 *     has no copy of its own: docs/dol-data.md);
 *   - the field tables: one row per member of MonsterDef, MarshalDef, SkillDef, GrowthRec, ArenaDef and StageDef, named like
 *     the decomp's members, with the type and the range a value must have;
 *   - the resolver (section + key + value -> checked edits), the writer, and the dump.
 *
 * A name in a mod file is a path through these tables: `[monster.42]` selects element 42, `ability.1.kind` descends into
 * member ability, element 1, member kind. A member that is an array takes an index (`aff.1 = 5`) or a whole array
 * (`aff = [1, 2, 3]`).
 */
#include "port_data_tables.h"

#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <game/card.h>
#include <game/marshal.h>
#include <game/scene_def.h>
#include <game/map_types.h>

#include "port_arena_check.h"
#include "port_arenas.h"
#include "port_dol_data.h"
#include "port_enemy_routes.h"
#include "port_events.h"
#include "port_fx_skin.h"
#include "port_missions.h"
#include "port_monsters.h"
#include "port_props.h"
#include "port_stages.h"
#include "port_text.h"

/* ---- the writable tables the game reads (their originals are the disc's, port_dol_data.c) ----------------------------------- */

ArenaDef arena_defs[ARENA_DEF_COUNT];
StageTable stage_table;
/* PC: room for the new monsters of mods (ids up to MONSTER_CAP - 1; card.h), and the blank card after them */
MonsterDef monster_defs[MONSTER_CAP];
MarshalDef marshal_defs[MARSHAL_COUNT];
u16 exp_table[100];
GrowthRec monster_growth[12 * 20];
u8 marshal_growth[10][3];
u16 affinity_bonus[3][11][5];
u8 affinity_thresholds[5];
SkillDef skill_defs[SKILL_COUNT];
const char* skill_dev_names[SKILL_COUNT];
static char g_skill_names[SKILL_COUNT][PORT_SKILL_NAME_SIZE];
u16 monster_card_numbers[MONSTER_CAP + 1];

/*
 * The mission tables (card_data_missions.inc on the console; the PC copy of card_data.c declares them and this file defines them). The
 * game reaches the missions through the pointer table mission_defs, which points at the port's copy of the 53 missions (the three
 * stories one after the other, as in the DOL); the start units, the debug duels and the mission counts are read by name.
 *
 * BattleSetup is declared in card_data.h, whose declarations of the tables defined in this file are `const`; a copy of its layout (0x13
 * bytes, pointer-free) is used here instead.
 */
typedef struct PortBattleSetup {
    u8 scene_arg;
    u8 variant;
    UnitSetup foe;
} PortBattleSetup;
/* (0x13 bytes on the console; 16-bit monster ids make it larger on PC) */

#define MISSION_TOTAL (22 + 21 + 10)
static const int k_mission_rows[3] = { 22, 21, 10 };
/* the disc's 53 missions are one array per story here, each followed by room for the new missions of mods (port_missions.h) */
static const int k_retail_first[3] = { 0, 22, 43 };
#define MISSION_ROOM(s) (k_mission_rows[s] + PORT_NEW_MISSION_MAX)
static const int k_mission_first[3] = { 0, 22 + PORT_NEW_MISSION_MAX, 22 + 21 + 2 * PORT_NEW_MISSION_MAX };
MissionDef port_missions[MISSION_TOTAL + 3 * PORT_NEW_MISSION_MAX];
const MissionDef* mission_defs[3];
u8 mission_counts[3];
UnitSetup start_units[3][10];
PortBattleSetup debug_duels[2][10];

/* Copies a table's original (the disc's) into the game's copy, or clears the copy when the disc's main.dol was not read (the start check
 * refuses to run the game then; tools and the self test may still reset). */
static void copy_original(void* dst, int table, size_t n)
{
    const void* src = port_doldata_table(table);

    if (src != NULL) {
        memcpy(dst, src, n);
    } else {
        memset(dst, 0, n);
    }
}

static int g_tables_ready;

/* A new mission before a mod fills it in (docs/new-missions.md): no enemy army (a marshal of 0xFF is an empty unit, as in the retail
 * tables), every unit of the player allowed, up to eight of them, the hero's unit (marshal slot 0) required, stage 0. */
static void blank_mission(MissionDef* m)
{
    int u, k;

    memset(m, 0, sizeof(*m));
    m->deploy_max = 8;
    m->allowed = 0xFFFF;
    m->required = 0x0001;
    for (u = 0; u < ARMY_SLOTS; u++) {
        m->enemy[u].marshal = 0xFF;
        for (k = 0; k < ARMY_MONSTERS; k++) {
            m->enemy[u].monster[k].id = 0xFF;
            memset(m->enemy[u].monster[k].skill, 0xFF, sizeof(m->enemy[u].monster[k].skill));
        }
    }
}

/* A new monster's member edits are resolved against this scratch definition (and card number 0) and moved onto its id when the
 * mods are installed (port_data_apply_newmon_field). */
static MonsterDef g_newmon_scratch;

/*
 * (History: card_tables.c used to write the Special module, the 20-byte attack block and the ability values of
 * MonsterDef, and the module of SkillDef, as the console's big-endian bytes through a union, so on the host they read
 * byte-swapped; a "host layout" rebuild here fixed them at start, switchable with PORT_TABLE_FIX. The decomp now types
 * those members and writes real values, so the copies below are used as they are and PORT_TABLE_FIX is gone. The self
 * test compares every member against the bytes of the user's main.dol: port_selftest_moddata.c "table values".)
 */
void* port_data_arena_defs(void)
{
    return arena_defs;
}

void port_data_tables_reset(void)
{
    const u16* card_numbers = (const u16*)port_doldata_table(PDT_CARD_NUMBER);
    const u8* counts;
    int i;

    copy_original(arena_defs, PDT_ARENA, sizeof(arena_defs));
    copy_original(&stage_table, PDT_STAGE, sizeof(stage_table));
    copy_original(monster_defs, PDT_MONSTER, sizeof(MonsterDef) * MONSTER_COUNT);
    memset(&monster_defs[MONSTER_COUNT], 0, sizeof(monster_defs) - sizeof(MonsterDef) * MONSTER_COUNT);
    copy_original(marshal_defs, PDT_MARSHAL, sizeof(marshal_defs));
    copy_original(exp_table, PDT_EXP, sizeof(exp_table));
    copy_original(monster_growth, PDT_GROWTH, sizeof(monster_growth));
    copy_original(marshal_growth, PDT_MARSHAL_GROWTH, sizeof(marshal_growth));
    copy_original(affinity_bonus, PDT_AFFINITY, sizeof(affinity_bonus));
    copy_original(affinity_thresholds, PDT_AFFINITY_THRESHOLDS, sizeof(affinity_thresholds));
    copy_original(skill_defs, PDT_SKILL, sizeof(skill_defs));
    copy_original(g_skill_names, PDT_SKILL_NAMES, sizeof(g_skill_names));
    for (i = 0; i < SKILL_COUNT; i++) {
        g_skill_names[i][PORT_SKILL_NAME_SIZE - 1] = '\0';
        skill_dev_names[i] = g_skill_names[i];
    }
    /* PC layout of the card numbers (card_data.h): the retail monsters, then 9999 (none) for every new id, then the blank card at
     * MONSTER_CAP, after the definitions as on the console (whose MONSTER_CAP is its MONSTER_NONE, 0xBB); monster_from_card_number answers
     * MONSTER_CAP for it, which port_mon_picture reads as the blank picture */
    for (i = 0; i < MONSTER_CAP + 1; i++) {
        monster_card_numbers[i] = card_numbers != NULL && i < MONSTER_COUNT ? card_numbers[i] : 9999;
    }
    monster_card_numbers[MONSTER_CAP] = card_numbers != NULL ? card_numbers[MONSTER_COUNT] : 0;
    counts = (const u8*)port_doldata_table(PDT_MISSION);
    for (i = 0; i < 3; i++) {
        int m;

        mission_defs[i] = &port_missions[k_mission_first[i]];
        if (counts != NULL) {
            memcpy(&port_missions[k_mission_first[i]], counts + sizeof(MissionDef) * (size_t)k_retail_first[i],
                   sizeof(MissionDef) * (size_t)k_mission_rows[i]);
        } else {
            memset(&port_missions[k_mission_first[i]], 0, sizeof(MissionDef) * (size_t)k_mission_rows[i]);
        }
        for (m = k_mission_rows[i]; m < MISSION_ROOM(i); m++) {
            blank_mission(&port_missions[k_mission_first[i] + m]);
        }
        /* the counts after the missions (port_dol_data.h); the check made sure they are the arrays' sizes */
        mission_counts[i] = counts != NULL ? counts[sizeof(MissionDef) * MISSION_TOTAL + i] : 0;
    }
    port_missions_reset(); /* no new missions: the counts above are the game's */
    copy_original(start_units, PDT_START_UNIT, sizeof(start_units));
    copy_original(debug_duels, PDT_DEBUG_DUEL, sizeof(debug_duels));
    port_monsters_reset();
    port_stages_reset(); /* the base rows and scenery offset tables of stages 23..29 (new stages of mods, port_stages.h) */
    port_arenas_reset(); /* arena 19's scenery offset table and the new arenas of mods (port_arenas.h) */
}

void port_data_tables_init(void)
{
    if (g_tables_ready) {
        return;
    }
    port_doldata_init(); /* the disc's main.dol: its tables are the originals */
    port_data_tables_reset();
    port_text_init();
    port_events_init();
    g_tables_ready = 1;
}

/* ---- field tables --------------------------------------------------------------------------------------------------- */

typedef enum FieldKind {
    FK_U8,
    FK_S8,
    FK_U16,
    FK_S16,
    FK_U32,
    FK_S32,
    FK_F32,
    FK_BITS,   /* a bit-field of the struct: read and written through get/set */
    FK_TEXT,   /* a message of the text bank, computed from the element id */
    FK_STRUCT, /* a member that is itself a struct (or an array of them) */
} FieldKind;

typedef struct StructDef StructDef;

typedef struct PortDataField {
    const char* name;
    uint8_t kind;
    uint8_t ndims;     /* array dimensions of the member, 0 = a single value */
    uint8_t bits;      /* FK_BITS: width */
    uint8_t has_range; /* min/max below apply (they only narrow the type's own range) */
    uint16_t dims[3];
    uint32_t strides[3]; /* bytes between elements, per dimension */
    uint32_t offset;     /* from the struct (or from `ext_base`) */
    int first;           /* index of the first array element (1 for experience levels) */
    int64_t min, max;
    const StructDef* sub;
    uint32_t (*get)(const void* st);
    void (*set)(void* st, uint32_t v);
    const void* ext_base; /* the member lives in another array indexed by the element id (the card number) */
    uint32_t ext_stride;
    uint16_t text_base;   /* FK_TEXT: message id = text_base + id * text_mul + first array index */
    uint16_t text_mul;
    uint16_t id_max;      /* FK_TEXT: the message exists for element ids up to this one only (0 = the whole table) */
    int (*valid)(int64_t v); /* integer members: a further check of the value (the range is checked first) */
    const char* valid_what;  /* what `valid` accepts, for the message */
} PortDataField;

struct StructDef {
    const PortDataField* fields;
    int n;
};

typedef struct TableDef {
    const char* name;
    void* base;
    uint32_t elem_size; /* bytes of one element of the last dimension */
    int ndim;           /* ids in the section name: 0 (a single block), 1 or 2 */
    int dims[2];
    const StructDef* sd;
    const char* what;   /* for messages */
    const int* rows;    /* ndim 2: != NULL when the rows of each first id differ (the missions: 22, 21, 10); element (a, b) is then */
    const int* first;   /* element first[a] + b of `base` */
    int extra_rows;     /* ndim 2 with rows: ids past rows[a] that are accepted too (the missions: room for new missions, port_missions.h) */
} TableDef;

/* bit-field access */
#define BITS_FN(T, id, member)                                                                                         \
    static uint32_t get_##T##_##id(const void* p)                                                                      \
    {                                                                                                                  \
        return (uint32_t)((const T*)p)->member;                                                                        \
    }                                                                                                                  \
    static void set_##T##_##id(void* p, uint32_t v)                                                                    \
    {                                                                                                                  \
        ((T*)p)->member = v;                                                                                           \
    }

BITS_FN(MonsterDef, class_id, class_id)
BITS_FN(MonsterDef, growth_class, growth_class)
BITS_FN(MonsterDef, slot_mask, slot_mask)
BITS_FN(MonsterDef, energy, energy)
BITS_FN(MonsterDef, move_kind, move_kind)
BITS_FN(MonsterDef, speed, speed)
BITS_FN(MonsterDef, fx_module, fxm.w.fx_module)
BITS_FN(MonsterDef, fx_arg, fxm.b.fx_arg)
BITS_FN(MarshalDef, growth_class, growth_class)
BITS_FN(MarshalDef, battle_power, battle_power)
BITS_FN(MarshalDef, life_power, life_power)
BITS_FN(MarshalDef, action_power, action_power)
BITS_FN(SkillDef, category, category)
BITS_FN(SkillDef, target_mode, target_mode)
BITS_FN(SkillDef, start_stock, start_stock)
BITS_FN(SkillDef, price, price)
BITS_FN(SkillDef, refill_price, refill_price)
BITS_FN(SkillDef, max_uses, max_uses)
BITS_FN(SkillDef, fx_module, fxm.w.fx_module)
BITS_FN(SkillDef, fx_arg, fxm.b.fx_arg)

/*
 * The slots of effect/Z_MODULE.MRG that hold a module (the special attacks and the skill cards; docs/rel-module-table.md): 50 of its 311
 * slots. A special attack or a card that names another slot would load nothing on the console (the read of an empty slot) and runs the
 * "finished at once" stub on the PC, so a mod may only name these, or 0xFFF (no effect).
 */
static const uint16_t k_z_modules[] = { 8,   9,   10,  20,  30,  34,  37,  39,  42,  47,  48,  61,  64,  68,  69,  71,  75,
                                        88,  94,  97,  98,  110, 111, 121, 132, 149, 150, 151, 154, 162, 163, 164, 168, 171,
                                        175, 180, 181, 182, 257, 261, 267, 269, 270, 271, 273, 276, 278, 298, 299, 310 };

static int valid_z_module(int64_t v)
{
    size_t i;

    if (v == 0xFFF) {
        return 1;
    }
    for (i = 0; i < sizeof(k_z_modules) / sizeof(k_z_modules[0]); i++) {
        if (k_z_modules[i] == v) {
            return 1;
        }
    }
    /* a value the disc's tables use stays usable, so a dump loads back unchanged: the retail skill card 50 names slot 306, which holds no
     * module */
    {
        const MonsterDef* mon = (const MonsterDef*)port_doldata_table(PDT_MONSTER);
        const SkillDef* sk = (const SkillDef*)port_doldata_table(PDT_SKILL);

        for (i = 0; mon != NULL && i < MONSTER_COUNT; i++) {
            if (mon[i].fxm.w.fx_module == v) {
                return 1;
            }
        }
        for (i = 0; sk != NULL && i < SKILL_COUNT; i++) {
            if (sk[i].fxm.w.fx_module == v) {
                return 1;
            }
        }
    }
    return 0;
}

#define Z_MODULE_WHAT "a special-attack module (one of the 50 slots of Z_MODULE.MRG that hold one: 8, 9, 10, 20, 30, ..., 299, 310; docs/mods.md) or 4095 (none)"

#define NR .has_range = 0
#define RANGE(lo, hi) .has_range = 1, .min = (lo), .max = (hi)

#define F_SCALAR(K, T, n, m, r) { .name = n, .kind = K, .offset = (uint32_t)offsetof(T, m), r }
#define F_ARRAY(K, T, n, m, esz, cnt, r) { .name = n, .kind = K, .offset = (uint32_t)offsetof(T, m), .ndims = 1, .dims = { cnt }, .strides = { esz }, r }
#define F_ARRAY2(K, T, n, m, esz, c0, s0, c1, r) \
    { .name = n, .kind = K, .offset = (uint32_t)offsetof(T, m), .ndims = 2, .dims = { c0, c1 }, .strides = { s0, esz }, r }
/* a member of a nested struct, with its offset counted from the start of that struct (`base` is its name in T) */
#define F_REL(K, T, n, m, base, r) { .name = n, .kind = K, .offset = (uint32_t)(offsetof(T, m) - offsetof(T, base)), r }
#define F_SUB(n, T, m, sd_) { .name = n, .kind = FK_STRUCT, .offset = (uint32_t)offsetof(T, m), .sub = sd_, NR }
#define F_BITS(T, n, id, nbits, r) { .name = n, .kind = FK_BITS, .bits = nbits, .get = get_##T##_##id, .set = set_##T##_##id, r }
#define F_STRUCT(n, T, m, sd_, cnt, r) \
    { .name = n, .kind = FK_STRUCT, .offset = (uint32_t)offsetof(T, m), .ndims = 1, .dims = { cnt }, .strides = { (uint32_t)sizeof(((T*)0)->m[0]) }, .sub = sd_, r }
#define F_TEXT(n, base, mul, idmax) { .name = n, .kind = FK_TEXT, .text_base = base, .text_mul = mul, .id_max = idmax, NR }

#define K_U8 FK_U8
#define K_S8 FK_S8
#define K_U16 FK_U16
#define K_S16 FK_S16
#define K_U32 FK_U32
#define K_S32 FK_S32
#define K_F32 FK_F32

#define SD(a) { a, (int)(sizeof(a) / sizeof((a)[0])) }

/* -- scenery: placements, lights, environments (scene_def.h) -- */

static const PortDataField k_placement_fields[] = {
    F_SCALAR(K_U16, ModelPlacement, "model_id", model_id, NR),
    F_ARRAY(K_S16, ModelPlacement, "pos", pos, 2, 3, NR),
    F_ARRAY(K_S16, ModelPlacement, "rot_deg", rot_deg, 2, 3, NR),
    F_SCALAR(K_U8, ModelPlacement, "flags_e", flags_e, NR),
    F_SCALAR(K_U8, ModelPlacement, "flags_f", flags_f, NR),
    F_ARRAY(K_U32, ModelPlacement, "joint_mask", joint_mask, 4, 3, NR),
};
static const StructDef k_placement_sd = SD(k_placement_fields);

static const PortDataField k_light_fields[] = {
    F_SCALAR(K_U8, SceneLight, "flags", flags, NR),
    F_ARRAY(K_U8, SceneLight, "color", color, 1, 4, NR),
    F_ARRAY(K_F32, SceneLight, "pos", pos, 4, 3, NR),
    F_ARRAY(K_F32, SceneLight, "interest", interest, 4, 3, NR),
    F_ARRAY(K_U32, SceneLight, "desc", desc, 4, 6, NR),
};
static const StructDef k_light_sd = SD(k_light_fields);

static const PortDataField k_env_fields[] = {
    F_SCALAR(K_U8, SceneEnv, "fog_type", fog_type, NR),
    F_ARRAY(K_U8, SceneEnv, "fog_color", fog_color, 1, 4, NR),
    F_SCALAR(K_F32, SceneEnv, "fog_start", fog_start, NR),
    F_SCALAR(K_F32, SceneEnv, "fog_end", fog_end, NR),
    F_STRUCT("light", SceneEnv, light, &k_light_sd, SCENE_LIGHTS, NR),
};
static const StructDef k_env_sd = SD(k_env_fields);

static const PortDataField k_stage_fields[] = {
    F_STRUCT("place", StageDef, place, &k_placement_sd, MODEL_PLACEMENTS, NR),
    F_STRUCT("env", StageDef, env, &k_env_sd, SCENE_STORIES, NR),
};
static const StructDef k_stage_sd = SD(k_stage_fields);

static const PortDataField k_arena_fields[] = {
    F_STRUCT("place", ArenaDef, place, &k_placement_sd, MODEL_PLACEMENTS, NR),
    F_STRUCT("env", ArenaDef, env, &k_env_sd, SCENE_STORIES, NR),
    /* Vec cam_pos_a[10][3]: [cursor position][row] then x, y, z */
    { .name = "cam_pos_a", .kind = FK_F32, .offset = (uint32_t)offsetof(ArenaDef, cam_pos_a), .ndims = 3, .dims = { 10, 3, 3 },
      .strides = { 36, 12, 4 }, NR },
    F_ARRAY2(K_F32, ArenaDef, "cam_pos_b", cam_pos_b, 4, 5, 12, 3, NR),
    F_ARRAY2(K_F32, ArenaDef, "cam_pos_c", cam_pos_c, 4, 5, 12, 3, NR),
    F_ARRAY(K_U16, ArenaDef, "cursor_mask", cursor_mask, 2, 3, NR),
    F_SCALAR(K_U16, ArenaDef, "cursor_mask_b", cursor_mask_b, NR),
    F_SCALAR(K_U16, ArenaDef, "cursor_mask_c", cursor_mask_c, NR),
    F_SCALAR(K_F32, ArenaDef, "cam_max", cam_max, NR),
};
static const StructDef k_arena_sd = SD(k_arena_fields);

/* -- monsters, marshals, skill cards (card.h) -- */

static const PortDataField k_ability_fields[] = {
    F_REL(K_U8, MonsterDef, "req_level", ability[0].req_level, ability, RANGE(0, MAX_LEVEL)),
    F_REL(K_U8, MonsterDef, "kind", ability[0].kind, ability, NR),
    F_REL(K_U16, MonsterDef, "value", ability[0].value, ability, NR),
    F_TEXT("name", 0x321, 3, 0),
};
static const StructDef k_ability_sd = SD(k_ability_fields);

static const PortDataField k_battle_art_fields[] = {
    F_REL(K_U8, MonsterDef, "req_level", battle_art.req_level, battle_art, RANGE(0, MAX_LEVEL)),
    F_REL(K_U8, MonsterDef, "kind", battle_art.kind, battle_art, NR),
    F_REL(K_U16, MonsterDef, "value", battle_art.value, battle_art, NR),
};
static const StructDef k_battle_art_sd = SD(k_battle_art_fields);

static const PortDataField k_special_fields[] = {
    F_REL(K_U8, MonsterDef, "req_level", special.req_level, special, RANGE(0, MAX_LEVEL)),
    F_REL(K_U8, MonsterDef, "target_kind", special.target_kind, special, NR),
    F_REL(K_U8, MonsterDef, "target_mode", special.target_mode, special, NR),
    F_REL(K_U8, MonsterDef, "eff_up", special.eff_up, special, NR),
    F_REL(K_U16, MonsterDef, "eff_val", special.eff_val, special, NR),
    F_REL(K_U16, MonsterDef, "eff_val2", special.eff_val2, special, NR),
};
static const StructDef k_special_sd = SD(k_special_fields);

static const PortDataField k_monster_fields[] = {
    F_BITS(MonsterDef, "class_id", class_id, 4, NR),
    F_BITS(MonsterDef, "growth_class", growth_class, 4, RANGE(0, 11)),
    F_BITS(MonsterDef, "slot_mask", slot_mask, 4, NR),
    F_BITS(MonsterDef, "energy", energy, 4, RANGE(0, 12)),
    F_BITS(MonsterDef, "move_kind", move_kind, 4, NR),
    F_BITS(MonsterDef, "speed", speed, 4, RANGE(0, 4)),
    F_SCALAR(K_U8, MonsterDef, "size_class", size_class, NR),
    F_SCALAR(K_U8, MonsterDef, "luck", luck, NR),
    F_SCALAR(K_U8, MonsterDef, "initiative", initiative, NR),
    F_ARRAY(K_U8, MonsterDef, "aff", aff, 1, 3, NR),
    F_SCALAR(K_U8, MonsterDef, "unk9", unk9, NR),
    F_SCALAR(K_U16, MonsterDef, "book_order", book_order, RANGE(0, 9999)), /* 16-bit on PC (card.h): 4-digit grid numbers */
    F_SCALAR(K_U16, MonsterDef, "alpha_order", alpha_order, RANGE(0, 9999)),
    { .name = "fx_module", .kind = FK_BITS, .bits = 12, .get = get_MonsterDef_fx_module, .set = set_MonsterDef_fx_module, NR, .valid = valid_z_module,
      .valid_what = Z_MODULE_WHAT },
    F_BITS(MonsterDef, "fx_arg", fx_arg, 4, NR),
    F_SCALAR(K_U16, MonsterDef, "base_hp", base_hp, NR),
    F_SCALAR(K_U16, MonsterDef, "base_atk", base_atk, NR),
    F_SCALAR(K_U16, MonsterDef, "base_def", base_def, NR),
    F_SCALAR(K_U16, MonsterDef, "size_x", size_x, NR),
    F_SCALAR(K_U16, MonsterDef, "size_y", size_y, NR),
    F_SCALAR(K_U16, MonsterDef, "size_z", size_z, NR),
    F_ARRAY2(K_U16, MonsterDef, "anim_win", anim_win, 2, 2, 4, 2, NR),
    F_SUB("battle_art", MonsterDef, battle_art, &k_battle_art_sd),
    F_SUB("special", MonsterDef, special, &k_special_sd),
    { .name = "ability", .kind = FK_STRUCT, .offset = (uint32_t)offsetof(MonsterDef, ability), .ndims = 1, .dims = { 3 },
      .strides = { (uint32_t)sizeof(((MonsterDef*)0)->ability[0]) }, .sub = &k_ability_sd, NR },
    { .name = "card_number", .kind = FK_U16, .ext_base = monster_card_numbers, .ext_stride = 2, RANGE(0, 9999) },
    /* mods stage 3b: the basic attack's effect module (B_MODULE.MRG slot; port_monsters.c, MON_FX_B in card.h) */
    { .name = "basic_effect", .kind = FK_U8, .ext_base = port_mon_fx_b_table, .ext_stride = 1, RANGE(0, PORT_FX_B_MAX) },
    F_TEXT("name", 0xB7, 1, 0),
    F_TEXT("battle_art_name", 0x1AB, 1, 0),
    F_TEXT("battle_art_desc", 0x690, 1, 0xB6),
    F_TEXT("special_name", 0x266, 1, 0),
    F_TEXT("special_desc", 0x747, 1, 0xB6),
};
static const StructDef k_monster_sd = SD(k_monster_fields);

static const PortDataField k_marshal_fields[] = {
    F_BITS(MarshalDef, "growth_class", growth_class, 4, RANGE(0, 9)),
    F_BITS(MarshalDef, "battle_power", battle_power, 4, RANGE(0, 10)),
    F_BITS(MarshalDef, "life_power", life_power, 4, RANGE(0, 10)),
    F_BITS(MarshalDef, "action_power", action_power, 4, RANGE(0, 10)),
    F_ARRAY(K_U8, MarshalDef, "aff", aff, 1, 3, NR),
    F_SCALAR(K_U8, MarshalDef, "unk5", unk5, NR),
    F_SCALAR(K_U8, MarshalDef, "ability_level", ability_level, NR),
    F_SCALAR(K_U8, MarshalDef, "ability", ability, NR),
    F_ARRAY(K_U8, MarshalDef, "unk8", unk8, 1, 2, NR),
    F_TEXT("name", 0x172, 1, 0),
};
static const StructDef k_marshal_sd = SD(k_marshal_fields);

static const PortDataField k_skill_fields[] = {
    F_SCALAR(K_U8, SkillDef, "unk0", req_level, NR), /* key kept: mod files and the toolkit name it unk0 */
    F_BITS(SkillDef, "category", category, 4, NR),
    F_BITS(SkillDef, "target_mode", target_mode, 4, NR),
    F_SCALAR(K_U8, SkillDef, "effect", effect, NR),
    F_SCALAR(K_U8, SkillDef, "sub_effect", sub_effect, NR),
    F_SCALAR(K_U16, SkillDef, "value", value, NR),
    F_SCALAR(K_U16, SkillDef, "value2", value2, NR),
    F_BITS(SkillDef, "start_stock", start_stock, 1, NR),
    F_BITS(SkillDef, "price", price, 15, NR),
    F_BITS(SkillDef, "refill_price", refill_price, 13, NR),
    F_BITS(SkillDef, "max_uses", max_uses, 3, NR),
    { .name = "fx_module", .kind = FK_BITS, .bits = 12, .get = get_SkillDef_fx_module, .set = set_SkillDef_fx_module, NR, .valid = valid_z_module,
      .valid_what = Z_MODULE_WHAT },
    F_BITS(SkillDef, "fx_arg", fx_arg, 4, NR),
    F_TEXT("name", 0x552, 1, 0),
};
static const StructDef k_skill_sd = SD(k_skill_fields);

/* -- growth and level tables -- */

static const PortDataField k_growth_fields[] = {
    F_SCALAR(K_U8, GrowthRec, "min", min, NR),
    F_SCALAR(K_U8, GrowthRec, "max", max, NR),
    F_SCALAR(K_U8, GrowthRec, "hp", hp, NR),
    F_SCALAR(K_U8, GrowthRec, "unk3", unk3, NR),
    F_SCALAR(K_U8, GrowthRec, "energy", energy, NR),
};
static const StructDef k_growth_sd = SD(k_growth_fields);

typedef struct ExpTable {
    u16 level[100];
} ExpTable;
static const PortDataField k_exp_fields[] = {
    { .name = "level", .kind = FK_U16, .ndims = 1, .dims = { 100 }, .strides = { 2 }, .first = 1, NR },
};
static const StructDef k_exp_sd = SD(k_exp_fields);

static const PortDataField k_marshal_growth_fields[] = {
    { .name = "period", .kind = FK_U8, .ndims = 1, .dims = { 3 }, .strides = { 1 }, NR },
};
static const StructDef k_marshal_growth_sd = SD(k_marshal_growth_fields);

static const PortDataField k_affinity_fields[] = {
    { .name = "bonus", .kind = FK_U16, .ndims = 1, .dims = { 5 }, .strides = { 2 }, NR },
};
static const StructDef k_affinity_sd = SD(k_affinity_fields);

static const PortDataField k_affinity_thresholds_fields[] = {
    { .name = "value", .kind = FK_U8, .ndims = 1, .dims = { 5 }, .strides = { 1 }, NR },
};
static const StructDef k_affinity_thresholds_sd = SD(k_affinity_thresholds_fields);

/* -- missions, enemy armies, start units, debug duels (marshal.h, card_data.h). Member names as the toolkit's Text & Data tab writes them
 * (MissionDef's unk1, unk2, unk4 are deploy_max, allowed, required; UnitSetup's exp values are levels), so its edits files load as mods. -- */

/* A roster monster, 0xFF (none), or the id of a new monster: whether a mod defines it is checked when the set is installed
 * (port_data_apply_field), once the ids are planned. */
static int valid_unit_monster(int64_t v)
{
    return v <= 0xB0 || v == 0xFF || (v <= 0xFFFF && port_monsters_id_usable((int)v));
}

static int valid_unit_skill(int64_t v)
{
    return v < SKILL_COUNT || v == 0xFF;
}

static const PortDataField k_unit_monster_fields[] = {
    F_SCALAR(K_U8, UnitSetupMonster, "level", exp, RANGE(0, MAX_LEVEL)),
    { .name = "id", .kind = FK_U16, .offset = (uint32_t)offsetof(UnitSetupMonster, id), NR, .valid = valid_unit_monster,
      .valid_what = "a playable monster (0 to 176), 255 (none) or a new monster's id (187 to 9999, not a reserved id)" },
    { .name = "skill", .kind = FK_U8, .offset = (uint32_t)offsetof(UnitSetupMonster, skill), .ndims = 1, .dims = { 3 }, .strides = { 1 }, NR,
      .valid = valid_unit_skill, .valid_what = "an item (0 to 60) or 255 (none)" },
};
static const StructDef k_unit_monster_sd = SD(k_unit_monster_fields);

static const PortDataField k_unit_fields[] = {
    F_SCALAR(K_U8, UnitSetup, "marshal_level", marshal_exp, RANGE(0, MAX_LEVEL)),
    F_SCALAR(K_U8, UnitSetup, "marshal", marshal, NR),
    F_STRUCT("monster", UnitSetup, monster, &k_unit_monster_sd, ARMY_MONSTERS, NR),
};
static const StructDef k_unit_sd = SD(k_unit_fields);

static const PortDataField k_mission_fields[] = {
    F_SCALAR(K_U8, MissionDef, "stage", stage, RANGE(0, PORT_STAGE_ID_LAST)), /* the disc's stages 0..26, and the new stages 27 and 28 of mods (port_stages.h) */
    F_SCALAR(K_U8, MissionDef, "deploy_max", deploy_max, RANGE(0, 10)),
    F_SCALAR(K_U16, MissionDef, "allowed", allowed, NR),
    F_SCALAR(K_U16, MissionDef, "required", required, NR),
    F_STRUCT("enemy", MissionDef, enemy, &k_unit_sd, ARMY_SLOTS, NR),
};
static const StructDef k_mission_sd = SD(k_mission_fields);

/* A duel's scene_arg is the battle's arena (debug_duel_setup writes it to debug variable 3, which battle_enter takes as the arena): every
 * value the disc has can hold a battle, so the rule of port_arena_check.h refuses exactly the arenas that cannot. */
static int valid_duel_arena(int64_t v)
{
    char why[300];

    return port_arena_usable((int)v, why, sizeof(why));
}

static const PortDataField k_debug_duel_fields[] = {
    { .name = "scene_arg", .kind = FK_U8, .offset = (uint32_t)offsetof(PortBattleSetup, scene_arg), NR, .valid = valid_duel_arena,
      .valid_what = "an arena that can hold a battle (0 to 18 on the retail disc: 19 has no camera position and hangs the battle, 20 and more crash it; "
                    "arena 19 or a new arena 20 to 49 that the mod defines with [new_arena.<id>])" },
    F_SCALAR(K_U8, PortBattleSetup, "variant", variant, RANGE(0, 2)),
    F_SUB("foe", PortBattleSetup, foe, &k_unit_sd),
};
static const StructDef k_debug_duel_sd = SD(k_debug_duel_fields);

static const TableDef k_tables[] = {
    { "monster", monster_defs, sizeof(MonsterDef), 1, { MONSTER_COUNT, 0 }, &k_monster_sd, "monster (ids 0..0xBA)" },
    { "marshal", marshal_defs, sizeof(MarshalDef), 1, { MARSHAL_COUNT, 0 }, &k_marshal_sd, "marshal" },
    { "skill", skill_defs, sizeof(SkillDef), 1, { SKILL_COUNT, 0 }, &k_skill_sd, "item" },
    { "growth", monster_growth, sizeof(GrowthRec), 2, { 12, 20 }, &k_growth_sd, "growth row (class 0..11, level group 0..19)" },
    { "exp", exp_table, sizeof(ExpTable), 0, { 0, 0 }, &k_exp_sd, "experience table" },
    { "marshal_growth", marshal_growth, 3, 1, { 10, 0 }, &k_marshal_growth_sd, "marshal growth class" },
    { "affinity", affinity_bonus, 10, 2, { 3, 11 }, &k_affinity_sd, "affinity bonus row (stat 0..2, value 0..10)" },
    { "affinity_thresholds", affinity_thresholds, 5, 0, { 0, 0 }, &k_affinity_thresholds_sd, "affinity thresholds" },
    { "arena", arena_defs, sizeof(ArenaDef), 1, { ARENA_DEF_COUNT, 0 }, &k_arena_sd, "arena" },
    { "stage", &stage_table, sizeof(StageDef), 1, { STAGE_DEF_COUNT, 0 }, &k_stage_sd, "stage" },
    { "mission", port_missions, sizeof(MissionDef), 2, { 3, 22 }, &k_mission_sd,
      "mission (story 0..2 or yugi, seto, joey; mission 0..21 / 0..20 / 0..9, and new missions after those)", k_mission_rows, k_mission_first,
      PORT_NEW_MISSION_MAX },
    { "start_unit", start_units, sizeof(UnitSetup), 2, { 3, 10 }, &k_unit_sd, "start unit (story 0..2, unit 0..9)" },
    { "debug_duel", debug_duels, sizeof(PortBattleSetup), 2, { 2, 10 }, &k_debug_duel_sd, "debug duel (set 0..1, entry 0..9)" },
};
#define N_TABLES ((int)(sizeof(k_tables) / sizeof(k_tables[0])))

int port_data_table_count(void)
{
    return N_TABLES;
}

const char* port_data_table_name(int index)
{
    return index >= 0 && index < N_TABLES ? k_tables[index].name : NULL;
}

/* ---- reading and writing leaves ------------------------------------------------------------------------------------- */

static int64_t kind_min(int kind)
{
    switch (kind) {
    case FK_S8: return -128;
    case FK_S16: return -32768;
    case FK_S32: return INT32_MIN;
    default: return 0;
    }
}

static int64_t kind_max(int kind)
{
    switch (kind) {
    case FK_U8: return 0xFF;
    case FK_S8: return 127;
    case FK_U16: return 0xFFFF;
    case FK_S16: return 32767;
    case FK_U32: return 0xFFFFFFFFll;
    case FK_S32: return INT32_MAX;
    default: return 0;
    }
}

static void read_leaf(const PortDataField* f, const void* p, int64_t* iv, double* fv)
{
    switch (f->kind) {
    case FK_U8: *iv = *(const uint8_t*)p; break;
    case FK_S8: *iv = *(const int8_t*)p; break;
    case FK_U16: *iv = *(const uint16_t*)p; break;
    case FK_S16: *iv = *(const int16_t*)p; break;
    case FK_U32: *iv = *(const uint32_t*)p; break;
    case FK_S32: *iv = *(const int32_t*)p; break;
    case FK_F32: *fv = *(const float*)p; break;
    case FK_BITS: *iv = f->get(p); break;
    default: break;
    }
}

static void write_leaf(const PortDataField* f, void* p, int64_t iv, double fv)
{
    switch (f->kind) {
    case FK_U8: *(uint8_t*)p = (uint8_t)iv; break;
    case FK_S8: *(int8_t*)p = (int8_t)iv; break;
    case FK_U16: *(uint16_t*)p = (uint16_t)iv; break;
    case FK_S16: *(int16_t*)p = (int16_t)iv; break;
    case FK_U32: *(uint32_t*)p = (uint32_t)iv; break;
    case FK_S32: *(int32_t*)p = (int32_t)iv; break;
    case FK_F32: *(float*)p = (float)fv; break;
    case FK_BITS: f->set(p, (uint32_t)iv); break;
    default: break;
    }
}

void port_data_apply_field(const PortDataEdit* e)
{
    if (e->kind == PORT_EDIT_FIELD && e->field != NULL && e->target != NULL && e->mon_key[0] == '\0') {
        /* a unit's monster (start units, mission enemies, debug duels) may name a new monster only when an installed mod defines it */
        if (e->field == &k_unit_monster_fields[1] && e->ivalue > 0xB0 && e->ivalue != 0xFF && !MON_IS_ROSTER((int)e->ivalue)) {
            printf("[mods] %s = %lld (%s line %d): no installed mod defines a new monster with id %lld; not applied\n", e->key, (long long)e->ivalue,
                   e->file, e->line, (long long)e->ivalue);
            return;
        }
        write_leaf(e->field, e->target, e->ivalue, e->fvalue);
    }
}

void port_data_apply_newmon_field(const PortDataEdit* e, int id)
{
    uint8_t* t = (uint8_t*)e->target;
    uint8_t* s0 = (uint8_t*)&g_newmon_scratch;

    if (e->kind != PORT_EDIT_FIELD || e->field == NULL || t == NULL || id < MONSTER_COUNT || id >= MONSTER_CAP) {
        return;
    }
    if (t >= s0 && t < s0 + sizeof(g_newmon_scratch)) {
        write_leaf(e->field, (uint8_t*)&monster_defs[id] + (t - s0), e->ivalue, e->fvalue);
    } else if (e->field->ext_base != NULL && t == (const uint8_t*)e->field->ext_base + e->field->offset) {
        /* resolved against element 0 of the member's own table (card_number, basic_effect): moved onto the id */
        write_leaf(e->field, (uint8_t*)e->field->ext_base + (size_t)id * e->field->ext_stride + e->field->offset, e->ivalue, e->fvalue);
    }
}

/* ---- edit lists ----------------------------------------------------------------------------------------------------- */

void port_data_edits_free(PortDataEditList* l)
{
    int i;

    for (i = 0; i < l->n; i++) {
        free(l->v[i].text);
        free(l->v[i].codes);
        free(l->v[i].blob);
    }
    free(l->v);
    memset(l, 0, sizeof(*l));
}

static PortDataEdit* edit_new(PortDataEditList* l)
{
    PortDataEdit* e;

    if (l->n >= l->cap) {
        l->cap = l->cap ? l->cap * 2 : 32;
        l->v = (PortDataEdit*)realloc(l->v, (size_t)l->cap * sizeof(PortDataEdit));
        if (l->v == NULL) {
            abort();
        }
    }
    e = &l->v[l->n++];
    memset(e, 0, sizeof(*e));
    return e;
}

/* ---- the resolver --------------------------------------------------------------------------------------------------- */

typedef struct Walk {
    const TableDef* table;
    int id[2];
    PortDataEditList* out;
    char canon[112];
    int idx[3]; /* array indexes consumed on the way down, for text ids */
    int n_idx;
    char* err;
    size_t err_size;
    const char* mon_key; /* resolving the members of new monster `mon_key` (mods stage 3) */
} Walk;

static int werr(Walk* w, const char* fmt, ...)
{
    va_list ap;

    if (w->err != NULL && w->err_size > 0 && w->err[0] == '\0') {
        va_start(ap, fmt);
        vsnprintf(w->err, w->err_size, fmt, ap);
        va_end(ap);
    }
    return 0;
}

static int parse_index(const char* s, long* out)
{
    char* end;
    long v;

    if (s[0] == '\0' || !(isdigit((unsigned char)s[0]))) {
        return 0;
    }
    v = strtol(s, &end, 0);
    if (*end != '\0' || v < 0 || v > 0xFFFFFF) {
        return 0;
    }
    *out = v;
    return 1;
}

static int split_path(char* path, char** seg, int max)
{
    int n = 0;
    char* p = path;

    while (n < max) {
        char* dot = strchr(p, '.');

        seg[n++] = p;
        if (dot == NULL) {
            break;
        }
        *dot = '\0';
        p = dot + 1;
    }
    return n;
}

static const PortDataField* find_field(const StructDef* sd, const char* name)
{
    int i;

    for (i = 0; i < sd->n; i++) {
        if (strcmp(sd->fields[i].name, name) == 0) {
            return &sd->fields[i];
        }
    }
    return NULL;
}

static void list_fields(const StructDef* sd, char* out, size_t n)
{
    size_t len = 0;
    int i;

    out[0] = '\0';
    for (i = 0; i < sd->n && len + 24 < n; i++) {
        len += (size_t)snprintf(out + len, n - len, "%s%s", i ? ", " : "", sd->fields[i].name);
    }
}

/* Checks `item` as a value of field f and fills iv / fv. */
static int check_value(Walk* w, const PortDataField* f, const PortTomlValue* item, int64_t* iv, double* fv)
{
    if (f->kind == FK_F32) {
        double d;

        if (item->kind == PTOML_INT) {
            d = (double)item->i;
        } else if (item->kind == PTOML_FLOAT) {
            d = item->f;
        } else {
            return werr(w, "%s.%s needs a number", w->canon, f->name);
        }
        if (!isfinite(d) || fabs(d) > 3.0e38) {
            return werr(w, "%s: %g is not a usable float value", w->canon, d);
        }
        *fv = d;
        return 1;
    } else {
        int64_t lo, hi;

        if (item->kind != PTOML_INT) {
            return werr(w, "%s needs an integer", w->canon);
        }
        if (f->kind == FK_BITS) {
            lo = 0;
            hi = (1ll << f->bits) - 1;
        } else {
            lo = kind_min(f->kind);
            hi = kind_max(f->kind);
        }
        if (f->has_range) {
            if (f->min > lo) {
                lo = f->min;
            }
            if (f->max < hi) {
                hi = f->max;
            }
        }
        if (item->i < lo || item->i > hi) {
            return werr(w, "%s = %lld is out of range (%lld to %lld)", w->canon, (long long)item->i, (long long)lo, (long long)hi);
        }
        if (f->valid != NULL && !f->valid(item->i)) {
            return werr(w, "%s = %lld is not %s", w->canon, (long long)item->i, f->valid_what != NULL ? f->valid_what : "a usable value");
        }
        *iv = item->i;
        return 1;
    }
}

static void canon_append(Walk* w, const char* fmt, ...)
{
    size_t len = strlen(w->canon);
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(w->canon + len, sizeof(w->canon) - len, fmt, ap);
    va_end(ap);
}

static char* dup_str(const char* s)
{
    size_t n = strlen(s) + 1;
    char* d = (char*)malloc(n);

    if (d == NULL) {
        abort();
    }
    memcpy(d, s, n);
    return d;
}

/* A text edit for message `msg` with value v (a string, or an array of glyph codes). `what` names the member in messages. */
static int add_text_edit(Walk* w, int msg, const PortTomlValue* v, const char* what, const PortDataField* f, int wide)
{
    PortDataEdit* e;
    char why[160];
    int i;

    if (v->kind == PTOML_STR) {
        if (!port_text_check(v->s, why, sizeof(why))) {
            return werr(w, "%s: %s", what, why);
        }
    } else if (v->kind == PTOML_ARRAY) {
        if (v->n_items == 0 || v->n_items > 255) {
            return werr(w, "%s: glyph codes: 1 to 255 values expected", what);
        }
        for (i = 0; i < v->n_items; i++) {
            if (v->items[i].kind != PTOML_INT || v->items[i].i < 0 || v->items[i].i > 0x3FFF) {
                return werr(w, "%s: glyph codes are integers from 0 to 0x3FFF", what);
            }
        }
    } else {
        return werr(w, "%s needs a string (or an array of glyph codes)", what);
    }
    e = edit_new(w->out);
    e->kind = PORT_EDIT_TEXT;
    e->field = f;
    e->ivalue = msg;
    e->wide = wide;
    if (v->kind == PTOML_STR) {
        e->text = dup_str(v->s);
    } else {
        e->n_codes = v->n_items;
        e->codes = (uint16_t*)malloc((size_t)v->n_items * sizeof(uint16_t));
        if (e->codes == NULL) {
            abort();
        }
        for (i = 0; i < v->n_items; i++) {
            e->codes[i] = (uint16_t)v->items[i].i;
        }
    }
    snprintf(e->key, sizeof(e->key), "text.%d", msg);
    return 1;
}

static int text_edit(Walk* w, const PortDataField* f, const PortTomlValue* v)
{
    int msg = f->text_base + w->id[0] * f->text_mul + (w->n_idx > 0 ? w->idx[0] : 0);
    char what[140];
    int total = port_text_message_count();

    snprintf(what, sizeof(what), "%s", w->canon);
    if (w->mon_key != NULL) {
        int which;
        int before = w->out->n;

        switch (f->text_base) {
        case 0xB7: which = PORT_MON_TEXT_NAME; break;
        case 0x321: which = PORT_MON_TEXT_TRAIT0 + (w->n_idx > 0 ? w->idx[0] : 0); break;
        case 0x1AB: which = PORT_MON_TEXT_SPECIAL1; break;
        case 0x266: which = PORT_MON_TEXT_SPECIAL2; break;
        case 0x690: which = PORT_MON_TEXT_SPECIAL1_DESC; break;
        case 0x747: which = PORT_MON_TEXT_SPECIAL2_DESC; break;
        default: return werr(w, "%s: not a text of a monster", what);
        }
        if (!add_text_edit(w, 0, v, what, f, 0)) {
            return 0;
        }
        w->out->v[before].ivalue = -1;
        w->out->v[before].mon_text = which;
        snprintf(w->out->v[before].key, sizeof(w->out->v[before].key), "%s", w->canon);
        return 1;
    }
    if (f->id_max != 0 && w->id[0] > f->id_max) {
        return werr(w, "%s exists for ids 0..%d only (the game's text blocks end there)", what, f->id_max);
    }
    if (msg < 4 || msg >= total) {
        return werr(w, "%s: message %d is outside the text bank (4..%d)", what, msg, total - 1);
    }
    return add_text_edit(w, msg, v, what, f, 0);
}

static int walk(Walk* w, const StructDef* sd, uint8_t* base, char* const* seg, int nseg, const PortTomlValue* v)
{
    const PortDataField* f;
    char names[400];
    size_t canon_len = strlen(w->canon);
    int n_idx0 = w->n_idx;
    uint8_t* p;
    int d, consumed = 0, used = 1;
    int ok = 0;

    if (nseg <= 0) {
        return werr(w, "%s: a member name is missing", w->canon);
    }
    f = find_field(sd, seg[0]);
    if (f == NULL) {
        list_fields(sd, names, sizeof(names));
        return werr(w, "%s has no member \"%s\" (members: %s)", w->canon, seg[0], names);
    }
    canon_append(w, ".%s", f->name);
    if (f->ext_base != NULL) {
        p = (uint8_t*)f->ext_base + (size_t)w->id[0] * f->ext_stride + f->offset;
    } else {
        p = base + f->offset;
    }
    for (d = 0; d < f->ndims; d++) {
        long idx;

        if (used < nseg && parse_index(seg[used], &idx)) {
            if (idx < f->first || idx >= f->first + f->dims[d]) {
                werr(w, "%s: index %ld is out of range (%d to %d)", w->canon, idx, f->first, f->first + f->dims[d] - 1);
                goto done;
            }
            p += (size_t)(idx - f->first) * f->strides[d];
            canon_append(w, ".%ld", idx);
            if (w->n_idx < 3) {
                w->idx[w->n_idx++] = (int)(idx - f->first);
            }
            used++;
            consumed++;
        } else {
            break;
        }
    }
    {
        int rd = f->ndims - consumed; /* array dimensions left for an array value */

        if (f->kind == FK_STRUCT) {
            if (rd > 0) {
                werr(w, "%s needs an index (0 to %d) before the member name", w->canon, f->dims[consumed] - 1);
                goto done;
            }
            ok = walk(w, f->sub, p, seg + used, nseg - used, v);
            goto done;
        }
        if (nseg - used > 0) {
            werr(w, "%s has no member \"%s\"", w->canon, seg[used]);
            goto done;
        }
        if (f->kind == FK_TEXT) {
            if (rd > 0) {
                werr(w, "%s needs an index", w->canon);
                goto done;
            }
            ok = text_edit(w, f, v);
            goto done;
        }
        if (rd == 0) {
            PortDataEdit* e;
            int64_t iv = 0;
            double fv = 0;

            if (v->kind == PTOML_ARRAY) {
                werr(w, "%s is a single value, not an array", w->canon);
                goto done;
            }
            if (!check_value(w, f, v, &iv, &fv)) {
                goto done;
            }
            e = edit_new(w->out);
            e->kind = PORT_EDIT_FIELD;
            e->field = f;
            e->target = f->kind == FK_BITS ? (void*)base : (void*)p;
            e->ivalue = iv;
            e->fvalue = fv;
            snprintf(e->key, sizeof(e->key), "%s", w->canon);
            ok = 1;
        } else {
            /* an array value for the dimensions that are left (row-major) */
            int total = 1, i;
            int counts[3];
            uint32_t offs[3];

            for (i = 0; i < rd; i++) {
                counts[i] = f->dims[consumed + i];
                offs[i] = f->strides[consumed + i];
                total *= counts[i];
            }
            if (v->kind != PTOML_ARRAY) {
                werr(w, "%s is an array of %d values: set one element (%s.%d = ...) or give an array [...]", w->canon, total, w->canon, f->first);
                goto done;
            }
            if (v->n_items != total) {
                werr(w, "%s needs %d values, the array has %d", w->canon, total, v->n_items);
                goto done;
            }
            ok = 1;
            for (i = 0; i < total && ok; i++) {
                PortDataEdit* e;
                int64_t iv = 0;
                double fv = 0;
                int rem = i, dd;
                uint8_t* q = p;
                size_t klen = strlen(w->canon);
                int idxs[3];

                for (dd = rd - 1; dd >= 0; dd--) {
                    idxs[dd] = rem % counts[dd];
                    rem /= counts[dd];
                }
                for (dd = 0; dd < rd; dd++) {
                    q += (size_t)idxs[dd] * offs[dd];
                    canon_append(w, ".%d", idxs[dd] + f->first);
                }
                if (!check_value(w, f, &v->items[i], &iv, &fv)) {
                    ok = 0;
                } else {
                    e = edit_new(w->out);
                    e->kind = PORT_EDIT_FIELD;
                    e->field = f;
                    e->target = (void*)q;
                    e->ivalue = iv;
                    e->fvalue = fv;
                    snprintf(e->key, sizeof(e->key), "%s", w->canon);
                }
                w->canon[klen] = '\0';
            }
        }
    }
done:
    w->canon[canon_len] = '\0';
    w->n_idx = n_idx0;
    return ok;
}

/* The stories by name in [mission.<story>.<n>] and [start_unit.<story>.<n>]: yugi 0, seto (or kaiba) 1, joey 2. */
static int story_alias(const char* s)
{
    if (strcmp(s, "yugi") == 0) {
        return 0;
    }
    if (strcmp(s, "seto") == 0 || strcmp(s, "kaiba") == 0) {
        return 1;
    }
    if (strcmp(s, "joey") == 0) {
        return 2;
    }
    return -1;
}

static int parse_id_segment(Walk* w, const TableDef* t, const char* s, int dim, int* out)
{
    long v;

    if (dim == 0 && t->ndim == 2 && (strcmp(t->name, "mission") == 0 || strcmp(t->name, "start_unit") == 0) && story_alias(s) >= 0) {
        *out = story_alias(s);
        return 1;
    }
    if (!parse_index(s, &v)) {
        return werr(w, "[%s...]: \"%s\" is not an id number (decimal or 0x..); this table is selected by %d id(s) in the section name, for example [%s.%s]",
                    t->name, s, t->ndim, t->name, t->ndim == 2 ? "1.2" : "1");
    }
    if (dim == 1 && t->extra_rows > 0 && t->rows != NULL) {
        int room = t->rows[w->id[0]] + t->extra_rows;

        if (v >= room) {
            return werr(w, "%s %d.%ld does not exist: story %d has %d missions (0 to %d) and room for %d new ones after them (%d to %d)", t->name,
                        w->id[0], v, w->id[0], t->rows[w->id[0]], t->rows[w->id[0]] - 1, t->extra_rows, t->rows[w->id[0]], room - 1);
        }
        *out = (int)v;
        return 1;
    }
    if (v >= t->dims[dim]) {
        return werr(w, "%s %ld does not exist: the %s table has %d entries (0 to %d)", t->name, v, t->name, t->dims[dim], t->dims[dim] - 1);
    }
    if (dim == 1 && t->rows != NULL && v >= t->rows[w->id[0]]) {
        return werr(w, "%s %d.%ld does not exist: %d has %d entries (0 to %d)", t->name, w->id[0], v, w->id[0], t->rows[w->id[0]],
                    t->rows[w->id[0]] - 1);
    }
    *out = (int)v;
    return 1;
}

/* Element (a, b) of a table (b unused for one id). */
static uint8_t* table_elem(const TableDef* t, int a, int b)
{
    uint8_t* base = (uint8_t*)t->base;

    if (t->ndim == 1) {
        return base + (size_t)a * t->elem_size;
    }
    if (t->ndim == 2) {
        size_t i = t->first != NULL ? (size_t)t->first[a] + (size_t)b : (size_t)a * t->dims[1] + (size_t)b;

        return base + i * t->elem_size;
    }
    return base;
}

/*
 * The two members only a new mission has (docs/new-missions.md): `script = "<file>"`, its mission script (a path inside the mod's
 * folder, checked when the mod is scanned: port_mods_data.c), and `title = "..."`, the title the hub shows (a message after the retail bank,
 * port_mission_title_msg_id). A retail mission's script is replaced as a whole file (files/y01.lsc) and its title through [text].
 */
static int resolve_mission_extra(Walk* w, const char* member, const char* icon, const char* icon_member, const PortTomlValue* value)
{
    int story = w->id[0], mission = w->id[1];
    int retail = w->table->rows[story];
    char what[80];

    if (icon != NULL) {
        snprintf(what, sizeof(what), "mission.%d.%d.%s.%s.%s", story, mission, member, icon, icon_member);
    } else {
        snprintf(what, sizeof(what), "mission.%d.%d.%s", story, mission, member);
    }
    if (mission < retail) {
        return werr(w, "%s: only a new mission (%d and up in story %d) has a %s; a retail mission's script is replaced as a whole file "
                       "(files/%c%02d.lsc) and its title is message 0x%X ([text])",
                    what, retail, story, member, "ysj"[story], mission + 1, (story == 0 ? 0x658 : story == 1 ? 0x66F : 0x685) + mission);
    }
    if (strcmp(member, "title") == 0) {
        return add_text_edit(w, port_mission_title_msg_id(story, mission), value, what, NULL, 0);
    }
    if (strcmp(member, "key") == 0) {
        char why[160];
        PortDataEdit* e;

        if (value->kind != PTOML_STR) {
            return werr(w, "%s needs a string (1 to %d letters, digits, '_' and '-')", what, PORT_MISSION_KEY_MAX - 1);
        }
        if (!port_missions_key_ok(value->s, why, sizeof(why))) {
            return werr(w, "%s: %s", what, why);
        }
        e = edit_new(w->out);
        e->kind = PORT_EDIT_MISSION;
        e->mission_attr = PORT_MISSION_ATTR_KEY;
        e->ivalue = story * 256 + mission;
        e->text = dup_str(value->s);
        snprintf(e->key, sizeof(e->key), "%s", what);
        return 1;
    }
    if (strcmp(member, "icon") == 0) {
        long n;
        int attr, lo = 0, hi;
        PortDataEdit* e;

        if (icon == NULL || !parse_index(icon, &n) || n < PORT_HUB_ICON_FIRST || n > PORT_HUB_ICON_LAST) {
            return werr(w, "mission.%d.%d.icon needs an icon %d to %d and a member (icon.%d.x = 300; members x, y, image; the retail icons are "
                           "0 to %d)",
                        story, mission, PORT_HUB_ICON_FIRST, PORT_HUB_ICON_LAST, PORT_HUB_ICON_FIRST, PORT_HUB_ICON_FIRST - 1);
        }
        if (strcmp(icon_member, "x") == 0) {
            attr = PORT_MISSION_ATTR_ICON_X;
            hi = 639;
        } else if (strcmp(icon_member, "y") == 0) {
            attr = PORT_MISSION_ATTR_ICON_Y;
            hi = 479;
        } else if (strcmp(icon_member, "image") == 0) {
            attr = PORT_MISSION_ATTR_ICON_IMAGE;
            lo = 1;
            hi = PORT_HUB_ICON_IMAGE_LAST;
        } else {
            return werr(w, "%s: an icon has the members x, y and image", what);
        }
        if (value->kind != PTOML_INT || value->i < lo || value->i > hi) {
            return werr(w, "%s needs an integer from %d to %d%s", what, lo, hi,
                        attr == PORT_MISSION_ATTR_ICON_IMAGE ? " (the pictures of the hub's retail location icons)" : " (the 640 x 480 hub picture)");
        }
        e = edit_new(w->out);
        e->kind = PORT_EDIT_MISSION;
        e->mission_attr = attr;
        e->mission_icon = (int)n;
        e->mission_value = (int)value->i;
        e->ivalue = story * 256 + mission;
        snprintf(e->key, sizeof(e->key), "mission.%d.%d.icon.%ld.%s", story, mission, n, icon_member);
        return 1;
    }
    if (value->kind != PTOML_STR || value->s[0] == '\0') {
        return werr(w, "%s needs the path of the mission script inside the mod's folder (a string)", what);
    }
    {
        PortDataEdit* e = edit_new(w->out);

        e->kind = PORT_EDIT_MISSION;
        e->ivalue = story * 256 + mission;
        e->text = dup_str(value->s);
        snprintf(e->key, sizeof(e->key), "%s", what);
    }
    return 1;
}

/*
 * `[new_monster.<key>]` (mods stage 3): `donor = <id>` (required, a roster monster 0..0xB0), `id = <0xBB..0xFE>` (optional: a fixed id,
 * for scripts that name the monster), `model = "<file>"` and `picture = "<file>"` (optional: the monster's own records, paths inside
 * the mod's folder), and every member of `[monster.N]` (stats, card_number, name and the other texts), which change the copy of the
 * donor. The edits carry the monster's key; the id is known only when the mods are installed (port_monsters.c).
 */
static int resolve_new_monster(Walk* w, char** seg, int nseg, const PortTomlValue* value, PortDataEditList* out, char* err, size_t err_size,
                               int before)
{
    static const TableDef k_newmon_table = { "new_monster", &g_newmon_scratch, sizeof(MonsterDef), 0, { 0, 0 }, NULL, "new monster" };
    char why[160];
    int i, attr = -1;

    if (nseg < 2 || !port_monsters_key_ok(seg[1], why, sizeof(why))) {
        snprintf(err, err_size, "[new_monster.<key>]: %s", nseg < 2 ? "the key of the monster is missing (for example [new_monster.my_dragon])" : why);
        return 0;
    }
    if (nseg < 3) {
        snprintf(err, err_size, "new_monster.%s: a member name is missing (donor, id, model, picture, or a monster member)", seg[1]);
        return 0;
    }
    if (strcmp(seg[2], "donor") == 0) {
        attr = PORT_NEWMON_ATTR_DONOR;
    } else if (strcmp(seg[2], "id") == 0) {
        attr = PORT_NEWMON_ATTR_ID;
    } else if (strcmp(seg[2], "model") == 0) {
        attr = PORT_NEWMON_ATTR_MODEL;
    } else if (strcmp(seg[2], "picture") == 0) {
        attr = PORT_NEWMON_ATTR_PICTURE;
    }
    if (attr >= 0) {
        PortDataEdit* e;

        if (nseg > 3) {
            snprintf(err, err_size, "new_monster.%s.%s has no members", seg[1], seg[2]);
            return 0;
        }
        if (attr == PORT_NEWMON_ATTR_DONOR || attr == PORT_NEWMON_ATTR_ID) {
            int64_t lo = attr == PORT_NEWMON_ATTR_DONOR ? 0 : PORT_NEWMON_FIRST;
            int64_t hi = attr == PORT_NEWMON_ATTR_DONOR ? PORT_NEWMON_DONOR_MAX : PORT_NEWMON_LAST;

            if (value->kind != PTOML_INT || value->i < lo || value->i > hi) {
                snprintf(err, err_size, "new_monster.%s.%s needs an integer from %lld to %lld%s", seg[1], seg[2], (long long)lo, (long long)hi,
                         attr == PORT_NEWMON_ATTR_DONOR ? " (a roster monster whose definition, art and texts the new monster starts from)"
                                                         : " (the ids of new monsters)");
                return 0;
            }
            if (attr == PORT_NEWMON_ATTR_ID && !port_monsters_id_usable((int)value->i)) {
                snprintf(err, err_size, "new_monster.%s.id = %lld is a reserved id (255, 439, 530 and 531 are never given: the game reads 255 as "
                                        "\"none\" in bytes, and the text formulas of the other three collide)",
                         seg[1], (long long)value->i);
                return 0;
            }
        } else if (value->kind != PTOML_STR || value->s[0] == '\0') {
            snprintf(err, err_size, "new_monster.%s.%s needs a file name (a path inside the mod's folder)", seg[1], seg[2]);
            return 0;
        }
        e = edit_new(out);
        e->kind = PORT_EDIT_NEWMON;
        e->mon_attr = attr;
        e->ivalue = value->kind == PTOML_INT ? value->i : 0;
        if (value->kind == PTOML_STR) {
            e->text = dup_str(value->s);
        }
        snprintf(e->mon_key, sizeof(e->mon_key), "%s", seg[1]);
        snprintf(e->key, sizeof(e->key), "new_monster.%s.%s", seg[1], seg[2]);
        return 1;
    }
    w->table = &k_newmon_table;
    w->mon_key = seg[1];
    snprintf(w->canon, sizeof(w->canon), "new_monster.%s", seg[1]);
    if (!walk(w, &k_monster_sd, (uint8_t*)&g_newmon_scratch, seg + 2, nseg - 2, value)) {
        out->n = before;
        return 0;
    }
    for (i = before; i < out->n; i++) {
        snprintf(out->v[i].mon_key, sizeof(out->v[i].mon_key), "%s", seg[1]);
    }
    return 1;
}

/*
 * `[new_arena.<id>]` (port_arenas.h, docs/new-arenas.md): id 19 (the retail game's empty arena) to PORT_ARENA_NEW_LAST; `donor =
 * <arena>` (optional: the retail arena, 0..18, whose ArenaDef it starts as a copy of), `scenery.<piece> = "<file>"` or a reference
 * "battle:<arena>:<piece>" / "local:<stage>:<piece>" (the HSD archive of placement 0..19), and every member of `[arena.N]` (place.*,
 * env.*, the camera). The members are written into the arena's own memory when the set is installed, after the donor copy.
 */
static int resolve_new_arena(Walk* w, char** seg, int nseg, const PortTomlValue* value, PortDataEditList* out, char* err, size_t err_size,
                             int before)
{
    static const TableDef k_newarena_table = { "new_arena", NULL, sizeof(ArenaDef), 0, { 0, 0 }, NULL, "new arena" };
    long id = -1, piece = -1;
    int i, attr = -1;

    if (nseg < 2 || !parse_index(seg[1], &id) || id < PORT_ARENA_NEW_FIRST || id > PORT_ARENA_NEW_LAST) {
        snprintf(err, err_size, "[new_arena.<id>]: the id is %d to %d (19 is the retail game's empty arena, 20 to %d are free)",
                 PORT_ARENA_NEW_FIRST, PORT_ARENA_NEW_LAST, PORT_ARENA_NEW_LAST);
        return 0;
    }
    if (nseg < 3) {
        snprintf(err, err_size, "new_arena.%ld: a member name is missing (donor, like, scenery.<piece>, place.*, env.*, cam_pos_a.*, cursor_mask ...)", id);
        return 0;
    }
    if (strcmp(seg[2], "donor") == 0) {
        if (nseg != 3 || value->kind != PTOML_INT || value->i < 0 || value->i > PORT_ARENA_DONOR_LAST) {
            snprintf(err, err_size, "new_arena.%ld.donor needs a retail arena, 0 to %d (its scenery placements, lights, fog and camera are copied)",
                     id, PORT_ARENA_DONOR_LAST);
            return 0;
        }
        attr = PORT_NEWARENA_ATTR_DONOR;
    } else if (strcmp(seg[2], "like") == 0) {
        if (nseg != 3 || value->kind != PTOML_INT || value->i < 0 || value->i >= PORT_ARENA_DISC_COUNT) {
            snprintf(err, err_size,
                     "new_arena.%ld.like needs a retail arena, 0 to 19: the arena behaves like it wherever the game tests an arena number (the "
                     "terrain bonus, the God-summon camera, the sea-shore sounds; on the map the sparks, the water and the status window); 19 = "
                     "none of them",
                     id);
            return 0;
        }
        attr = PORT_NEWARENA_ATTR_LIKE;
    } else if (strcmp(seg[2], "scenery") == 0) {
        if (nseg != 4 || !parse_index(seg[3], &piece) || piece >= PORT_ARENA_PIECES) {
            snprintf(err, err_size, "new_arena.%ld.scenery needs the placement it fills, 0 to %d (scenery.0 = \"ground.dat\")", id, PORT_ARENA_PIECES - 1);
            return 0;
        }
        if (value->kind != PTOML_STR || value->s[0] == '\0') {
            snprintf(err, err_size, "new_arena.%ld.scenery.%ld needs a file of the mod (an HSD archive) or a reference \"battle:<arena>:<piece>\"", id,
                     piece);
            return 0;
        }
        attr = PORT_NEWARENA_ATTR_SCENERY;
    }
    if (attr >= 0) {
        PortDataEdit* e = edit_new(out);

        e->kind = PORT_EDIT_NEWARENA;
        e->arena_id = (int)id;
        e->arena_attr = attr;
        e->arena_piece = (int)piece;
        e->ivalue = value->kind == PTOML_INT ? value->i : 0;
        if (value->kind == PTOML_STR) {
            e->text = dup_str(value->s);
        }
        if (attr == PORT_NEWARENA_ATTR_SCENERY) {
            snprintf(e->key, sizeof(e->key), "new_arena.%ld.scenery.%ld", id, piece);
        } else {
            snprintf(e->key, sizeof(e->key), "new_arena.%ld.%s", id, seg[2]);
        }
        return 1;
    }
    w->table = &k_newarena_table;
    snprintf(w->canon, sizeof(w->canon), "new_arena.%ld", id);
    if (!walk(w, &k_arena_sd, (uint8_t*)port_arena_def((int)id), seg + 2, nseg - 2, value)) {
        out->n = before;
        return 0;
    }
    for (i = before; i < out->n; i++) {
        out->v[i].arena_id = (int)id;
    }
    return 1;
}

/*
 * `[new_stage.<id>]` (port_stages.h, docs/new-maps.md): id 23..28; `donor = <stage>` (optional: the retail stage, 0..26, whose StageDef
 * and base row it starts as a copy of), `scenery.<piece> = "<file>"` or a reference "local:<stage>:<piece>" / "battle:<arena>:<piece>"
 * (the HSD archive of placement 0..19), every member of `[stage.N]` (place.*, env.*), and `base.<0..7>.<member>` (MapStageNode: x, y, z,
 * radius, type, heading). The members are written into the stage's own memory when the set is installed, after the donor copy.
 */
static const PortDataField k_stage_node_fields[] = {
    F_SCALAR(K_F32, MapStageNode, "x", x, NR),
    F_SCALAR(K_F32, MapStageNode, "y", y, NR),
    F_SCALAR(K_F32, MapStageNode, "z", z, NR),
    F_SCALAR(K_U8, MapStageNode, "radius", radius, NR),
    F_SCALAR(K_U8, MapStageNode, "type", type, NR),
    F_SCALAR(K_S16, MapStageNode, "heading", heading, NR),
};
static const StructDef k_stage_node_sd = SD(k_stage_node_fields);

/* `terrain.cells = [[row, column, id], [row0, column0, row1, column1, id], ...]` (cells 0..89, inclusive rectangles) and `terrain.heights`
 * the same with grid points 0..90 and a height in world units: a new stage's terrain patch (docs/vanilla-ground.md). */
static int resolve_terrain_patch(char** seg, int nseg, long id, const PortTomlValue* value, PortDataEditList* out, char* err, size_t err_size)
{
    int heights, i, k, last;
    PortTerrainPatch* items;
    PortDataEdit* e;

    if (nseg != 4 || (strcmp(seg[3], "cells") != 0 && strcmp(seg[3], "heights") != 0)) {
        snprintf(err, err_size, "new_stage.%ld.terrain has two members: cells and heights (terrain.cells = [[row, column, id], ...])", id);
        return 0;
    }
    heights = strcmp(seg[3], "heights") == 0;
    last = heights ? 90 : 89;
    if (value->kind != PTOML_ARRAY || value->n_items < 1 || value->n_items > PORT_TERRAIN_PATCH_MAX) {
        snprintf(err, err_size, "new_stage.%ld.terrain.%s needs a list of 1 to %d entries, each [row, column, %s] or [row0, column0, row1, column1, %s]",
                 id, seg[3], PORT_TERRAIN_PATCH_MAX, heights ? "height" : "id", heights ? "height" : "id");
        return 0;
    }
    items = (PortTerrainPatch*)calloc((size_t)value->n_items, sizeof(PortTerrainPatch));
    if (items == NULL) {
        snprintf(err, err_size, "out of memory");
        return 0;
    }
    for (i = 0; i < value->n_items; i++) {
        const PortTomlValue* it = &value->items[i];
        int n = it->kind == PTOML_ARRAY ? it->n_items : 0;
        long v[4];
        double val;
        char why[300];

        if (n != 3 && n != 5) {
            snprintf(err, err_size, "new_stage.%ld.terrain.%s entry %d: [row, column, %s] or [row0, column0, row1, column1, %s]", id, seg[3], i + 1,
                     heights ? "height" : "id", heights ? "height" : "id");
            free(items);
            return 0;
        }
        for (k = 0; k < n - 1; k++) {
            if (it->items[k].kind != PTOML_INT || it->items[k].i < 0 || it->items[k].i > last) {
                snprintf(err, err_size, "new_stage.%ld.terrain.%s entry %d: rows and columns are whole numbers 0 to %d (%s)", id, seg[3], i + 1, last,
                         heights ? "the 91 x 91 grid points" : "the 90 x 90 cells");
                free(items);
                return 0;
            }
        }
        v[0] = (long)it->items[0].i;
        v[1] = (long)it->items[1].i;
        v[2] = n == 5 ? (long)it->items[2].i : v[0];
        v[3] = n == 5 ? (long)it->items[3].i : v[1];
        if (v[2] < v[0] || v[3] < v[1]) {
            snprintf(err, err_size, "new_stage.%ld.terrain.%s entry %d: the second corner (row %ld, column %ld) comes before the first", id, seg[3], i + 1,
                     v[2], v[3]);
            free(items);
            return 0;
        }
        if (heights) {
            const PortTomlValue* h = &it->items[n - 1];

            val = h->kind == PTOML_INT ? (double)h->i : h->kind == PTOML_FLOAT ? h->f : NAN;
            if (!isfinite(val) || fabs(val) > 10000.0) {
                snprintf(err, err_size, "new_stage.%ld.terrain.heights entry %d: a height is a number from -10000 to 10000 (world units)", id, i + 1);
                free(items);
                return 0;
            }
        } else {
            const PortTomlValue* c = &it->items[n - 1];

            if (c->kind != PTOML_INT || c->i < 0 || c->i > 255) {
                snprintf(err, err_size, "new_stage.%ld.terrain.cells entry %d: a cell id is a whole number 0 to 255", id, i + 1);
                free(items);
                return 0;
            }
            if (!port_arena_terrain_id_ok((int)c->i, why, sizeof(why))) {
                snprintf(err, err_size, "new_stage.%ld.terrain.cells entry %d: id %d: %s", id, i + 1, (int)c->i, why);
                free(items);
                return 0;
            }
            val = (double)c->i;
        }
        items[i].r0 = (uint8_t)v[0];
        items[i].c0 = (uint8_t)v[1];
        items[i].r1 = (uint8_t)v[2];
        items[i].c1 = (uint8_t)v[3];
        items[i].value = (float)val;
    }
    e = edit_new(out);
    e->kind = PORT_EDIT_NEWSTAGE;
    e->stage_id = (int)id;
    e->stage_attr = heights ? PORT_NEWSTAGE_ATTR_HEIGHTS : PORT_NEWSTAGE_ATTR_CELLS;
    e->stage_piece = -1;
    e->ivalue = value->n_items;
    e->blob = (uint8_t*)items;
    e->blob_size = (size_t)value->n_items * sizeof(PortTerrainPatch);
    snprintf(e->key, sizeof(e->key), "new_stage.%ld.terrain.%s", id, seg[3]);
    return 1;
}

static int resolve_new_stage(Walk* w, char** seg, int nseg, const PortTomlValue* value, PortDataEditList* out, char* err, size_t err_size,
                             int before)
{
    static const TableDef k_newstage_table = { "new_stage", NULL, sizeof(StageDef), 0, { 0, 0 }, NULL, "new stage" };
    long id = -1, piece = -1;
    int i, attr = -1;

    if (nseg < 2 || !parse_index(seg[1], &id) || id < PORT_STAGE_NEW_FIRST || id > PORT_STAGE_NEW_LAST) {
        snprintf(err, err_size, "[new_stage.<id>]: the id is %d to %d (27 and 28 are free; 23 to 26 are the retail game's unused stages)",
                 PORT_STAGE_NEW_FIRST, PORT_STAGE_NEW_LAST);
        return 0;
    }
    if (nseg < 3) {
        snprintf(err, err_size, "new_stage.%ld: a member name is missing (donor, vanilla, scenery.<piece>, terrain.cells, terrain.heights, base.<n>.<member>, place.*, env.*)", id);
        return 0;
    }
    if (strcmp(seg[2], "donor") == 0) {
        if (nseg != 3 || value->kind != PTOML_INT || value->i < 0 || value->i > PORT_STAGE_DONOR_LAST) {
            snprintf(err, err_size, "new_stage.%ld.donor needs a retail stage, 0 to %d (its scenery placements, lights, fog and bases are copied)", id,
                     PORT_STAGE_DONOR_LAST);
            return 0;
        }
        attr = PORT_NEWSTAGE_ATTR_DONOR;
    } else if (strcmp(seg[2], "scenery") == 0) {
        if (nseg != 4 || !parse_index(seg[3], &piece) || piece >= PORT_STAGE_PIECES) {
            snprintf(err, err_size, "new_stage.%ld.scenery needs the placement it fills, 0 to %d (scenery.0 = \"ground.dat\")", id, PORT_STAGE_PIECES - 1);
            return 0;
        }
        if (value->kind != PTOML_STR || value->s[0] == '\0') {
            snprintf(err, err_size, "new_stage.%ld.scenery.%ld needs a file of the mod (an HSD archive) or a reference \"local:<stage>:<piece>\"", id, piece);
            return 0;
        }
        attr = PORT_NEWSTAGE_ATTR_SCENERY;
    } else if (strcmp(seg[2], "vanilla") == 0) {
        if (nseg != 3 || value->kind != PTOML_INT || value->i < 0 || value->i > PORT_STAGE_VANILLA_LAST) {
            snprintf(err, err_size,
                     "new_stage.%ld.vanilla needs a retail stage with a map, 0 to %d (its terrain, world file, minimap, scenery, bases and base texts "
                     "are taken by reference)",
                     id, PORT_STAGE_VANILLA_LAST);
            return 0;
        }
        attr = PORT_NEWSTAGE_ATTR_VANILLA;
    } else if (strcmp(seg[2], "terrain") == 0) {
        return resolve_terrain_patch(seg, nseg, id, value, out, err, err_size);
    }
    if (attr >= 0) {
        PortDataEdit* e = edit_new(out);

        e->kind = PORT_EDIT_NEWSTAGE;
        e->stage_id = (int)id;
        e->stage_attr = attr;
        e->stage_piece = (int)piece;
        e->ivalue = value->kind == PTOML_INT ? value->i : 0;
        if (value->kind == PTOML_STR) {
            e->text = dup_str(value->s);
        }
        if (attr == PORT_NEWSTAGE_ATTR_DONOR) {
            snprintf(e->key, sizeof(e->key), "new_stage.%ld.donor", id);
        } else if (attr == PORT_NEWSTAGE_ATTR_VANILLA) {
            snprintf(e->key, sizeof(e->key), "new_stage.%ld.vanilla", id);
        } else {
            snprintf(e->key, sizeof(e->key), "new_stage.%ld.scenery.%ld", id, piece);
        }
        return 1;
    }
    w->table = &k_newstage_table;
    snprintf(w->canon, sizeof(w->canon), "new_stage.%ld", id);
    if (strcmp(seg[2], "base") == 0) {
        long n;

        if (nseg < 5 || !parse_index(seg[3], &n) || n >= 8) {
            snprintf(err, err_size, "new_stage.%ld.base needs a base 0 to 7 and a member (base.0.x = 480; members x, y, z, radius, type, heading)", id);
            return 0;
        }
        canon_append(w, ".base.%ld", n);
        if (nseg == 5 && (strcmp(seg[4], "name") == 0 || strcmp(seg[4], "desc") == 0)) {
            /* the base's name or description on the map: a message of the stage's own (port_stage_base_msg, port_stages.h) */
            char what[64];
            int desc = strcmp(seg[4], "desc") == 0;

            snprintf(what, sizeof(what), "new_stage.%ld.base.%ld.%s", id, n, seg[4]);
            if (!add_text_edit(w, port_stage_base_msg_id((int)id, (int)n, desc), value, what, NULL, 0)) {
                out->n = before;
                return 0;
            }
        } else if (!walk(w, &k_stage_node_sd, (uint8_t*)port_stage_nodes((int)id) + (size_t)n * sizeof(MapStageNode), seg + 4, nseg - 4, value)) {
            out->n = before;
            return 0;
        }
    } else if (!walk(w, &k_stage_sd, (uint8_t*)port_stage_def((int)id), seg + 2, nseg - 2, value)) {
        out->n = before;
        return 0;
    }
    for (i = before; i < out->n; i++) {
        out->v[i].stage_id = (int)id;
    }
    return 1;
}

/*
 * Effect skins (mods stage 3b, port_fx_skin.h): `[effect_skin.<name>]` with `texture.<n> = "<picture.png>"` (n = an image of the battle
 * effect texture set, 0..65), `tint = [r, g, b]` or `[r, g, b, a]` (0..255, 255 = unchanged), `hue = <degrees>` (-180..180),
 * `tint_screen`, `basic`, `special` (true/false). Checked here for form; the pictures are read and checked when the mod is scanned
 * (port_mods_data.c).
 */
static int skin_name_ok(const char* name, char* why, size_t why_size)
{
    size_t i, n = strlen(name);

    if (n == 0 || n >= PORT_FX_SKIN_NAME_MAX) {
        snprintf(why, why_size, "a skin name has 1 to %d characters", PORT_FX_SKIN_NAME_MAX - 1);
        return 0;
    }
    for (i = 0; i < n; i++) {
        char c = name[i];

        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) {
            snprintf(why, why_size, "a skin name is made of letters, digits, '_' and '-' (\"%s\" has '%c')", name, c);
            return 0;
        }
    }
    return 1;
}

static int resolve_effect_skin(char** seg, int nseg, const PortTomlValue* v, PortDataEditList* out, char* err, size_t err_size)
{
    char why[160];
    PortDataEdit* e;
    int attr = -1, index = 0;
    int64_t iv = 0;
    double fv = 0.0;

    if (nseg < 2 || !skin_name_ok(seg[1], why, sizeof(why))) {
        snprintf(err, err_size, "[effect_skin.<name>]: %s", nseg < 2 ? "the name of the skin is missing (for example [effect_skin.blue_flame])" : why);
        return 0;
    }
    if (nseg < 3) {
        snprintf(err, err_size, "effect_skin.%s: a member name is missing (texture.<n>, tint, hue, tint_screen, basic, special)", seg[1]);
        return 0;
    }
    if (strcmp(seg[2], "texture") == 0) {
        long n;

        if (nseg != 4 || !parse_index(seg[3], &n) || n < 0 || n >= PORT_FX_SKIN_TEX_COUNT) {
            snprintf(err, err_size, "effect_skin.%s.texture needs the number of the image it replaces, 0 to %d (texture.45 = \"beam.png\")", seg[1],
                     PORT_FX_SKIN_TEX_COUNT - 1);
            return 0;
        }
        if (v->kind != PTOML_STR || v->s[0] == '\0') {
            snprintf(err, err_size, "effect_skin.%s.texture.%ld needs a file name (a PNG inside the mod's folder)", seg[1], n);
            return 0;
        }
        attr = PORT_SKIN_ATTR_TEXTURE;
        index = (int)n;
    } else if (nseg != 3) {
        snprintf(err, err_size, "effect_skin.%s.%s has no members", seg[1], seg[2]);
        return 0;
    } else if (strcmp(seg[2], "tint") == 0) {
        int i;

        if (v->kind != PTOML_ARRAY || (v->n_items != 3 && v->n_items != 4)) {
            snprintf(err, err_size, "effect_skin.%s.tint needs [r, g, b] or [r, g, b, a] (0 to 255 each; 255 leaves a channel as it is)", seg[1]);
            return 0;
        }
        iv = 0;
        for (i = 0; i < 4; i++) {
            int64_t c = 255;

            if (i < v->n_items) {
                if (v->items[i].kind != PTOML_INT || v->items[i].i < 0 || v->items[i].i > 255) {
                    snprintf(err, err_size, "effect_skin.%s.tint: value %d must be an integer from 0 to 255", seg[1], i + 1);
                    return 0;
                }
                c = v->items[i].i;
            }
            iv = (iv << 8) | c;
        }
        attr = PORT_SKIN_ATTR_TINT;
    } else if (strcmp(seg[2], "hue") == 0) {
        fv = v->kind == PTOML_INT ? (double)v->i : v->kind == PTOML_FLOAT ? v->f : 1e9;
        if (!(fv >= -180.0 && fv <= 180.0)) {
            snprintf(err, err_size, "effect_skin.%s.hue needs a number of degrees from -180 to 180", seg[1]);
            return 0;
        }
        attr = PORT_SKIN_ATTR_HUE;
    } else if (strcmp(seg[2], "tint_screen") == 0 || strcmp(seg[2], "tint_models") == 0 || strcmp(seg[2], "basic") == 0 ||
               strcmp(seg[2], "special") == 0) {
        if (v->kind != PTOML_BOOL) {
            snprintf(err, err_size, "effect_skin.%s.%s needs true or false", seg[1], seg[2]);
            return 0;
        }
        attr = strcmp(seg[2], "tint_screen") == 0   ? PORT_SKIN_ATTR_TINT_SCREEN
               : strcmp(seg[2], "tint_models") == 0 ? PORT_SKIN_ATTR_TINT_MODELS
               : strcmp(seg[2], "basic") == 0       ? PORT_SKIN_ATTR_BASIC
                                                    : PORT_SKIN_ATTR_SPECIAL;
        iv = v->i;
    } else {
        snprintf(err, err_size, "effect_skin.%s has no member \"%s\" (members: texture.<n>, tint, hue, tint_screen, tint_models, basic, special)", seg[1], seg[2]);
        return 0;
    }
    e = edit_new(out);
    e->kind = PORT_EDIT_SKIN;
    e->skin_attr = attr;
    e->skin_index = index;
    e->ivalue = iv;
    e->fvalue = fv;
    if (attr == PORT_SKIN_ATTR_TEXTURE) {
        e->text = dup_str(v->s);
    }
    snprintf(e->skin, sizeof(e->skin), "%s", seg[1]);
    if (attr == PORT_SKIN_ATTR_TEXTURE) {
        snprintf(e->key, sizeof(e->key), "effect_skin.%s.texture.%d", seg[1], index);
    } else {
        snprintf(e->key, sizeof(e->key), "effect_skin.%s.%s", seg[1], seg[2]);
    }
    return 1;
}

/* `effect_skin = "<name>"` in [monster.N] or [new_monster.<key>]: the monster's attack effects use that skin ("" = none). */
static int resolve_skin_ref(const char* owner, int id, const char* mon_key, const PortTomlValue* v, PortDataEditList* out, char* err, size_t err_size)
{
    char why[160];
    PortDataEdit* e;

    if (v->kind != PTOML_STR) {
        snprintf(err, err_size, "%s.effect_skin needs the name of an [effect_skin.<name>] section, or \"\" for none", owner);
        return 0;
    }
    if (v->s[0] != '\0' && !skin_name_ok(v->s, why, sizeof(why))) {
        snprintf(err, err_size, "%s.effect_skin: \"%s\" is not a skin name: %s", owner, v->s, why);
        return 0;
    }
    e = edit_new(out);
    e->kind = PORT_EDIT_SKINREF;
    e->ivalue = id;
    e->text = dup_str(v->s);
    if (mon_key != NULL) {
        snprintf(e->mon_key, sizeof(e->mon_key), "%s", mon_key);
    }
    snprintf(e->key, sizeof(e->key), "%s.effect_skin", owner);
    return 1;
}

int port_data_resolve(const char* section, const char* key, const PortTomlValue* value, PortDataEditList* out, char* err, size_t err_size)
{
    char buf[400];
    char* seg[20];
    int nseg, i, used;
    const TableDef* t = NULL;
    Walk w;
    int before = out->n;

    if (err != NULL && err_size > 0) {
        err[0] = '\0';
    }
    snprintf(buf, sizeof(buf), "%s%s%s", section, section[0] != '\0' && key[0] != '\0' ? "." : "", key);
    nseg = split_path(buf, seg, 20);
    if (nseg == 0 || seg[0][0] == '\0') {
        snprintf(err, err_size, "an entry outside any [table]");
        return 0;
    }
    memset(&w, 0, sizeof(w));
    w.out = out;
    w.err = err;
    w.err_size = err_size;
    if (section[0] == '\0') {
        snprintf(err, err_size, "\"%s\" is outside any [table] section", key);
        return 0;
    }
    if (strcmp(seg[0], "new_monster") == 0) {
        if (nseg == 3 && strcmp(seg[2], "effect_skin") == 0 && port_monsters_key_ok(seg[1], NULL, 0)) {
            char owner[80];

            snprintf(owner, sizeof(owner), "new_monster.%s", seg[1]);
            return resolve_skin_ref(owner, -1, seg[1], value, out, err, err_size);
        }
        return resolve_new_monster(&w, seg, nseg, value, out, err, err_size, before);
    }
    if (strcmp(seg[0], "effect_skin") == 0) {
        return resolve_effect_skin(seg, nseg, value, out, err, err_size);
    }
    if (strcmp(seg[0], "new_stage") == 0) {
        return resolve_new_stage(&w, seg, nseg, value, out, err, err_size, before);
    }
    if (strcmp(seg[0], "props") == 0) {
        return port_props_resolve(seg, nseg, value, out, err, err_size); /* port_props.c */
    }
    if (strcmp(seg[0], "new_arena") == 0) {
        return resolve_new_arena(&w, seg, nseg, value, out, err, err_size, before);
    }
    if (strcmp(seg[0], "enemy_route") == 0) {
        return port_routes_resolve(seg, nseg, value, out, err, err_size);
    }
    if (strcmp(seg[0], "text") == 0) {
        long id;
        char what[48];
        int wide = strcmp(section, "text.wide") == 0;

        if ((strcmp(section, "text") != 0 && !wide) || key[0] == '\0' || strchr(key, '.') != NULL || !parse_index(key, &id)) {
            snprintf(err, err_size, "[text] and [text.wide] hold message ids as keys (183 = \"...\"), got \"%s.%s\"", section, key);
            return 0;
        }
        if ((id < 4 || id >= port_text_message_count()) && (id < PORT_MSG_MOD_FIRST || id > PORT_MSG_MOD_LAST)) {
            snprintf(err, err_size, "text message %ld does not exist (4 to %d; 0 to 3 are the game's own control messages; %d to %d are free "
                                    "for a mod's own lines, such as a new mission's)",
                     id, port_text_message_count() - 1, PORT_MSG_MOD_FIRST, PORT_MSG_MOD_LAST);
            return 0;
        }
        snprintf(what, sizeof(what), "text %ld", id);
        return add_text_edit(&w, (int)id, value, what, NULL, wide);
    }
    for (i = 0; i < N_TABLES; i++) {
        if (strcmp(k_tables[i].name, seg[0]) == 0) {
            t = &k_tables[i];
            break;
        }
    }
    if (t == NULL) {
        char names[200];
        size_t len = 0;

        names[0] = '\0';
        for (i = 0; i < N_TABLES && len + 24 < sizeof(names); i++) {
            len += (size_t)snprintf(names + len, sizeof(names) - len, "%s%s", i ? ", " : "", k_tables[i].name);
        }
        snprintf(err, err_size, "unknown table \"%s\" (tables: %s, text)", seg[0], names);
        return 0;
    }
    w.table = t;
    used = 1;
    for (i = 0; i < t->ndim; i++) {
        if (used >= nseg) {
            snprintf(err, err_size, "[%s] needs %d id(s) in the section name, for example [%s.%d]", t->name, t->ndim, t->name, i);
            return 0;
        }
        if (!parse_id_segment(&w, t, seg[used], i, &w.id[i])) {
            return 0;
        }
        used++;
    }
    if (strcmp(t->name, "mission") == 0 && nseg == used + 1 &&
        (strcmp(seg[used], "script") == 0 || strcmp(seg[used], "title") == 0 || strcmp(seg[used], "key") == 0)) {
        return resolve_mission_extra(&w, seg[used], NULL, NULL, value);
    }
    if (strcmp(t->name, "mission") == 0 && used < nseg && strcmp(seg[used], "icon") == 0) {
        if (nseg != used + 3) {
            snprintf(err, err_size, "mission.%d.%d.icon needs an icon and a member (icon.%d.x = 300; members x, y, image)", w.id[0], w.id[1],
                     PORT_HUB_ICON_FIRST);
            return 0;
        }
        return resolve_mission_extra(&w, seg[used], seg[used + 1], seg[used + 2], value);
    }
    if (strcmp(t->name, "monster") == 0 && nseg == used + 1 && strcmp(seg[used], "effect_skin") == 0) {
        char owner[40];

        snprintf(owner, sizeof(owner), "monster.%d", w.id[0]);
        return resolve_skin_ref(owner, w.id[0], NULL, value, out, err, err_size);
    }
    snprintf(w.canon, sizeof(w.canon), "%s", t->name);
    for (i = 0; i < t->ndim; i++) {
        canon_append(&w, ".%d", w.id[i]);
    }
    {
        uint8_t* base = table_elem(t, w.id[0], w.id[1]);

        if (!walk(&w, t->sd, base, seg + used, nseg - used, value)) {
            out->n = before; /* nothing partial */
            return 0;
        }
    }
    return 1;
}

int port_data_get_int(const char* path, int64_t* value)
{
    char whole[400];
    char err[160];
    PortDataEditList l = { 0 };
    PortTomlValue zero;
    char* dot;
    int ok = 0;

    snprintf(whole, sizeof(whole), "%s", path);
    dot = strrchr(whole, '.');
    if (dot == NULL) {
        return 0;
    }
    *dot = '\0';
    /* resolved with the value 0, which every member accepts; nothing is written */
    memset(&zero, 0, sizeof(zero));
    zero.kind = PTOML_INT;
    if (port_data_resolve(whole, dot + 1, &zero, &l, err, sizeof(err)) && l.n == 1 && l.v[0].kind == PORT_EDIT_FIELD) {
        double fv = 0;

        *value = 0;
        read_leaf(l.v[0].field, l.v[0].target, value, &fv);
        ok = 1;
    }
    port_data_edits_free(&l);
    return ok;
}

/* ---- dump ----------------------------------------------------------------------------------------------------------- */

static void dump_leaf_values(FILE* f, const PortDataField* fd, const uint8_t* p, const void* st, int count, uint32_t stride)
{
    int i;

    for (i = 0; i < count; i++) {
        int64_t iv = 0;
        double fv = 0;

        read_leaf(fd, fd->kind == FK_BITS ? st : p + (size_t)i * stride, &iv, &fv);
        if (i) {
            fputs(", ", f);
        }
        if (fd->kind == FK_F32) {
            char tmp[40];

            snprintf(tmp, sizeof(tmp), "%.9g", fv);
            fputs(tmp, f);
            if (strchr(tmp, '.') == NULL && strchr(tmp, 'e') == NULL && strchr(tmp, 'n') == NULL) {
                fputs(".0", f);
            }
        } else if (fd->kind == FK_S8 || fd->kind == FK_S16 || fd->kind == FK_S32) {
            fprintf(f, "%lld", (long long)iv);
        } else {
            fprintf(f, "%lld", (long long)iv);
        }
    }
}

static void dump_struct(FILE* f, const StructDef* sd, const uint8_t* base, const char* prefix, int id0)
{
    int i;

    for (i = 0; i < sd->n; i++) {
        const PortDataField* fd = &sd->fields[i];
        const uint8_t* p;

        if (fd->kind == FK_TEXT) {
            continue;
        }
        if (fd->ext_base != NULL) {
            p = (const uint8_t*)fd->ext_base + (size_t)id0 * fd->ext_stride + fd->offset;
        } else {
            p = base + fd->offset;
        }
        if (fd->kind == FK_STRUCT && fd->ndims == 0) {
            char sub[120];

            snprintf(sub, sizeof(sub), "%s%s.", prefix, fd->name);
            dump_struct(f, fd->sub, p, sub, id0);
        } else if (fd->kind == FK_STRUCT) {
            int a;

            for (a = 0; a < fd->dims[0]; a++) {
                char sub[120];

                snprintf(sub, sizeof(sub), "%s%s.%d.", prefix, fd->name, a);
                dump_struct(f, fd->sub, p + (size_t)a * fd->strides[0], sub, id0);
            }
        } else if (fd->ndims == 0) {
            fprintf(f, "%s%s = ", prefix, fd->name);
            dump_leaf_values(f, fd, p, base, 1, 0);
            fputc('\n', f);
        } else {
            /* the last dimension is written as an array, the outer ones as indexes */
            int n_outer = fd->ndims - 1;
            int c0 = n_outer >= 1 ? fd->dims[0] : 1;
            int c1 = n_outer >= 2 ? fd->dims[1] : 1;
            int a, b;
            int last = fd->ndims - 1;

            for (a = 0; a < c0; a++) {
                for (b = 0; b < c1; b++) {
                    const uint8_t* q = p;

                    fprintf(f, "%s%s", prefix, fd->name);
                    if (n_outer >= 1) {
                        q += (size_t)a * fd->strides[0];
                        fprintf(f, ".%d", a + fd->first);
                    }
                    if (n_outer >= 2) {
                        q += (size_t)b * fd->strides[1];
                        fprintf(f, ".%d", b + fd->first);
                    }
                    fputs(" = [", f);
                    dump_leaf_values(f, fd, q, base, fd->dims[last], fd->strides[last]);
                    fputs("]\n", f);
                }
            }
        }
    }
}

void port_data_dump_mission(FILE* f, int story, int mission)
{
    if (story >= 0 && story < 3 && mission >= 0 && mission < MISSION_ROOM(story)) {
        dump_struct(f, &k_mission_sd, (const uint8_t*)&port_missions[k_mission_first[story] + mission], "", story);
    }
}

void port_data_dump_new_stage(FILE* f, int id)
{
    const uint8_t* sd = (const uint8_t*)port_stage_def(id);
    const uint8_t* nodes = (const uint8_t*)port_stage_nodes(id);
    int n;

    if (sd == NULL || nodes == NULL) {
        return;
    }
    for (n = 0; n < 8; n++) {
        char prefix[24];

        snprintf(prefix, sizeof(prefix), "base.%d.", n);
        dump_struct(f, &k_stage_node_sd, nodes + (size_t)n * sizeof(MapStageNode), prefix, id);
    }
    dump_struct(f, &k_stage_sd, sd, "", id);
}

void port_data_dump_new_arena(FILE* f, int id)
{
    const uint8_t* ad = (const uint8_t*)port_arena_def(id);

    if (ad != NULL) {
        dump_struct(f, &k_arena_sd, ad, "", id);
    }
}

int port_data_dump(FILE* f, const char* only)
{
    int sections = 0;
    int ti;

    for (ti = 0; ti < N_TABLES; ti++) {
        const TableDef* t = &k_tables[ti];
        int a, b;

        if (only != NULL && strcmp(only, t->name) != 0) {
            continue;
        }
        if (t->ndim == 0) {
            fprintf(f, "[%s]\n", t->name);
            dump_struct(f, t->sd, (const uint8_t*)t->base, "", 0);
            fputc('\n', f);
            sections++;
            continue;
        }
        for (a = 0; a < t->dims[0]; a++) {
            for (b = 0; b < (t->ndim == 2 ? (t->rows != NULL ? t->rows[a] : t->dims[1]) : 1); b++) {
                const uint8_t* base = table_elem(t, a, b);

                if (t->ndim == 1) {
                    fprintf(f, "[%s.%d]\n", t->name, a);
                } else {
                    fprintf(f, "[%s.%d.%d]\n", t->name, a, b);
                }
                dump_struct(f, t->sd, base, "", a);
                fputc('\n', f);
                sections++;
            }
        }
    }
    return sections;
}
