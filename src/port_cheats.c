/*
 * Cheats: see port_cheats.h and docs/cheats.md.
 *
 * The data actions (gold, levels) call the game's own functions on the game's own data (GameData, g_game) and never touch
 * a raw address. The battle switches are consulted by port_battle_hp_hook, which battle.c calls (in the PC build's generated copy)
 * at every place where the battle code lowers a monster's hit points.
 */
#include "port_cheats.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include <game/battle_types.h>
#include <game/card_data.h>
#include <game/game.h>
#include <game/marshal.h>
#include <game/text.h>
#include <game/map.h>

extern BattleState g_battle; /* battle.c: the battle's state, side 0 is the player */
extern UnitSetup start_units[3][10]; /* card_data.c: the start units of the three stories */

static struct {
    int enabled;
    int invincible;
    int one_hit;
    int damage_mine;   /* 1, 2, 4 (0 = not set: 1) */
    int damage_enemy;  /* 100, 50, 0 percent (-1 = not set: 100) */
    int infinite_energy;
    int exp_mult;      /* 1, 2, 4 (0 = not set: 1) */
    PortCheatsStats stats;
    PortCheatsStats2 stats2;
    char message[200];
    int locks;            /* port_cheats_lock count (the versus session) */
    char lock_reason[160];
} g = { .damage_enemy = -1 };

static void say(const char* fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(g.message, sizeof(g.message), fmt, ap);
    va_end(ap);
}

void port_cheats_say(const char* fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(g.message, sizeof(g.message), fmt, ap);
    va_end(ap);
}

const char* port_cheats_message(void)
{
    return g.message;
}

int port_cheats_enabled(void)
{
    return g.enabled;
}

void port_cheats_set_enabled(int on)
{
    if (on && g.locks > 0) {
        say("Cheats are off: %s.", g.lock_reason);
        on = 0;
    }
    g.enabled = on != 0;
    if (!g.enabled) {
        g.invincible = 0;
        g.one_hit = 0; /* turning the master switch off turns everything off */
        g.damage_mine = 1;
        g.damage_enemy = 100;
        g.infinite_energy = 0;
        g.exp_mult = 1;
        port_cheats_world_off();
    }
}

void port_cheats_lock(const char* reason)
{
    if (g.locks++ == 0) {
        snprintf(g.lock_reason, sizeof(g.lock_reason), "%s", reason != NULL && reason[0] != '\0' ? reason : "locked");
    }
    port_cheats_set_enabled(0);
}

void port_cheats_unlock(void)
{
    if (g.locks > 0 && --g.locks == 0) {
        g.lock_reason[0] = '\0';
    }
}

int port_cheats_locked(void)
{
    return g.locks > 0;
}

const char* port_cheats_lock_reason(void)
{
    return g.lock_reason;
}

/* ---- the v2 battle switches: each reads as its neutral value while the master switch is off ---- */

static int one_of(int v, int a, int b, int c, int dflt)
{
    return (v == a || v == b || v == c) ? v : dflt;
}

int port_cheats_damage_mine(void)
{
    return g.enabled ? one_of(g.damage_mine, 1, 2, 4, 1) : 1;
}

void port_cheats_set_damage_mine(int factor)
{
    if (g.enabled) { /* v2 switches are only set while the master switch is on */
        g.damage_mine = one_of(factor, 1, 2, 4, 1);
    }
}

int port_cheats_damage_enemy(void)
{
    return g.enabled ? one_of(g.damage_enemy, 100, 50, 0, 100) : 100;
}

void port_cheats_set_damage_enemy(int percent)
{
    if (g.enabled) {
        g.damage_enemy = one_of(percent, 100, 50, 0, 100);
    }
}

int port_cheats_infinite_energy(void)
{
    return g.enabled && g.infinite_energy;
}

void port_cheats_set_infinite_energy(int on)
{
    if (g.enabled) {
        g.infinite_energy = on != 0;
    }
}

int port_cheats_exp_mult(void)
{
    return g.enabled ? one_of(g.exp_mult, 1, 2, 4, 1) : 1;
}

void port_cheats_set_exp_mult(int factor)
{
    if (g.enabled) {
        g.exp_mult = one_of(factor, 1, 2, 4, 1);
    }
}

