/*
 * New monsters: the table of defined ids, the game's hooks (card.h MON_*, save.c), and the bookkeeping of the data mods'
 * `[new_monster.<key>]` entries. See port_monsters.h and port/docs/mods.md "Mods, stage 3".
 */
#include "port_monsters.h"
#include "port_missions.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <dolphin/types.h>
#include <game/card.h>
#include <game/save.h>

#include "port_debug.h"
#include "port_text.h"

/* The writable tables (port_data_tables.c): MONSTER_CAP definitions and MONSTER_CAP + 1 card numbers on PC. */
extern MonsterDef monster_defs[MONSTER_CAP];
extern u16 monster_card_numbers[MONSTER_CAP + 1];

/* save.c, card_data.c (card_data.h declares the tables const; this unit writes them, as port_data_tables.c does) */
int save_checksum(SaveCtx* ctx);
const MonsterDef* monster_def_get(int id);
int roster_init_from_def(int level, const MonsterDef* def, MonsterRoster* roster);

/* Retail ids: 0..0xB0 roster monsters, 0xB1..0xBA model-only entries; the rest is set when a mod defines a monster. */
_Static_assert(PORT_NEWMON_LAST == MONSTER_CAP - 1, "new ids run to the cap");
u8 port_mon_flags[0x10000] = {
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
u8 port_mon_fx_b_table[PORT_NEWMON_LAST + 1];

int port_mon_fx_b(int id)
{
    int art;

    if ((unsigned)id > (unsigned)PORT_NEWMON_LAST) {
        return id;
    }
    if (port_mon_fx_b_table[id] != PORT_FX_B_DONOR) {
        return port_mon_fx_b_table[id];
    }
    art = port_mon_art(id);
    if (art != id && (unsigned)art <= (unsigned)PORT_NEWMON_LAST && port_mon_fx_b_table[art] != PORT_FX_B_DONOR) {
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
    if (index == MONSTER_NONE || index == MONSTER_CAP) {
        return MONSTER_COUNT; /* 0xBB: the blank picture, as the console's MONSTER_NONE (the blank card sits after the definitions) */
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

/*
 * Monster operands of script opcodes 36 and 41 (MON_SCRIPT_ID, card.h; port/docs/monster-limit.md 4). A command is 16 bytes and keeps
 * leftover bytes the interpreters never read; the escape value 0xBA (a model-only retail id no script on the disc uses, measured) says
 * that the id is the big-endian halfword in such bytes: opcode 36's operand at 3 -> bytes 4..5; opcode 41's operands at 7, 12, 17 ->
 * bytes 22..23, 24..25, 26..27 of the command pair. Read byte by byte: the file converter leaves those bytes as they are on the disc.
 */
int port_script_mon(const void* cmd, int off, int byte)
{
    const u8* c = (const u8*)cmd;
    int at;

    if (byte != 0xBA || c == NULL) {
        return byte;
    }
    switch (off) {
    case 3: at = 4; break;
    case 7: at = 22; break;
    case 0xC: at = 24; break;
    case 0x11: at = 26; break;
    default: return byte;
    }
    return (c[at] << 8) | c[at + 1];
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
    for (id = 0; id <= PORT_NEWMON_LAST; id++) {
        port_mon_fx_b_table[id] = id < MONSTER_COUNT ? (u8)id : PORT_FX_B_DONOR;
    }
    for (id = PORT_NEWMON_FIRST; id <= PORT_NEWMON_LAST; id++) {
        port_mon_flags[id] = 0;
        memset(&monster_defs[id], 0, sizeof(MonsterDef));
        monster_card_numbers[id] = 9999;
    }
    memset(port_mon_flags + MONSTER_CAP, 0, sizeof(port_mon_flags) - MONSTER_CAP);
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

/* One line per new monster up to LOG_EACH of them, then one summary line (count and id range); every line with PORT_TRACE_MODS (the
 * Developer tab's mods trace, port_debug.h). */
#define LOG_EACH 50

void port_monsters_log(void)
{
    int i, n = 0, own = 0, lo = -1, hi = -1;
    int all = port_debug(PORT_DBG_TRACE_MODS);

    for (i = 0; i < PORT_NEWMON_MAX; i++) {
        const NewMon* m = &g_mon[i];

        if (m->defined) {
            int id = PORT_NEWMON_FIRST + i;

            lo = lo < 0 ? id : lo;
            hi = id;
            own += m->model_own || m->picture_own;
            if (n++ >= LOG_EACH && !all) {
                continue;
            }
            printf("[mods] new monster %d (0x%02X) \"%s\" from \"%s\": donor %d, card number %u, hp %u atk %u def %u%s%s\n", id, id, m->key, m->mod,
                   m->donor, (unsigned)monster_card_numbers[id], (unsigned)monster_defs[id].base_hp, (unsigned)monster_defs[id].base_atk,
                   (unsigned)monster_defs[id].base_def, m->model_own ? ", own model" : "", m->picture_own ? ", own picture" : "");
        }
    }
    if (n > LOG_EACH && !all) {
        printf("[mods] ... and %d more new monsters (%d in all, ids %d..%d, %d with an own model or picture; PORT_TRACE_MODS=1 lists every one)\n",
               n - LOG_EACH, n, lo, hi, own);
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
            if (g->ranking[f].monster[k].id != 0xFF && is_new_id(g->ranking[f].monster[k].id) && mon(g->ranking[f].monster[k].id) == NULL) {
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
 * The saved payload is the head of GameData up to player.slot (game_get_save_payload), in the PC build's own layout. Three layouts exist
 * (port/docs/monster-limit.md 6):
 *   version 1  PC builds before mods stage 3: the console's roster of 0xB1 records, 8-bit ids, 0xBB the empty formation slot, no keys;
 *   version 2  stage 3 with 8-bit ids: a roster of 0xFF records, 8-bit ids (0xFF empty), the key hashes of ids 0xBB..0xFE;
 *   version 3  16-bit ids: a roster of MONSTER_CAP records, RankEntry of 0x18 and Formation of 8 bytes with 16-bit ids (0xFFFF the empty
 *              formation slot; rankings keep 0xFF), the key hashes of ids 0xBB..MONSTER_CAP - 1; the header block names the cap.
 * A file whose layout is not this build's is converted before the card mounts (port_save_file_convert, called by port_card_check.cpp;
 * the game reads a file at its own size, so a smaller file cannot be read as it is), or at a load when it got through as it was.
 */
#define V1_ROSTER 0xB1
#define LAYOUT_REC_OFFSET 0x1F0 /* in the header block: "FKML", u16 cap, u16 version, u32 data size (after the missions' record) */
_Static_assert(PORT_NEWMON_MAX == ROSTER_CAP - MONSTER_COUNT, "a key for every id from MONSTER_COUNT");
_Static_assert(PORT_MISSION_REC_OFFSET + PORT_MISSION_REC_SIZE <= LAYOUT_REC_OFFSET, "the layout record follows the missions' record");

typedef struct SaveLayout {
    int version;
    int cap;          /* roster records */
    int keys;         /* key hashes (ids from MONSTER_COUNT) */
    int wide;         /* 16-bit ids in rankings and formations */
    size_t rank_size; /* one RankEntry */
    size_t misc;      /* skill_cards, gold, flags, unk258..unk25F: 0x210 bytes copied as one run */
    size_t roster, marshals, formation, form_size, keys_at, end;
    u32 data_size; /* what the checksum covers: end rounded up to 32 bytes (game_get_save_payload) */
} SaveLayout;

static size_t align_up(size_t v, size_t a)
{
    return (v + a - 1) & ~(a - 1);
}

/* The layout of `version` (for version 3, of a build whose cap is `cap`), as the PC compiler lays GameData out on 64-bit hosts:
 * PlayerData and player.slot start 8-byte aligned (ArmySlot holds pointers). port_save_layout_check compares it with this build. */
static void save_layout(int version, int cap, SaveLayout* l)
{
    memset(l, 0, sizeof(*l));
    l->version = version;
    l->cap = version == 1 ? V1_ROSTER : version == 2 ? 0xFF : cap;
    l->keys = version == 1 ? 0 : l->cap - MONSTER_COUNT;
    l->wide = version >= 3;
    l->rank_size = l->wide ? 0x18 : 0x10;
    l->misc = (size_t)RANK_ENTRIES * l->rank_size;
    l->roster = align_up(l->misc + 0x210, 8);
    l->marshals = l->roster + (size_t)l->cap * sizeof(MonsterRoster);
    l->formation = l->marshals + sizeof(((PlayerData*)0)->marshals);
    l->form_size = l->wide ? 8 : 4;
    l->keys_at = l->formation + (size_t)MARSHAL_SLOTS * l->form_size;
    l->end = align_up(l->keys_at + (size_t)l->keys * 8, 8);
    l->data_size = (u32)align_up(l->end, 32);
}

void port_save_layout_info(int version, int cap, PortSaveLayoutInfo* out)
{
    SaveLayout l;

    save_layout(version, cap, &l);
    out->rank_size = l.rank_size;
    out->misc = l.misc;
    out->roster = l.roster;
    out->marshals = l.marshals;
    out->formation = l.formation;
    out->form_size = l.form_size;
    out->keys_at = l.keys_at;
    out->end = l.end;
    out->data_size = l.data_size;
    out->cap = l.cap;
    out->keys = l.keys;
}

int port_save_layout_check(void)
{
    SaveLayout l;
    int ok;

    save_layout(3, MONSTER_CAP, &l);
    ok = sizeof(RankEntry) == l.rank_size && GAME_OFFSETOF(RankEntry, monster[1].id) == 6 && GAME_OFFSETOF(RankEntry, marshal_level) == 12 &&
           GAME_OFFSETOF(RankEntry, score) == 16 && GAME_OFFSETOF(RankEntry, unkC) == 20 && sizeof(Formation) == l.form_size &&
           GAME_OFFSETOF(Formation, monster[0]) == 2 && GAME_OFFSETOF(GameData, skill_cards) == l.misc && GAME_OFFSETOF(GameData, player.roster) == l.roster &&
           GAME_OFFSETOF(GameData, player.marshals) == l.marshals && GAME_OFFSETOF(GameData, player.formation) == l.formation &&
           GAME_OFFSETOF(GameData, player.mon_key) == l.keys_at && GAME_OFFSETOF(GameData, player.slot) == l.end &&
           GAMEDATA_SAVE_FILE_SIZE == l.data_size;
    if (!ok) {
        printf("[save] layout mismatch: RankEntry %zu/%zu, Formation %zu/%zu, skill %zu/%zu, roster %zu/%zu, marshals %zu/%zu, formation %zu/%zu, "
               "keys %zu/%zu, slot %zu/%zu, data %u/%u\n",
               sizeof(RankEntry), l.rank_size, sizeof(Formation), l.form_size, (size_t)GAME_OFFSETOF(GameData, skill_cards), l.misc,
               (size_t)GAME_OFFSETOF(GameData, player.roster), l.roster, (size_t)GAME_OFFSETOF(GameData, player.marshals), l.marshals,
               (size_t)GAME_OFFSETOF(GameData, player.formation), l.formation, (size_t)GAME_OFFSETOF(GameData, player.mon_key), l.keys_at,
               (size_t)GAME_OFFSETOF(GameData, player.slot), l.end, (unsigned)GAMEDATA_SAVE_FILE_SIZE, l.data_size);
    }
    return ok;
}

static unsigned rd16(const u8* p)
{
    u16 v;

    memcpy(&v, p, 2);
    return v;
}

static void wr16(u8* p, unsigned v)
{
    u16 x = (u16)v;

    memcpy(p, &x, 2);
}

/* The game's checksum (save_checksum): XOR of the data's halfwords as they are in memory, XOR the key. */
static u16 payload_checksum(const u8* data, u32 size)
{
    unsigned sum = 0;
    u32 i;

    for (i = 0; i + 1 < size; i += 2) {
        sum ^= rd16(data + i);
    }
    return (u16)(sum ^ SAVEFILE_CHECKSUM_KEY);
}

/*
 * The payload `src` of layout `from` in this build's layout at `dst` (GAMEDATA_SAVE_FILE_SIZE bytes). Ids are kept as they are (the key
 * remap at the load moves new monsters by key); empty slots become this build's (formations MONSTER_NONE, rankings 0xFF); records, slots,
 * ranking entries and keys of ids this build's cap does not hold are dropped. Returns how many of those were dropped.
 */
static int convert_payload(const u8* src, const SaveLayout* from, u8* dst)
{
    SaveLayout to;
    int e, k, n, dropped = 0;

    save_layout(SAVEFILE_VERSION, MONSTER_CAP, &to);
    memset(dst, 0, to.data_size);
    memcpy(dst + to.misc, src + from->misc, 0x210);
    for (e = 0; e < RANK_ENTRIES; e++) {
        const u8* s = src + (size_t)e * from->rank_size;
        u8* d = dst + (size_t)e * to.rank_size;
        int mon = from->wide ? 4 : 2;
        int tail = 3 * mon; /* marshal_level, marshal_id, then (aligned) score and unkC */

        for (k = 0; k < ARMY_MONSTERS; k++) {
            unsigned id = from->wide ? rd16(s + k * 4 + 2) : s[k * 2 + 1];

            if (id != 0xFF && id >= MONSTER_CAP) {
                id = 0xFF;
                dropped++;
            }
            d[k * 4] = s[k * mon];
            wr16(d + k * 4 + 2, id);
        }
        d[12] = s[tail];
        d[13] = s[tail + 1];
        memcpy(d + 16, s + (from->wide ? 16 : 8), 8); /* score, unkC */
    }
    n = from->cap < to.cap ? from->cap : to.cap;
    memcpy(dst + to.roster, src + from->roster, (size_t)n * sizeof(MonsterRoster));
    for (k = n; k < from->cap; k++) {
        MonsterRoster r;

        memcpy(&r, src + from->roster + (size_t)k * sizeof(MonsterRoster), sizeof(r));
        dropped += r.owned; /* an owned monster past this cap */
    }
    memcpy(dst + to.marshals, src + from->marshals, sizeof(((PlayerData*)0)->marshals));
    for (e = 0; e < MARSHAL_SLOTS; e++) {
        const u8* s = src + from->formation + (size_t)e * from->form_size;
        u8* d = dst + to.formation + (size_t)e * to.form_size;

        d[0] = s[0];
        for (k = 0; k < ARMY_MONSTERS; k++) {
            unsigned id = from->wide ? rd16(s + 2 + 2 * k) : s[1 + k];

            if (from->version == 1) {
                id = id < V1_ROSTER ? id : MONSTER_NONE; /* 0xBB was the console's empty slot */
            } else if (from->version == 2) {
                id = id == 0xFF ? MONSTER_NONE : id;
            } else if (id != MONSTER_NONE && id >= MONSTER_CAP) {
                id = MONSTER_NONE;
                dropped++;
            }
            wr16(d + 2 + 2 * k, id);
        }
    }
    n = from->keys < to.keys ? from->keys : to.keys;
    if (n > 0) {
        memcpy(dst + to.keys_at, src + from->keys_at, (size_t)n * 8);
    }
    return dropped;
}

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

static void write_layout_record(u8* header_block)
{
    u8* r = header_block + LAYOUT_REC_OFFSET;
    u32 size = GAMEDATA_SAVE_FILE_SIZE;

    memcpy(r, "FKML", 4);
    wr16(r + 4, MONSTER_CAP);
    wr16(r + 6, SAVEFILE_VERSION);
    memcpy(r + 8, &size, 4);
}

/* The cap a version 3 file was written with (its header block's record), -1 when it has none. */
static int layout_record_cap(const u8* header_block)
{
    const u8* r = header_block + LAYOUT_REC_OFFSET;

    return memcmp(r, "FKML", 4) == 0 && rd16(r + 6) == 3 ? (int)rd16(r + 4) : -1;
}

void port_save_image_out(u8* data, u32 size)
{
    u8* header_block = data - (SAVEFILE_DATA_OFFSET - SAVEFILE_HEADER_OFFSET);

    write_monster_keys(data, size);
    /* the keys of the story's new missions, in the unused rest of the header block (port_missions.h): save_write's image has the header
     * block (0x200 bytes) right before the data (src/game/save.c: header = area, data = area + 0x200) */
    port_missions_record_write(header_block, data);
    write_layout_record(header_block);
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

/* The new monsters of the save onto the ids they have now (by key): a monster whose mod is gone leaves the roster, the formations and
 * the ranking; a monster defined now but not in the save gets a fresh roster record, as a new game would give it. `data` is a payload in
 * this build's layout. */
static void remap_new_monsters(u8* data, int no_keys)
{
    GameData* g = (GameData*)data; /* the image's data area is 32-byte aligned; the payload is GameData's pointer-free head */
    int* map = (int*)malloc((size_t)PORT_NEWMON_MAX * sizeof(int));  /* old slot -> id now, or MONSTER_NONE */
    int* from = (int*)malloc((size_t)PORT_NEWMON_MAX * sizeof(int)); /* slot now -> old slot, or -1 */
    MonsterRoster* recs = (MonsterRoster*)malloc((size_t)PORT_NEWMON_MAX * sizeof(MonsterRoster));
    int i, f, k;
    int moved = 0, dropped = 0, fresh = 0;

    if (map == NULL || from == NULL || recs == NULL) {
        free(map);
        free(from);
        free(recs);
        return;
    }
    for (i = 0; i < PORT_NEWMON_MAX; i++) {
        from[i] = -1;
    }
    for (i = 0; i < PORT_NEWMON_MAX; i++) {
        int old = PORT_NEWMON_FIRST + i;
        uint64_t h = no_keys ? 0 : saved_hash(data, i);
        int j;

        memcpy(&recs[i], rec_at(data, old), sizeof(MonsterRoster));
        if (h == 0) {
            map[i] = MONSTER_NONE;
            continue;
        }
        j = key_table_find(h, NULL);
        map[i] = j >= 0 ? PORT_NEWMON_FIRST + j : MONSTER_NONE;
        if (j < 0) {
            dropped++;
            continue;
        }
        if (from[j] < 0) {
            from[j] = i;
        }
        if (j != i) {
            moved++;
        }
    }
    for (i = 0; i < PORT_NEWMON_MAX; i++) {
        int id = PORT_NEWMON_FIRST + i;

        if (from[i] >= 0) {
            memcpy(rec_at(data, id), &recs[from[i]], sizeof(MonsterRoster));
        } else if (g_mon[i].defined) {
            roster_init_from_def(1, monster_def_get(id), (MonsterRoster*)rec_at(data, id));
            fresh++;
        } else {
            memset(rec_at(data, id), 0, sizeof(MonsterRoster));
        }
    }
    for (f = 0; f < MARSHAL_SLOTS; f++) {
        for (k = 0; k < ARMY_MONSTERS; k++) {
            int id = g->player.formation[f].monster[k];

            if (is_new_id(id)) {
                g->player.formation[f].monster[k] = (MonId)map[id - PORT_NEWMON_FIRST];
            } else if (id != MONSTER_NONE && id >= ROSTER_COUNT) {
                g->player.formation[f].monster[k] = MONSTER_NONE;
            }
        }
    }
    for (i = 0; i < RANK_ENTRIES; i++) {
        for (k = 0; k < ARMY_MONSTERS; k++) {
            int id = g->ranking[i].monster[k].id;

            if (id != 0xFF && is_new_id(id)) {
                int now = map[id - PORT_NEWMON_FIRST];

                g->ranking[i].monster[k].id = (MonId)(now == MONSTER_NONE ? 0xFF : now);
            }
        }
    }
    write_monster_keys(data, GAMEDATA_SAVE_SIZE);
    free(map);
    free(from);
    free(recs);
    if (moved || dropped || fresh) {
        printf("[save] new monsters: %d moved to their current ids, %d removed (their mod is not installed), %d given a new record\n", moved,
               dropped, fresh);
    }
}

int port_save_file_convert(const uint8_t* img, size_t size, uint8_t** out, size_t* out_size, int* old_version, char* why, size_t why_size)
{
    SaveLayout from, to;
    unsigned version, stored;
    int cap = MONSTER_CAP, dropped;
    size_t new_size;
    uint8_t* buf;

    *out = NULL;
    *out_size = 0;
    if (size < SAVEFILE_DATA_OFFSET) {
        snprintf(why, why_size, "the file is shorter than its header (%zu bytes)", size);
        return -1;
    }
    version = rd16(img + SAVEFILE_HEADER_OFFSET + 2);
    *old_version = (int)version;
    if (version == 3) {
        cap = layout_record_cap(img + SAVEFILE_HEADER_OFFSET);
        if (cap < 0) {
            snprintf(why, why_size, "a version 3 file without its layout record");
            return -1;
        }
        if (cap == MONSTER_CAP) {
            return 0;
        }
        if (cap <= MONSTER_COUNT) {
            snprintf(why, why_size, "a version 3 file of cap %d", cap);
            return -1;
        }
    } else if (version != 1 && version != 2) {
        snprintf(why, why_size, "save version %u is not one this build knows (1 to %d)", version, SAVEFILE_VERSION);
        return -1;
    }
    if (!port_save_layout_check()) {
        snprintf(why, why_size, "this build's save layout is not the one the converter knows (a build error)");
        return -1;
    }
    save_layout((int)version, cap, &from);
    if (size < SAVEFILE_DATA_OFFSET + (size_t)from.data_size) {
        snprintf(why, why_size, "the file (%zu bytes) is shorter than its data (%u bytes from 0x%X)", size, from.data_size, SAVEFILE_DATA_OFFSET);
        return -1;
    }
    stored = rd16(img + SAVEFILE_HEADER_OFFSET);
    if (payload_checksum(img + SAVEFILE_DATA_OFFSET, from.data_size) != stored) {
        snprintf(why, why_size, "its checksum does not match (a damaged file: the game will say so)");
        return -1;
    }
    save_layout(SAVEFILE_VERSION, MONSTER_CAP, &to);
    new_size = align_up(SAVEFILE_DATA_OFFSET + align_up(to.data_size, 0x200), 0x2000);
    buf = (uint8_t*)calloc(1, new_size);
    if (buf == NULL) {
        snprintf(why, why_size, "out of memory");
        return -1;
    }
    memcpy(buf, img, SAVEFILE_DATA_OFFSET); /* comments, banner and icons, the header block with the missions' record */
    dropped = convert_payload(img + SAVEFILE_DATA_OFFSET, &from, buf + SAVEFILE_DATA_OFFSET);
    write_layout_record(buf + SAVEFILE_HEADER_OFFSET);
    wr16(buf + SAVEFILE_HEADER_OFFSET + 2, SAVEFILE_VERSION);
    wr16(buf + SAVEFILE_HEADER_OFFSET, payload_checksum(buf + SAVEFILE_DATA_OFFSET, to.data_size));
    if (dropped > 0) {
        printf("[save] the file's cap (%d ids) is larger than this build's (%d): %d entries of the larger ids were dropped\n", from.cap, MONSTER_CAP,
               dropped);
    }
    *out = buf;
    *out_size = new_size;
    return 1;
}

int port_save_image_in(SaveCtx* ctx, u8* header, u8* data)
{
    SaveFileHeader* h = (SaveFileHeader*)header;

    if (h->version == 1 || h->version == 2) {
        /* a file the start-up conversion did not take (port_card_check.cpp) whose old payload the game's read still holds */
        SaveLayout from;
        u32 keep = ctx->data_size;
        int ok, version = h->version;
        u8* old;

        save_layout(version, 0, &from);
        if (from.data_size > keep || !port_save_layout_check()) {
            return 0;
        }
        ctx->data_size = from.data_size;
        ok = save_checksum(ctx);
        ctx->data_size = keep;
        old = ok ? (u8*)malloc(from.data_size) : NULL;
        if (old == NULL) {
            return 0;
        }
        memcpy(old, data, from.data_size);
        convert_payload(old, &from, data);
        free(old);
        remap_new_monsters(data, version == 1);
        port_missions_clamp_save_record(data, version == 1 ? NULL : header); /* new missions: port_missions.h */
        h->version = SAVEFILE_VERSION;
        printf("[save] a version %d save (an earlier PC build) was converted to version %d\n", version, SAVEFILE_VERSION);
        return 1;
    }
    if (h->version == SAVEFILE_VERSION && layout_record_cap(header) != MONSTER_CAP) {
        printf("[save] a version %d save of another monster cap (%d) reached the game unconverted; refused\n", SAVEFILE_VERSION,
               layout_record_cap(header));
        return 0;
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
