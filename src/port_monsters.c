/*
 * New monsters: the table of defined ids, the game's hooks (card.h MON_*, save.c), and the bookkeeping of the data mods'
 * `[new_monster.<key>]` entries. See port_monsters.h and port/docs/mods.md "Mods, stage 3".
 */
#include "port_monsters.h"
#include "port_missions.h"

#include <stdio.h>
#include <string.h>

#include <dolphin/types.h>
#include <game/card.h>
#include <game/save.h>

#include "port_text.h"

/* The writable tables (port_data_tables.c): MONSTER_CAP definitions and MONSTER_CAP + 1 card numbers on PC. */
extern MonsterDef monster_defs[MONSTER_CAP];
extern u16 monster_card_numbers[MONSTER_CAP + 1];

/* save.c, card_data.c (card_data.h declares the tables const; this unit writes them, as port_data_tables.c does) */
int save_checksum(SaveCtx* ctx);
const MonsterDef* monster_def_get(int id);
int roster_init_from_def(int level, const MonsterDef* def, MonsterRoster* roster);

/* Retail ids: 0..0xB0 roster monsters, 0xB1..0xBA model-only entries; the rest is set when a mod defines a monster. */
u8 port_mon_flags[0x100] = {
    [0 ... ROSTER_COUNT - 1] = MON_FLAG_ROSTER | MON_FLAG_DEF,
    [ROSTER_COUNT ... MONSTER_COUNT - 1] = MON_FLAG_DEF,
};

typedef struct NewMon {
    int defined;
    char key[PORT_NEWMON_KEY_MAX];
    char mod[96];
    uint64_t hash;
    int donor;
    int model_own;
    int picture_own;
} NewMon;

static NewMon g_mon[PORT_NEWMON_MAX];
static int g_count;
static int g_next_free; /* no id below PORT_NEWMON_FIRST + g_next_free is free (the lowest-free search starts here) */

/* Key hash -> slot (id - PORT_NEWMON_FIRST), open addressing, -1 = empty: port_monsters_find and the save's key remap look a monster up
 * in one step instead of a walk over every id (port/docs/monster-limit.md section 10). */
#define KEY_TABLE_SIZE 0x8000 /* a power of two, more than twice PORT_NEWMON_MAX */
_Static_assert(KEY_TABLE_SIZE >= 2 * PORT_NEWMON_MAX, "the key table needs room");
static int g_key_table[KEY_TABLE_SIZE];
static int g_key_table_ready;

static int is_new_id(int id)
{
    return id >= PORT_NEWMON_FIRST && id <= PORT_NEWMON_LAST;
}

static void key_table_clear(void)
{
    int i;

    for (i = 0; i < KEY_TABLE_SIZE; i++) {
        g_key_table[i] = -1;
    }
    g_key_table_ready = 1;
}

/* The slot of the defined monster whose key hash is `h` (and whose key is `key`, when not NULL), -1 when none. */
static int key_table_find(uint64_t h, const char* key)
{
    uint32_t i = (uint32_t)(h ^ (h >> 32)) & (KEY_TABLE_SIZE - 1);

    if (!g_key_table_ready) {
        return -1;
    }
    while (g_key_table[i] >= 0) {
        const NewMon* m = &g_mon[g_key_table[i]];

        if (m->hash == h && (key == NULL || strcmp(m->key, key) == 0)) {
            return g_key_table[i];
        }
        i = (i + 1) & (KEY_TABLE_SIZE - 1);
    }
    return -1;
}

static void key_table_add(int slot)
{
    uint32_t i = (uint32_t)(g_mon[slot].hash ^ (g_mon[slot].hash >> 32)) & (KEY_TABLE_SIZE - 1);

    if (!g_key_table_ready) {
        key_table_clear();
    }
    while (g_key_table[i] >= 0) {
        i = (i + 1) & (KEY_TABLE_SIZE - 1);
    }
    g_key_table[i] = slot;
}

/* Ids the game cannot use for a new monster (port/docs/monster-limit.md 3.2): 0xFF is the byte-wide "none" of scripts, rankings, unit tables
 * and the asset wildcard; for 0x1B7, 0x212 and 0x213 a trait name's message formula gives the value of a description's (MON_MSG cannot tell
 * them apart). */