void port_cheats_stats2(PortCheatsStats2* out)
{
    *out = g.stats2;
}

void port_cheats_world_note(int kind, unsigned long long n)
{
    switch (kind) {
    case 0:
        g.stats2.given += n;
        break;
    case 1:
        g.stats2.wins += n;
        break;
    case 2:
        g.stats2.clock_held += n;
        break;
    case 3:
        g.stats2.clock_ran_on += n;
        break;
    default:
        break;
    }
}

int port_cheats_invincible(void)
{
    return g.enabled && g.invincible;
}

void port_cheats_set_invincible(int on)
{
    g.invincible = on != 0;
}

int port_cheats_one_hit(void)
{
    return g.enabled && g.one_hit;
}

void port_cheats_set_one_hit(int on)
{
    g.one_hit = on != 0;
}

void port_cheats_stats(PortCheatsStats* out)
{
    *out = g.stats;
}

/* ---- the state the actions work on ----------------------------------------------------------------------------------- */

static int in_battle(void)
{
    return g_sys.cur_scene == SCENE_BATTLE || g_sys.cur_scene == SCENE_BATTLE_DEBUG;
}

/* Why the data actions cannot run now, or NULL. The scenes that work on the player's progress are the mission hub, the map and the
 * two card menus; a battle holds pointers into the same records (it works on them in place), and the title and a scene change have
 * no game in progress. */
static const char* data_unavailable(void)
{
    switch (g_sys.cur_scene) {
    case SCENE_CARD_MENU_A:
    case SCENE_CARD_MENU_B:
    case SCENE_HUB:
    case SCENE_MAP:
        return NULL;
    case SCENE_BATTLE:
    case SCENE_BATTLE_DEBUG:
        return "Not during a battle: wait until it is over.";
    case SCENE_TRANSITION:
        return "The game is changing scene: try again in a moment.";
    default:
        return "Start or load a game first.";
    }
}

static const char* refusal(void)
{
    const char* why;

    if (!g.enabled) {
        return "Cheats are off: turn on \"Enable cheats\" first.";
    }
    why = data_unavailable();
    return why;
}

static unsigned gold_now(void)
{
    /* The map scene works on its own counter and writes it back to GameData when the mission ends. */
    if (g_sys.cur_scene == SCENE_MAP) {
        return g_map.gold < 0 ? 0u : (unsigned)g_map.gold;
    }
    return (unsigned)game_get_gold();
}

static int monster_in_team(int id)
{
    int i;
    int j;

    for (i = 0; i < MARSHAL_SLOTS; i++) {
        const Formation* f = formation_get(SIDE_PLAYER, i);

        /* only unlocked slots: a locked slot's formation is NEW GAME's zeroed one (marshal 0, monsters 0), not a team */
        if (f == NULL || f->marshal >= MARSHAL_COUNT || !marshal_is_unlocked(SIDE_PLAYER, i)) {
            continue;
        }
        for (j = 0; j < ARMY_MONSTERS; j++) {
            if (f->monster[j] == id) {
                return 1;
            }
        }
    }
    return 0;
}

/* A monster is the player's when the game flags it as owned or a team has it (the first monsters of a story are in a team without the flag). */
static int monster_owned(int id)
{
    return monster_is_owned(SIDE_PLAYER, id) != 0 || monster_in_team(id);
}

void port_cheats_status(PortCheatsStatus* out)
{
    int i;
    int slot;

    memset(out, 0, sizeof(*out));
    out->scene = g_sys.cur_scene;
    out->in_battle = in_battle();
    out->why_not = data_unavailable();
    out->data_ok = out->why_not == NULL;
    out->gold = gold_now();
    out->story = game_get_story();
    MON_FOR_ROSTER(i) { /* the new monsters of mods too (card.h) */
        if (monster_owned(i)) {
            out->owned++;
            if (monster_in_team(i)) {
                out->in_teams++;
            }
        }
    }
    for (slot = 0; slot < MARSHAL_SLOTS; slot++) {
        if (marshal_is_unlocked(SIDE_PLAYER, slot) && marshal_def_get(formation_get(SIDE_PLAYER, slot)->marshal) != NULL) {
            out->marshals++;
        }
    }
}

/* ---- gold ----------------------------------------------------------------------------------------------------------- */

int port_cheats_gold_set(unsigned amount)
{
    const char* why = refusal();

    if (why != NULL) {
        say("%s", why);
        return 0;
    }
    if (amount > PORT_CHEATS_GOLD_MAX) {
        amount = PORT_CHEATS_GOLD_MAX;
    }
    game_set_gold((int)amount);
    if (g_sys.cur_scene == SCENE_MAP) {
        g_map.gold = (s32)amount; /* the map scene's own counter, written back to GameData by the scene */
    }
    g.stats.actions++;
    say("Gold set to %u.", amount);
    return 1;
}

int port_cheats_gold_add(int amount)
{
    long long v;
    const char* why = refusal();

    if (why != NULL) {
        say("%s", why);
        return 0;
    }
    v = (long long)gold_now() + (long long)amount;
    if (v < 0) {
        v = 0;
    } else if (v > (long long)PORT_CHEATS_GOLD_MAX) {
        v = (long long)PORT_CHEATS_GOLD_MAX;
    }
    return port_cheats_gold_set((unsigned)v);
}

/* ---- names ---------------------------------------------------------------------------------------------------------- */

/* The game's glyph code of each ASCII character, asked of the game itself (text_format_codes), so that a code of a message can be turned
 * back into a letter without knowing the font's layout. [0] is the half-width set, [1] the other. */
static u16 g_glyph[2][0x5F];
static int g_glyph_ready;

static void glyph_tables(void)
{
    int style;
    int c;

    if (g_glyph_ready) {
        return;
    }
    for (style = 0; style < 2; style++) {
        for (c = 0x20; c < 0x7F; c++) {
            u16 code = 0;

            if (text_format_codes(1, &code, style, "%c", c) != 1) {
                code = 0xFFFF;
            }
            g_glyph[style][c - 0x20] = code;
        }
    }
    g_glyph_ready = 1;
}

/* The text of message `msg` as ASCII, as far as its glyphs are the game's Latin ones; "" otherwise. */
static void message_text(int msg, char* out, int size);

void port_cheats_message_text(int msg, char* out, int size)
{
    message_text(msg, out, size);
}

static void message_text(int msg, char* out, int size)
{
    u16 codes[64];
    int n;
    int i;
    int len = 0;

    if (size <= 0) {
        return;
    }
    out[0] = '\0';
    glyph_tables();
    n = text_get_message(64, codes, msg);
    for (i = 0; i < n && len < size - 1; i++) {
        int c;
        int found = -1;

        for (c = 0; c < 0x5F && found < 0; c++) {
            if (codes[i] == g_glyph[0][c] || codes[i] == g_glyph[1][c]) {
                found = c;
            }
        }
        if (found >= 0) {
            out[len++] = (char)(found + 0x20);
        }
    }
    out[len] = '\0';
}

void port_cheats_monster_name(int id, char* out, int size)
{
    if (size > 0) {
        out[0] = '\0';
    }
    if (id >= 0 && !MON_NOT_DEF(id)) {
        message_text(MON_MSG(id, id + 0xB7), out, size); /* name = message id + 0xB7 (docs/new-monsters.md, T24), a new monster's own */
    }
}

int port_cheats_marshal_list(PortCheatsMarshal* out, int max)
{
    int count = 0;
    int slot;

    for (slot = 0; slot < MARSHAL_SLOTS; slot++) {
        const Formation* f = formation_get(SIDE_PLAYER, slot);
        const MarshalRec* rec = marshal_rec_get(SIDE_PLAYER, slot);
        int unlocked = marshal_is_unlocked(SIDE_PLAYER, slot);
        int story = game_get_story();
        int marshal;

        if (f == NULL || rec == NULL) {
            continue;
        }
        /* A locked slot's formation is what NEW GAME's clear left (all zero: marshal 0); the marshal the slot will have is the story's start
         * unit's (handbook 4.3). */
        marshal = unlocked ? f->marshal : (story >= 0 && story < STORY_COUNT ? start_units[story][slot].marshal : MARSHAL_COUNT);
        if (marshal_def_get(marshal) == NULL) {
            continue;
        }
        if (out != NULL && count < max) {
            PortCheatsMarshal* m = &out[count];

            memset(m, 0, sizeof(*m));
            m->slot = slot;
            m->marshal = marshal;
            m->level = exp_to_level(rec->exp);
            m->unlocked = unlocked;
            message_text(0x172 + marshal, m->name, (int)sizeof(m->name)); /* marshal names follow the monsters' (docs/new-monsters.md) */
        }
        count++;
    }
    return count;
}