int port_monsters_id_usable(int id)
{
    return is_new_id(id) && id != 0xFF && id != 0x1B7 && id != 0x212 && id != 0x213;
}

int port_monsters_id_count(void)
{
    int id, n = 0;

    for (id = PORT_NEWMON_FIRST; id <= PORT_NEWMON_LAST; id++) {
        n += port_monsters_id_usable(id);
    }
    return n;
}

static NewMon* mon(int id)
{
    return is_new_id(id) && g_mon[id - PORT_NEWMON_FIRST].defined ? &g_mon[id - PORT_NEWMON_FIRST] : NULL;
}

/* ---- the game's hooks (card.h) ------------------------------------------------------------------------------------- */

int port_mon_retail_msg(int id, int which)
{
    if (id < 0 || id >= MONSTER_COUNT) {
        return -1;
    }
    switch (which) {
    case PORT_MON_TEXT_NAME: return id + 0xB7;
    case PORT_MON_TEXT_TRAIT0:
    case PORT_MON_TEXT_TRAIT0 + 1:
    case PORT_MON_TEXT_TRAIT0 + 2: return id * 3 + (which - PORT_MON_TEXT_TRAIT0) + 0x321;
    case PORT_MON_TEXT_SPECIAL1: return id + 0x1AB;
    case PORT_MON_TEXT_SPECIAL2: return id + 0x266;
    case PORT_MON_TEXT_SPECIAL1_DESC: return id + 0x690;
    case PORT_MON_TEXT_SPECIAL2_DESC: return id + 0x747;
    default: return -1;
    }
}

int port_monsters_text_msg(int id, int which)
{
    if (mon(id) == NULL || which < 0 || which >= PORT_NEWMON_TEXTS) {
        return -1;
    }
    return PORT_MSG_NEWMON_FIRST + (id - PORT_NEWMON_FIRST) * PORT_NEWMON_TEXTS + which; /* port_text.h */
}

/*
 * The game computes a monster's message ids by formulas (name id + 0xB7, trait names id * 3 + i + 0x321, ...). For a new id
 * those land on other monsters' and the marshals' texts, so the call sites pass the formula's value through here (MON_MSG):
 * the difference to the id tells which text it is. For ids 0xBB..0xFE the six formulas give six ranges that do not overlap.
 */
int port_mon_msg(int id, int msg)
{
    int d, which = -1;

    if (mon(id) == NULL) {
        return msg;
    }
    d = msg - id;
    switch (d) {
    case 0xB7: which = PORT_MON_TEXT_NAME; break;
    case 0x1AB: which = PORT_MON_TEXT_SPECIAL1; break;
    case 0x266: which = PORT_MON_TEXT_SPECIAL2; break;
    case 0x690: which = PORT_MON_TEXT_SPECIAL1_DESC; break;
    case 0x747: which = PORT_MON_TEXT_SPECIAL2_DESC; break;
    default: {
        int t = msg - 0x321 - id * 3;

        if (t >= 0 && t < 3) {
            which = PORT_MON_TEXT_TRAIT0 + t;
        }
        break;
    }
    }
    return which >= 0 ? port_monsters_text_msg(id, which) : msg;
}

int port_mon_art(int id)
{
    const NewMon* m = mon(id);

    return m != NULL ? m->donor : id;
}

/*
 * The basic-attack effect module of each monster (mods stage 3b, `basic_effect`; port/docs/mods.md). Retail ids start as themselves (the
 * console's rule: monster n's basic attack is B_MODULE.MRG slot n); PORT_FX_B_DONOR (every new id) means "the module of the art donor",
 * so a new monster follows its donor, including a module a mod gave the donor. port_data_tables.c writes the table (`basic_effect` of
 * `[monster.N]` and `[new_monster.<key>]`).
 */
u8 port_mon_fx_b_table[0x100];

int port_mon_fx_b(int id)
{
    int art;

    if ((unsigned)id >= 0x100u) {
        return id;
    }
    if (port_mon_fx_b_table[id] != PORT_FX_B_DONOR) {
        return port_mon_fx_b_table[id];
    }
    art = port_mon_art(id);
    if (art != id && (unsigned)art < 0x100u && port_mon_fx_b_table[art] != PORT_FX_B_DONOR) {
        return port_mon_fx_b_table[art];
    }
    return art;
}