/* ---- the roster ----------------------------------------------------------------------------------------------------- */

int port_cheats_monster_list(PortCheatsMonster* out, int max)
{
    int count = 0;
    int id;

    MON_FOR_ROSTER(id) {
        const MonsterRoster* r = roster_get(SIDE_PLAYER, id);

        if (r == NULL || !monster_owned(id)) {
            continue;
        }
        if (out != NULL && count < max) {
            PortCheatsMonster* m = &out[count];

            memset(m, 0, sizeof(*m));
            m->id = id;
            m->card = monster_card_number(id);
            m->level = exp_to_level(r->exp);
            m->hp = r->hp;
            m->atk = r->atk;
            m->def = r->def;
            m->in_team = monster_in_team(id);
            port_cheats_monster_name(id, m->name, (int)sizeof(m->name));
        }
        count++;
    }
    return count;
}

/* ---- levels --------------------------------------------------------------------------------------------------------- */

/*
 * Rebuilds the player's runtime unit records from the roster, as the game does itself whenever it shows a unit (army_slot_refresh with the
 * unit's own formation index, "init" off so that current hit points and skill charges stay). Only records that were built are
 * rebuilt: a slot that never was has no marshal, and the formation index in its id would build one out of nothing. stats_compute leaves
 * the stored experience alone when init is off, so it is copied from the roster here: the battle counts its experience up from that
 * copy and writes the result back to the roster, so a stale one would take the level away again.
 */
static void rebuild_slots(void)
{
    int k;
    int j;

    for (k = 0; k < ARMY_SLOTS; k++) {
        ArmySlot* s = army_slot_get(SIDE_PLAYER, k);

        if (s == NULL || s->marshal_def == NULL || s->marshal_rec == NULL || (s->id & 0xF) >= MARSHAL_SLOTS) {
            continue;
        }
        if (army_slot_refresh(SIDE_PLAYER, k, -1, 0) == NULL) {
            continue;
        }
        s->marshal.exp = s->marshal_rec->exp;
        for (j = 0; j < ARMY_MONSTERS; j++) {
            ArmySlotMonster* m = &s->monster[j];

            if (m->roster != NULL) {
                m->stats.exp = m->roster->exp;
            }
        }
    }
}

static int clamp_level(int level)
{
    return level < 1 ? 1 : (level > MAX_LEVEL ? MAX_LEVEL : level);
}

/* One monster up to `level` through the game's level-up routine. Returns 1 when it gained levels. */
static int raise_monster(int id, int level)
{
    MonsterRoster* r = roster_get(SIDE_PLAYER, id);
    const MonsterDef* def = monster_def_get(id);

    if (r == NULL || def == NULL || exp_to_level(r->exp) >= level) {
        return 0;
    }
    return roster_grow(level_to_exp(level), def, r);
}

int port_cheats_monster_level(PortCheatsScope scope, int id, int level)
{
    const char* why = refusal();
    int count = 0;
    int i;

    if (why != NULL) {
        say("%s", why);
        return -1;
    }
    level = clamp_level(level);
    if (scope == PORT_CHEATS_ONE) {
        if (id < 0 || MON_NOT_ROSTER(id) || !monster_owned(id)) {
            say("That monster is not in your collection.");
            return -1;
        }
        count = raise_monster(id, level);
    } else {
        MON_FOR_ROSTER(i) {
            if (!monster_owned(i) || (scope == PORT_CHEATS_TEAMS && !monster_in_team(i))) {
                continue;
            }
            count += raise_monster(i, level);
        }
    }
    if (count > 0) {
        rebuild_slots();
    }
    g.stats.actions++;
    if (count > 0) {
        say("%d monster(s) raised to level %d.", count, level);
    } else {
        say("No monster was below level %d.", level);
    }
    return count;
}

int port_cheats_marshal_level(PortCheatsScope scope, int slot, int level)
{
    const char* why = refusal();
    int count = 0;
    int i;

    if (why != NULL) {
        say("%s", why);
        return -1;
    }
    level = clamp_level(level);
    for (i = 0; i < MARSHAL_SLOTS; i++) {
        const Formation* f = formation_get(SIDE_PLAYER, i);
        const MarshalDef* def;
        MarshalRec* rec;

        if (scope == PORT_CHEATS_ONE && i != slot) {
            continue;
        }
        if (f == NULL || (def = marshal_def_get(f->marshal)) == NULL || !marshal_is_unlocked(SIDE_PLAYER, i)) {
            continue;
        }
        rec = marshal_rec_get(SIDE_PLAYER, i);
        if (rec == NULL || exp_to_level(rec->exp) >= level) {
            continue;
        }
        marshal_grow(level_to_exp(level), def, rec);
        count++;
    }
    if (count > 0) {
        rebuild_slots();
    }
    g.stats.actions++;
    if (count > 0) {
        say("%d marshal(s) raised to level %d.", count, level);
    } else {
        say("No marshal was below level %d.", level);
    }
    return count;
}

/* ---- the battle hook ------------------------------------------------------------------------------------------------- */

/* The side (0 the player, 1 the enemy) of a BattleMonster that lives in the battle state, -1 for anything else (a copy, a summon's record). */
static int battle_side_of(const BattleMonster* m)
{
    const char* p = (const char*)m;
    int side;

    /* BattleSide holds pointers, so its size is not the console's 0x114 on the host: the array's own elements are the measure. */
    for (side = 0; side < BATTLE_SIDES; side++) {
        const char* lo = (const char*)&g_battle.side[side];

        if (p >= lo && p < lo + sizeof(BattleSide)) {
            return side;
        }
    }
    return -1;
}

int port_battle_hp_hook(const BattleMonster* target, int kind, int old_hp, int new_hp)
{
    int side;
    int mine = port_cheats_damage_mine();
    int enemy = port_cheats_damage_enemy();

    if (!g.enabled || (!g.invincible && !g.one_hit && mine == 1 && enemy == 100)) {
        return new_hp;
    }
    side = battle_side_of(target);
    if (side == SIDE_PLAYER) {
        if (g.invincible && new_hp < old_hp) {
            g.stats.blocked++;
            return old_hp;
        }
        /* the enemy's damage: a hit's loss times 1/2 or 0 (the game's damage formula has run; only the loss is scaled) */
        if (kind == PORT_HP_HIT && enemy != 100 && new_hp < old_hp) {
            g.stats2.dmg_scaled++;
            return old_hp - (old_hp - new_hp) * enemy / 100;
        }
    } else if (side == SIDE_OPPONENT) {
        if (g.one_hit && kind == PORT_HP_HIT && old_hp > 0) {
            g.stats.one_hits++;
            return 0;
        }
        /* the player's damage: a hit's loss times 2 or 4, down to 0 */
        if (kind == PORT_HP_HIT && mine != 1 && new_hp < old_hp) {
            long long v = (long long)old_hp - (long long)(old_hp - new_hp) * mine;

            g.stats2.dmg_scaled++;
            return v < 0 ? 0 : (int)v;
        }
    }
    return new_hp;
}

int port_battle_energy_hook(const BattleMonster* m, int old_energy, int new_energy)
{
    if (!port_cheats_infinite_energy() || new_energy >= old_energy || battle_side_of(m) != SIDE_PLAYER) {
        return new_energy;
    }
    g.stats2.energy_kept++;
    return old_energy;
}

int port_battle_exp_hook(int side, int marshal, int amount)
{
    int mult = port_cheats_exp_mult();

    (void)marshal;
    if (mult == 1 || side != SIDE_PLAYER || amount <= 0) {
        return amount;
    }
    g.stats2.exp_scaled++;
    return amount * mult; /* both callers cap the sum at 0xFFFF */
}