/* A new monster's own picture is a file of its own, which the port's asset_load and asset_get_image read (asset_host.c), never a record:
 * here only the retail records (`sub` is not needed any more and stays for the call site). */
int port_mon_picture(int sub, int index)
{
    const NewMon* m;

    (void)sub;
    if (index >= 0 && index < MONSTER_COUNT) {
        return index;
    }
    if (index == MONSTER_NONE) {
        return MONSTER_COUNT; /* 0xBB: the blank picture, as the console's MONSTER_NONE */
    }
    m = mon(index);
    if (m == NULL || m->picture_own) {
        return -1;
    }
    return m->donor;
}

/* The disc-style path of new monster `id`'s own model (picture = 0) or picture file, served by the mod loader (port_mods.c) as a file of
 * its own (port/docs/monster-limit.md 5.1, 5.2): "Model/NEWMON/<id / 100>/<id>.dat", "Texture/NEWMON/<id / 100>/<id>.tpl" (folders of at
 * most 100 files, so Aurora's overlay, which looks a name up among its folder's entries one by one, stays fast). 0 when it does not fit. */
int port_monsters_file_path(int id, int picture, char* out, size_t size)
{
    int n = snprintf(out, size, picture ? "Texture/NEWMON/%02d/%d.tpl" : "Model/NEWMON/%02d/%d.dat", id / 100, id);

    return n > 0 && (size_t)n < size;
}

int port_mon_model_file(int index, char* name, int size)
{
    const NewMon* m = mon(index);

    return m != NULL && m->model_own && size > 0 && port_monsters_file_path(index, 0, name, (size_t)size);
}

/* ---- definitions ---------------------------------------------------------------------------------------------------- */

int port_monsters_key_ok(const char* key, char* why, size_t why_size)
{
    size_t i, n = strlen(key);

    if (n == 0 || n >= PORT_NEWMON_KEY_MAX) {
        snprintf(why, why_size, "a monster key has 1 to %d characters", PORT_NEWMON_KEY_MAX - 1);
        return 0;
    }
    for (i = 0; i < n; i++) {
        char c = key[i];

        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) {
            snprintf(why, why_size, "a monster key is made of letters, digits, '_' and '-' (\"%s\" has '%c')", key, c);
            return 0;
        }
    }
    return 1;
}

uint64_t port_monsters_key_hash(const char* key)
{
    uint64_t h = 1469598103934665603ull;

    while (*key != '\0') {
        h = (h ^ (unsigned char)*key++) * 1099511628211ull;
    }
    return h != 0 ? h : 1;
}

void port_monsters_reset(void)
{
    int id;

    memset(g_mon, 0, sizeof(g_mon));
    g_count = 0;
    g_next_free = 0;
    key_table_clear();
    for (id = 0; id < 0x100; id++) {
        port_mon_fx_b_table[id] = id < MONSTER_COUNT ? (u8)id : PORT_FX_B_DONOR;
    }
    for (id = PORT_NEWMON_FIRST; id <= PORT_NEWMON_LAST; id++) {
        port_mon_flags[id] = 0;
        memset(&monster_defs[id], 0, sizeof(MonsterDef));
        monster_card_numbers[id] = 9999;
    }
    port_mon_flags[MONSTER_NONE] = 0;
}

int port_monsters_find(const char* key)
{
    int slot = key_table_find(port_monsters_key_hash(key), key);

    return slot >= 0 ? PORT_NEWMON_FIRST + slot : -1;
}

int port_monsters_define(const char* key, int donor, int want_id, const char* mod, char* why, size_t why_size)
{
    NewMon* m;
    int id = -1, w;

    if (!port_monsters_key_ok(key, why, why_size)) {
        return -1;
    }
    if (port_monsters_find(key) >= 0) {
        snprintf(why, why_size, "new_monster.%s is defined twice", key);
        return -1;
    }
    if (donor < 0 || donor > PORT_NEWMON_DONOR_MAX) {
        snprintf(why, why_size, "new_monster.%s: donor %d is not a roster monster (0 to %d)", key, donor, PORT_NEWMON_DONOR_MAX);
        return -1;
    }
    if (want_id >= 0) {
        if (!is_new_id(want_id)) {
            snprintf(why, why_size, "new_monster.%s: id %d is outside the ids of new monsters (%d to %d)", key, want_id, PORT_NEWMON_FIRST,
                     PORT_NEWMON_LAST);
            return -1;
        }
        if (!port_monsters_id_usable(want_id)) {
            snprintf(why, why_size, "new_monster.%s: id %d is a reserved id", key, want_id);
            return -1;
        }
        if (g_mon[want_id - PORT_NEWMON_FIRST].defined) {
            snprintf(why, why_size, "new_monster.%s: id %d is taken by new_monster.%s", key, want_id, g_mon[want_id - PORT_NEWMON_FIRST].key);
            return -1;
        }
        id = want_id;
    } else {
        for (w = PORT_NEWMON_FIRST + g_next_free; w <= PORT_NEWMON_LAST; w++) {
            if (!g_mon[w - PORT_NEWMON_FIRST].defined && port_monsters_id_usable(w)) {
                id = w;
                break;
            }
        }
        g_next_free = (id >= 0 ? id : PORT_NEWMON_LAST + 1) - PORT_NEWMON_FIRST;
        if (id < 0) {
            snprintf(why, why_size, "new_monster.%s: all %d ids of new monsters are taken", key, port_monsters_id_count());
            return -1;
        }
    }
    m = &g_mon[id - PORT_NEWMON_FIRST];
    memset(m, 0, sizeof(*m));
    m->defined = 1;
    snprintf(m->key, sizeof(m->key), "%s", key);
    snprintf(m->mod, sizeof(m->mod), "%s", mod != NULL ? mod : "");
    m->hash = port_monsters_key_hash(key);
    m->donor = donor;
    g_count++;
    key_table_add(id - PORT_NEWMON_FIRST);
    /* the donor's definition, card number (so its model and picture) and texts; the mod's entries change them afterwards */
    monster_defs[id] = monster_defs[donor];
    monster_card_numbers[id] = monster_card_numbers[donor];
    for (w = 0; w < PORT_NEWMON_TEXTS; w++) {
        port_text_alias(port_monsters_text_msg(id, w), port_mon_retail_msg(donor, w));
    }
    port_mon_flags[id] = MON_FLAG_ROSTER | MON_FLAG_DEF;
    return id;
}

const char* port_monsters_key(int id)
{
    const NewMon* m = mon(id);

    return m != NULL ? m->key : NULL;
}

int port_monsters_donor(int id)
{
    const NewMon* m = mon(id);

    return m != NULL ? m->donor : -1;
}

const char* port_monsters_mod(int id)
{
    const NewMon* m = mon(id);

    return m != NULL ? m->mod : NULL;
}

int port_monsters_count(void)
{
    return g_count;
}

void port_monsters_set_card(int id, int card)
{
    if (mon(id) != NULL) {
        monster_card_numbers[id] = (u16)card;
    }
}

int port_monsters_picture_own(int id)
{
    const NewMon* m = mon(id);

    return m != NULL && m->picture_own;
}

void port_monsters_set_picture_own(int id, int own)
{
    NewMon* m = mon(id);

    if (m != NULL) {
        m->picture_own = own != 0;
    }
}

int port_monsters_model_own(int id)
{
    const NewMon* m = mon(id);

    return m != NULL && m->model_own;
}

void port_monsters_set_model_own(int id, int own)
{
    NewMon* m = mon(id);

    if (m != NULL) {
        m->model_own = own != 0;
    }
}

/*
 * Card numbers of the new monsters with a model of their own (port/docs/monster-limit.md 5.2). The game finds a model by card number
 * (model_load(slot, card), then monster_from_card_number), so such a monster needs a number no other monster has. Numbers are 0..9998
 * (9999 is "none"); the retail monsters hold 188 of them (at most 892), so 9,811 are free. In id order: the number the mod gives
 * (`card_number`, from `explicit_card`) when it is free, else the lowest free number from 1000 upward, then from 0. A monster that borrows
 * its donor's model keeps the donor's number (or the one its mod gives), shared on purpose. Saves store no card number, so the numbers may
 * differ from run to run.
 */
void port_monsters_assign_cards(int (*explicit_card)(void* user, const char* key), void* user)
{
    static unsigned char used[9999];
    int id, next = 1000, wrapped = 0;

    memset(used, 0, sizeof(used));
    for (id = 0; id <= MONSTER_CAP; id++) { /* the blank card follows the definitions */
        const NewMon* m = mon(id);

        if (m != NULL && m->model_own) {
            continue;
        }
        if (monster_card_numbers[id] < 9999) {
            used[monster_card_numbers[id]] = 1;
        }
    }
    for (id = PORT_NEWMON_FIRST; id <= PORT_NEWMON_LAST; id++) {
        const NewMon* m = mon(id);
        int want;

        if (m == NULL || !m->model_own) {
            continue;
        }
        want = explicit_card != NULL ? explicit_card(user, m->key) : -1;
        if (want >= 0 && want < 9999 && !used[want]) {
            monster_card_numbers[id] = (u16)want;
            used[want] = 1;
            continue;
        }
        if (want >= 0) {
            printf("[mods] new_monster.%s: card number %d is %s; the monster gets a free one (it has a model of its own, so its number must be "
                   "its own)\n",
                   m->key, want, want >= 9999 ? "\"none\"" : "taken by another monster");
        }
        while (used[next]) {
            if (++next >= 9999) {
                if (wrapped) {
                    break;
                }
                next = 0;
                wrapped = 1;
            }
        }
        if (next >= 9999 || used[next]) {
            printf("[mods] new_monster.%s: no free card number is left; it shows its donor's model\n", m->key);
            port_monsters_set_model_own(id, 0);
            monster_card_numbers[id] = monster_card_numbers[port_monsters_donor(id)];
            continue;
        }
        monster_card_numbers[id] = (u16)next;
        used[next] = 1;
    }
}

void port_monsters_log(void)
{
    int i;

    for (i = 0; i < PORT_NEWMON_MAX; i++) {
        const NewMon* m = &g_mon[i];

        if (m->defined) {
            int id = PORT_NEWMON_FIRST + i;

            printf("[mods] new monster %d (0x%02X) \"%s\" from \"%s\": donor %d, card number %u, hp %u atk %u def %u%s%s\n", id, id, m->key, m->mod,
                   m->donor, (unsigned)monster_card_numbers[id], (unsigned)monster_defs[id].base_hp, (unsigned)monster_defs[id].base_atk,
                   (unsigned)monster_defs[id].base_def, m->model_own ? ", own model" : "", m->picture_own ? ", own picture" : "");
        }
    }
}

/* ---- the live game data -------------------------------------------------------------------------------------------- */

extern GameData g_game;

int port_monsters_sanitize_game(void)
{
    GameData* g = &g_game;
    int f, k, n = 0;

    for (f = 0; f < MARSHAL_SLOTS; f++) {
        for (k = 0; k < ARMY_MONSTERS; k++) {
            if (is_new_id(g->player.formation[f].monster[k]) && mon(g->player.formation[f].monster[k]) == NULL) {
                g->player.formation[f].monster[k] = MONSTER_NONE;
                n++;
            }
            if (is_new_id(g->opponent.formation[f].monster[k]) && mon(g->opponent.formation[f].monster[k]) == NULL) {
                g->opponent.formation[f].monster[k] = MONSTER_NONE;
                n++;
            }
        }
    }
    for (f = 0; f < RANK_ENTRIES; f++) {
        for (k = 0; k < ARMY_MONSTERS; k++) {
            if (is_new_id(g->ranking[f].monster[k].id) && mon(g->ranking[f].monster[k].id) == NULL) {
                g->ranking[f].monster[k].id = 0xFF;
                n++;
            }
        }
    }
    if (n > 0) {
        printf("[mods] %d formation or ranking entr%s named a new monster that no installed mod defines; emptied\n", n, n == 1 ? "y" : "ies");
    }
    return n;
}

/* ---- saves (src/game/save.c, PC save version 2) --------------------------------------------------------------------- */

/*
 * The save menu's context (save_get_ctx, src/game/hud.c). On the console it sits in the arena with 0x7640 bytes after it for the file image
 * (at most three blocks); the PC image grows with the roster (port/docs/monster-limit.md 6.3), so the context and the room for the whole
 * file image (comment, icon, header, data, rounded up to the 8 KB sector) live in this host block. The game places the image after the
 * context itself ((ctx + 1) rounded up to 32 bytes), as on the console.
 */
#define SAVE_IMAGE_ROOM ((SAVEFILE_DATA_OFFSET + ((GAMEDATA_SAVE_FILE_SIZE + 0x1FF) & ~0x1FF) + 0x1FFF) & ~0x1FFF)
static u8 g_save_block[sizeof(SaveCtx) + 64 + SAVE_IMAGE_ROOM + 0x2000];

void* port_save_ctx(void)
{
    return (void*)(((uintptr_t)g_save_block + 31) & ~(uintptr_t)31);
}

/*
 * The saved payload is the head of GameData up to player.slot (game_get_save_payload), in the PC build's own layout: the roster has a
 * record for every id up to ROSTER_CAP and player.mon_key holds the key hash of the new monster at each id. Version 1 files
 * (PC builds before stage 3) have the console's roster of ROSTER_COUNT records, no key table, and 0xBB as the empty formation
 * slot; their checksum covers V1_SIZE bytes.
 */
#define V1_SIZE 0x1160u
#define V1_ROSTER 0xB1

static u8* rec_at(u8* data, int id)
{
    return data + GAME_OFFSETOF(GameData, player.roster) + (size_t)id * sizeof(MonsterRoster);
}

static void write_monster_keys(u8* data, u32 size)
{
    u8* keys = data + GAME_OFFSETOF(GameData, player.mon_key);
    u32 end = GAMEDATA_SAVE_SIZE;
    int i;

    for (i = 0; i < PORT_NEWMON_MAX; i++) {
        uint64_t h = g_mon[i].defined ? g_mon[i].hash : 0;
        int b;

        for (b = 0; b < 8; b++) {
            keys[i * 8 + b] = (u8)(h >> (8 * b));
        }
    }
    /* the bytes past the pointer-free payload are the start of player.slot[0] (host pointers): write zeros instead */
    if (size > end) {
        memset(data + end, 0, size - end);
    }
}

void port_save_image_out(u8* data, u32 size)
{
    write_monster_keys(data, size);
    /* the keys of the story's new missions, in the unused rest of the header block (port_missions.h): save_write's image has the header
     * block (0x200 bytes) right before the data (src/game/save.c: header = area, data = area + 0x200) */
    port_missions_record_write(data - (SAVEFILE_DATA_OFFSET - SAVEFILE_HEADER_OFFSET), data);
}

static uint64_t saved_hash(const u8* data, int slot)
{
    const u8* p = data + GAME_OFFSETOF(GameData, player.mon_key) + (size_t)slot * 8;
    uint64_t h = 0;
    int b;

    for (b = 0; b < 8; b++) {
        h |= (uint64_t)p[b] << (8 * b);
    }
    return h;
}

/* The new monsters of the save onto the ids they have now: a monster whose mod is gone leaves the roster, the formations and the
 * ranking; a monster defined now but not in the save gets a fresh roster record, as a new game would give it. */
static void remap_new_monsters(u8* data, int from_v1)
{
    static MonsterRoster recs[PORT_NEWMON_MAX];
    int map[0x100];
    int i, f, k;
    int moved = 0, dropped = 0, fresh = 0;

    for (i = 0; i < 0x100; i++) {
        map[i] = i;
    }
    for (i = 0; i < PORT_NEWMON_MAX; i++) {
        int old = PORT_NEWMON_FIRST + i;
        uint64_t h = from_v1 ? 0 : saved_hash(data, i);
        int now = -1, j;

        memcpy(&recs[i], rec_at(data, old), sizeof(MonsterRoster));
        if (h == 0) {
            map[old] = MONSTER_NONE;
            continue;
        }
        for (j = 0; j < PORT_NEWMON_MAX; j++) {
            if (g_mon[j].defined && g_mon[j].hash == h) {
                now = PORT_NEWMON_FIRST + j;
                break;
            }
        }
        map[old] = now >= 0 ? now : MONSTER_NONE;
        if (now < 0) {
            dropped++;
        } else if (now != old) {
            moved++;
        }
    }
    for (i = 0; i < PORT_NEWMON_MAX; i++) {
        int id = PORT_NEWMON_FIRST + i;
        int from = -1, j;

        for (j = 0; j < PORT_NEWMON_MAX; j++) {
            if (map[PORT_NEWMON_FIRST + j] == id) {
                from = j;
                break;
            }
        }
        if (from >= 0) {
            memcpy(rec_at(data, id), &recs[from], sizeof(MonsterRoster));
        } else if (g_mon[i].defined) {
            roster_init_from_def(1, monster_def_get(id), (MonsterRoster*)rec_at(data, id));
            fresh++;
        } else {
            memset(rec_at(data, id), 0, sizeof(MonsterRoster));
        }
    }
    for (f = 0; f < MARSHAL_SLOTS; f++) {
        u8* mons = data + GAME_OFFSETOF(GameData, player.formation[f].monster);

        for (k = 0; k < ARMY_MONSTERS; k++) {
            int id = mons[k];

            if (from_v1) {
                mons[k] = (u8)(id < ROSTER_COUNT ? id : MONSTER_NONE); /* 0xBB was the console's empty slot */
            } else if (is_new_id(id)) {
                mons[k] = (u8)map[id];
            } else if (id != MONSTER_NONE && id >= ROSTER_COUNT) {
                mons[k] = MONSTER_NONE;
            }
        }
    }
    for (i = 0; i < RANK_ENTRIES; i++) {
        for (k = 0; k < ARMY_MONSTERS; k++) {
            u8* id = data + GAME_OFFSETOF(GameData, ranking[i].monster[k].id);

            if (is_new_id(*id)) {
                *id = (u8)(map[*id] == MONSTER_NONE ? 0xFF : map[*id]);
            }
        }
    }
    write_monster_keys(data, GAMEDATA_SAVE_SIZE);
    if (moved || dropped || fresh) {
        printf("[save] new monsters: %d moved to their current ids, %d removed (their mod is not installed), %d given a new record\n", moved,
               dropped, fresh);
    }
}

/* Converts a version 1 image (the console's roster of 0xB1 records) to the version 2 layout, in place. */
static void convert_v1(u8* data, u32 room)
{
    size_t roster = GAME_OFFSETOF(GameData, player.roster);
    size_t old_tail = roster + (size_t)V1_ROSTER * sizeof(MonsterRoster);
    size_t new_tail = GAME_OFFSETOF(GameData, player.marshals);
    size_t tail_len = GAME_OFFSETOF(GameData, player.formation) + sizeof(((PlayerData*)0)->formation) - GAME_OFFSETOF(GameData, player.marshals);

    memmove(data + new_tail, data + old_tail, tail_len);
    memset(data + old_tail, 0, new_tail - old_tail);
    if (room > new_tail + tail_len) {
        memset(data + new_tail + tail_len, 0, room - (new_tail + tail_len));
    }
}

int port_save_image_in(SaveCtx* ctx, u8* header, u8* data)
{
    SaveFileHeader* h = (SaveFileHeader*)header;

    if (h->version == 1) {
        u32 keep = ctx->data_size;
        int ok;

        ctx->data_size = V1_SIZE;
        ok = save_checksum(ctx);
        ctx->data_size = keep;
        if (!ok) {
            return 0;
        }
        convert_v1(data, ctx->data_size);
        remap_new_monsters(data, 1);
        port_missions_clamp_save(data); /* new missions: port_missions.h */
        h->version = SAVEFILE_VERSION;
        printf("[save] a version 1 save (an earlier PC build) was converted to version %d\n", SAVEFILE_VERSION);
        return 1;
    }
    if (!save_checksum(ctx)) {
        return 0;
    }
    if (h->version == SAVEFILE_VERSION) {
        remap_new_monsters(data, 0);
        port_missions_clamp_save_record(data, header); /* a save in a new mission that is gone or changed: port_missions.h */
    }
    return 1;
}
