/*
 * Cheats v2, the world side (port/docs/cheats.md, "Cheats v2"): monsters given, marshals unlocked, skill cards added, the map clock held,
 * the player's teams faster on the map, and the mission won through its own script. The battle side (damage multipliers, infinite energy,
 * experience multiplier) is in port_cheats.c next to the v1 battle hook.
 *
 * Every action goes through the game's own routines on the game's own data: the gift of a monster is the mission script's (opcode 35:
 * roster_init_from_def then monster_set_owned), the unlock of a marshal the game's only unlock (start_unit_give), a skill card the reward's and the trader's
 * skill_card_add, and the win is the script's own block, called the way the script's condition calls it (map_script_call). The two map
 * switches are read by the clock tick and the movement step of unit_800060C8.c, which the PC build compiles from a generated copy
 * (port/tools/gen_pc_sources.py) that asks port_map_clock_frozen() and port_map_move_scale().
 */
#include "port_cheats.h"

#include <string.h>

#include <game/card_data.h>
#include <game/game.h>
#include <game/map.h>
#include <game/marshal.h>
#include <game/save.h>
#include <game/unit_80026718.h>
#include <game/unit_800060C8.h>
#include <game/unit_8002D674.h>
#include <game/unit_8009C110.h>

#include "script_layout.h"

extern UnitSetup start_units[3][10]; /* card_data.c: the start units of the three stories (writable on PC, port_data_tables.c) */
void map_script_call(u16 target);         /* unit_800060C8.c: the map interpreter's call (0xFFFF = return) */

static struct {
    int freeze;
    int move;  /* 1, 2, 4 */
} w = { 0, 1 };

void port_cheats_world_off(void)
{
    w.freeze = 0;
    w.move = 1;
}

/* ---- where the data actions may run --------------------------------------------------------------------------------- */

/* The hub (between missions, the Team Make Up menu is reached from it) and the map. Not the two card menus (they list the roster and the
 * cards as they were when they opened), not a battle (it works on the same records in place), not the title or a scene change. */
static const char* world_refusal(void)
{
    if (!port_cheats_enabled()) {
        return "Cheats are off: turn on \"Enable cheats\" first.";
    }
    switch (g_sys.cur_scene) {
    case SCENE_HUB:
    case SCENE_MAP:
        return NULL;
    case SCENE_CARD_MENU_A:
    case SCENE_CARD_MENU_B:
        return "Leave the Team Make Up screen first (it lists your monsters and cards as they were when it opened).";
    case SCENE_BATTLE:
    case SCENE_BATTLE_DEBUG:
        return "Not during a battle: wait until it is over.";
    case SCENE_TRANSITION:
        return "The game is changing scene: try again in a moment.";
    default:
        return "Start or load a game first.";
    }
}

/* Monster `id` is in a team of the player: the formation of a slot whose marshal is unlocked lists it. (The formations of locked slots
 * are left over from NEW GAME, all zero, and mean nothing.) `except` is a slot not to look at (-1 none). Returns the slot or -1. */
static int team_of(int id, int except)
{
    int i;
    int j;

    for (i = 0; i < MARSHAL_SLOTS; i++) {
        const Formation* f;

        if (i == except || !marshal_is_unlocked(SIDE_PLAYER, i)) {
            continue;
        }
        f = formation_get(SIDE_PLAYER, i);
        if (f == NULL || f->marshal >= MARSHAL_COUNT) {
            continue;
        }
        for (j = 0; j < ARMY_MONSTERS; j++) {
            if (f->monster[j] == id) {
                return i;
            }
        }
    }
    return -1;
}

static int has_monster(int id)
{
    return monster_is_owned(SIDE_PLAYER, id) != 0 || team_of(id, -1) >= 0;
}

/* ---- give monsters ---------------------------------------------------------------------------------------------------- */

int port_cheats_roster_list(PortCheatsRosterEntry* out, int max)
{
    int n = 0;
    int id;

    MON_FOR_ROSTER(id) {
        if (out != NULL && n < max) {
            PortCheatsRosterEntry* e = &out[n];

            memset(e, 0, sizeof(*e));
            e->id = id;
            e->owned = has_monster(id);
            e->card = monster_card_number(id);
            port_cheats_monster_name(id, e->name, (int)sizeof(e->name));
        }
        n++;
    }
    return n;
}

static int clamp_level(int level)
{
    return level < 1 ? 1 : (level > MAX_LEVEL ? MAX_LEVEL : level);
}

/* The script's gift, without its popup. 1 given, 0 not (has it, or no record). */
static int give_one(int id, int level)
{
    const MonsterDef* def = monster_def_get(id);
    MonsterRoster* r = roster_get(SIDE_PLAYER, id);

    if (def == NULL || r == NULL || has_monster(id)) {
        return 0;
    }
    roster_init_from_def(level, def, r);
    monster_set_owned(SIDE_PLAYER, id, 1);
    return 1;
}

int port_cheats_give_monster(int id, int level)
{
    const char* why = world_refusal();
    char name[40];

    if (why != NULL) {
        port_cheats_say("%s", why);
        return -1;
    }
    level = clamp_level(level);
    if (id < 0 || MON_NOT_ROSTER(id) || roster_get(SIDE_PLAYER, id) == NULL) {
        port_cheats_say("Monster %d has no place in the roster (only monsters 0 to 176 can be owned).", id);
        return 0;
    }
    port_cheats_monster_name(id, name, (int)sizeof(name));
    if (has_monster(id)) {
        port_cheats_say("You already have %s: the roster holds one of each monster (giving it again would reset it).",
                        name[0] != '\0' ? name : "that monster");
        return 0;
    }
    give_one(id, level);
    port_cheats_world_note(0, 1);
    port_cheats_say("%s joined your collection at level %d. Put it into a team in Team Make Up.", name[0] != '\0' ? name : "The monster",
                    level);
    return 1;
}

int port_cheats_give_all_monsters(int level)
{
    const char* why = world_refusal();
    int n = 0;
    int id;

    if (why != NULL) {
        port_cheats_say("%s", why);
        return -1;
    }
    level = clamp_level(level);
    MON_FOR_ROSTER(id) {
        n += give_one(id, level);
    }
    port_cheats_world_note(0, (unsigned long long)n);
    if (n > 0) {
        port_cheats_say("%d monster(s) joined your collection at level %d.", n, level);
    } else {
        port_cheats_say("You already have every monster: the collection is complete.");
    }
    return n;
}

/* ---- unlock marshals ------------------------------------------------------------------------------------------------- */

int port_cheats_story_marshal_list(PortCheatsStoryMarshal* out, int max)
{
    int story = game_get_story();
    int n = 0;
    int slot;

    if (story < 0 || story >= STORY_COUNT) {
        return 0;
    }
    for (slot = 0; slot < MARSHAL_SLOTS; slot++) {
        const UnitSetup* u = &start_units[story][slot];

        if (u->marshal >= MARSHAL_COUNT) {
            continue;
        }
        if (out != NULL && n < max) {
            PortCheatsStoryMarshal* m = &out[n];

            memset(m, 0, sizeof(*m));
            m->slot = slot;
            m->marshal = u->marshal;
            m->unlocked = marshal_is_unlocked(SIDE_PLAYER, slot);
            port_cheats_message_text(0x172 + u->marshal, m->name, (int)sizeof(m->name)); /* marshal names follow the monsters' */
        }
        n++;
    }
    return n;
}

/* The game's unlock of team slot `slot`; returns 1 when unlocked, and in *kept the start monsters that stayed in their other team. */
static int unlock_one(int slot, int* kept)
{
    int story = game_get_story();
    const UnitSetup* u;
    int other[ARMY_MONSTERS];
    int ids[ARMY_MONSTERS];
    int k;
    int id;

    if (story < 0 || story >= STORY_COUNT || slot < 0 || slot >= MARSHAL_SLOTS) {
        return 0;
    }
    u = &start_units[story][slot];
    if (u->marshal >= MARSHAL_COUNT || marshal_is_unlocked(SIDE_PLAYER, slot)) {
        return 0;
    }
    for (k = 0; k < ARMY_MONSTERS; k++) {
        ids[k] = u->monster[k].id;
        other[k] = MON_IS_ROSTER(ids[k]) ? team_of(ids[k], slot) : -1;
    }
    start_unit_give(slot); /* team = the start unit, marshal unlocked and seen, its monsters owned and assigned to the slot */
    for (k = 0; k < ARMY_MONSTERS; k++) {
        if (other[k] >= 0) {
            /* already in another of the player's teams: it stays there, the new team gets an empty place */
            roster_set_formation(SIDE_PLAYER, ids[k], other[k]);
            ids[k] = MONSTER_NONE;
            (*kept)++;
        }
    }
    formation_set(SIDE_PLAYER, slot, u->marshal, ids[0], ids[1], ids[2]);
    /* monsters that the slot's old (locked) formation had assigned to it and that are not in the new team belong to no team */
    MON_FOR_ROSTER(id) {
        if (roster_get_formation(SIDE_PLAYER, id) == slot && id != ids[0] && id != ids[1] && id != ids[2]) {
            roster_set_formation(SIDE_PLAYER, id, ROSTER_UNASSIGNED);
        }
    }
    return 1;
}

int port_cheats_unlock_marshal(PortCheatsScope scope, int slot)
{
    const char* why = world_refusal();
    int n = 0;
    int kept = 0;
    int i;

    if (why != NULL) {
        port_cheats_say("%s", why);
        return -1;
    }
    if (scope == PORT_CHEATS_ONE) {
        int story = game_get_story();

        if (slot < 0 || slot >= MARSHAL_SLOTS || story < 0 || story >= STORY_COUNT || start_units[story][slot].marshal >= MARSHAL_COUNT) {
            port_cheats_say("This story has no marshal in team slot %d.", slot + 1);
            return 0;
        }
        if (marshal_is_unlocked(SIDE_PLAYER, slot)) {
            port_cheats_say("That marshal is already unlocked.");
            return 0;
        }
        n = unlock_one(slot, &kept);
    } else {
        for (i = 0; i < MARSHAL_SLOTS; i++) {
            n += unlock_one(i, &kept);
        }
    }
    port_cheats_world_note(0, (unsigned long long)n);
    if (n == 0) {
        port_cheats_say("Every marshal of this story is unlocked already.");
    } else if (kept > 0) {
        port_cheats_say("%d marshal(s) unlocked with their teams; %d of their monsters were already in another team and stayed there. "
                        "Deploy them in Team Make Up.",
                        n, kept);
    } else {
        port_cheats_say("%d marshal(s) unlocked with their teams. Deploy them in Team Make Up.", n);
    }
    return n;
}

/* ---- skill cards ---------------------------------------------------------------------------------------------------- */

int port_cheats_skill_count(void)
{
    return SKILL_COUNT;
}

void port_cheats_skill_name(int id, char* out, int size)
{
    if (size > 0) {
        out[0] = '\0';
    }
    if (id >= 0 && id < SKILL_COUNT) {
        port_cheats_message_text(0x552 + id, out, size); /* what the results window shows for a reward card */
    }
}

int port_cheats_cards_held(void)
{
    return skill_card_count();
}

int port_cheats_give_card(int id, int count)
{
    const char* why = world_refusal();
    char name[48];
    int n = 0;

    if (why != NULL) {
        port_cheats_say("%s", why);
        return -1;
    }
    if (id < 0 || id >= SKILL_COUNT || skill_def_get(id) == NULL) {
        port_cheats_say("There is no skill card %d.", id);
        return 0;
    }
    port_cheats_skill_name(id, name, (int)sizeof(name));
    while (n < count && skill_card_add(id) != 0) {
        n++;
    }
    port_cheats_world_note(0, (unsigned long long)n);
    if (n == 0) {
        port_cheats_say("Your card stock is full (%d of %d): use or sell cards first.", skill_card_count(), PORT_CHEATS_CARD_SLOTS);
    } else if (n < count) {
        port_cheats_say("%d x %s added; the stock is now full (%d).", n, name[0] != '\0' ? name : "the card", PORT_CHEATS_CARD_SLOTS);
    } else {
        port_cheats_say("%d x %s added (%d of %d).", n, name[0] != '\0' ? name : "the card", skill_card_count(), PORT_CHEATS_CARD_SLOTS);
    }
    return n;
}

int port_cheats_fill_cards(int id)
{
    return port_cheats_give_card(id, PORT_CHEATS_CARD_SLOTS);
}

/* ---- the map clock ---------------------------------------------------------------------------------------------------- */

int port_cheats_freeze_clock(void)
{
    return port_cheats_enabled() && w.freeze;
}

void port_cheats_set_freeze_clock(int on)
{
    if (port_cheats_enabled()) { /* only while the master switch is on */
        w.freeze = on != 0;
    }
}

/* The clock stands on a minute that a time condition of the mission script tests: 48 (00:00:00), 49 (the end time), 57 (a day, or any
 * day, and an hour and minute). Holding the clock there would make the condition true on every frame instead of for one game minute. */
static int on_condition_minute(void)
{
    const MissionScript* sc = map_get_script();
    const MapScene* m = &g_map;
    int i;

    if (sc == NULL) {
        return 0;
    }
    for (i = 0; i < 0x400; i++) {
        const ScriptCmd* c = &sc->cmd[i];

        if (c->kind != 0) {
            continue;
        }
        switch (c->op) {
        case 48:
            if (m->hour == 0 && m->minute == 0) {
                return 1;
            }
            break;
        case 49:
            if (m->day == m->end_day && m->hour == m->end_hour && m->minute == m->end_minute) {
                return 1;
            }
            break;
        case 57:
            if ((c->arg[0] == 0xF || c->arg[0] == m->day) && c->arg[1] == m->hour && c->arg[2] == m->minute) {
                return 1;
            }
            break;
        default:
            break;
        }
    }
    return 0;
}

int port_map_clock_frozen(void)
{
    if (!port_cheats_freeze_clock()) {
        return 0;
    }
    if (on_condition_minute()) {
        port_cheats_world_note(3, 1);
        return 0;
    }
    port_cheats_world_note(2, 1);
    return 1;
}

/* ---- the teams' speed ------------------------------------------------------------------------------------------------- */

int port_cheats_move_speed(void)
{
    return port_cheats_enabled() ? w.move : 1;
}

void port_cheats_set_move_speed(int factor)
{
    if (port_cheats_enabled()) {
        w.move = (factor == 2 || factor == 4) ? factor : 1;
    }
}

float port_map_move_scale(int side)
{
    return side == 0 ? (float)port_cheats_move_speed() : 1.0f;
}

/* ---- win the mission now ------------------------------------------------------------------------------------------------ */

#define CMD_BASE 0x130 /* file offset of command 0 (map_script_offset_to_index: index = (offset - 0x130) / 16) */
#define CMD_SLOTS 0x400

static int offset_to_index(unsigned off)
{
    if (off < CMD_BASE || (off - CMD_BASE) % 16 != 0 || (off - CMD_BASE) / 16 >= CMD_SLOTS) {
        return -1;
    }
    return (int)((off - CMD_BASE) / 16);
}

/* A command's 16-bit argument at command offset `off` (the script was converted to host order at load, file_convert.c). */
static unsigned arg_w(const ScriptCmd* c, int off)
{
    const HubCmd* h = (const HubCmd*)c;

    return h->arg.w[(off - 2) / 2];
}

/*
 * Whether the commands from index `start` reach "end mission, won" (opcode 39, b2 != 0) without a battle (opcodes 32-34) on the way,
 * following what the interpreter can do: the next command, a goto, and both outcomes of every condition (a call target, or falling
 * through). A return, a skip, an end of mission, an opcode no interpreter handles and a battle end the walk.
 */
static int reaches_win(const MissionScript* sc, int start)
{
    static unsigned char seen[CMD_SLOTS];
    int stack[4 * CMD_SLOTS];
    int sp = 0;

    memset(seen, 0, sizeof(seen));
    stack[sp++] = start;
    while (sp > 0) {
        int i = stack[--sp];
        const ScriptCmd* c;
        const PortScriptOp* op;
        int k;
        int next;

        if (i < 0 || i >= CMD_SLOTS || seen[i]) {
            continue;
        }
        seen[i] = 1;
        c = &sc->cmd[i];
        if (c->kind == PORT_SCRIPT_KIND_MARKER) {
            stack[sp++] = i + 1;
            continue;
        }
        if (c->kind != 0) {
            continue; /* a skip */
        }
        switch (c->op) {
        case 39:
            if (c->arg[0] != 0) {
                return 1;
            }
            continue;
        case 0:  /* empty: the interpreter waits there for ever */
        case 30: /* return */
        case 31: /* return to the base level */
        case 32: /* the three engagement triggers start a battle */
        case 33:
        case 34:
            continue;
        case 15: /* no-ops */
        case 16:
        case 17:
            stack[sp++] = i + 1;
            continue;
        default:
            break;
        }
        op = port_script_op(c->op);
        if (op == NULL) {
            continue; /* an opcode the map interpreter does not handle: it yields there for ever */
        }
        next = i + 1 + op->extra_cmds;
        if (c->op == 27) {
            int t = offset_to_index(arg_w(c, 2));

            if (t >= 0 && sp < 4 * CMD_SLOTS) {
                stack[sp++] = t;
            }
            continue;
        }
        if (sp < 4 * CMD_SLOTS) {
            stack[sp++] = next;
        }
        for (k = 0; k < op->nfields; k++) {
            if (op->fields[k].sem == SEM_BRANCH) {
                unsigned v = arg_w(c, op->fields[k].off);
                int t = (v == 0 || v == 0xFFFF) ? -1 : offset_to_index(v);

                if (t >= 0 && sp < 4 * CMD_SLOTS) {
                    stack[sp++] = t;
                }
            }
        }
    }
    return 0;
}

/*
 * Runs the script from command `start` on paper, as the map interpreter would run it now, called from the main loop: the conditions are
 * decided with the live state (the clock, the bases' owners and garrisons, the script flags, the roster, the units' defeat flags, the
 * finished stories), with the flags that the walk itself sets (28) and the gifts and removals it makes (35, 36) taken into account; calls
 * and returns use a stack like the interpreter's. Actions that only show something or move units (dialogue, camera, sound, waits, enemy
 * orders) are stepped over. Returns 1 when the walk reaches "end mission, won"; 0 when it reaches a loss, a battle (32-34), returns to the
 * main loop, or meets a condition it cannot decide (a unit near a point, opcode 54; 61, whose call is followed by a second one; a flag
 * that a random number set; a unit condition after the walk moved units).
 *
 * A block can choose between a win and a loss by what happened before (Y13: the closing block ends the mission won only when Mai's team
 * was the one that met Joey, flag 1 = 2; otherwise Scott's speech and "end, lost"). The walk follows that choice as the game would, so the
 * cheat starts a block only when the block, run now, ends in a victory.
 */
typedef struct WinSim {
    u8 flag[16];
    u8 flag_known[16];
    signed char owned[256]; /* -1 the roster's own answer, 0 / 1 what the walk changed it to */
    int units_moved;
    int stack[4];
    int sp;
} WinSim;

static int sim_owned(const WinSim* s, int id)
{
    if (id >= 0 && id < 256 && s->owned[id] >= 0) {
        return s->owned[id];
    }
    return monster_is_owned(SIDE_PLAYER, id) != 0;
}

static const MapNode* sim_node(int i)
{
    if (i < 0 || i >= MAP_UNITS_PER_SIDE) {
        return NULL;
    }
    return (const MapNode*)g_map_units[2][i].data;
}

/* The outcome of condition `c` now: 1 true, 0 false, -1 not decidable. */
static int sim_cond(const ScriptCmd* c, const WinSim* s)
{
    const MapScene* m = &g_map;
    const u8* b = c->arg; /* b[o - 2] is the byte at command offset o */
    int i;

    switch (c->op) {
    case 48:
        return m->hour == 0 && m->minute == 0 && m->second == 0;
    case 49:
        return m->day == m->end_day && m->hour == m->end_hour && m->minute == m->end_minute;
    case 50: {
        const MapNode* n = sim_node(b[0]);

        return n == NULL ? -1 : n->owner == b[1];
    }
    case 51: /* an engagement at a base, 53 a marshal meeting an enemy: both need map mode 9, and the cheat runs in mode 0 */
    case 53:
        return 0;
    case 52:
        return (b[0] < 16 && s->flag_known[b[0]]) ? s->flag[b[0]] == b[1] : -1;
    case 55: {
        const MapNode* n = sim_node(b[2]);

        if (n == NULL || s->units_moved) {
            return -1;
        }
        if (n->owner != b[0]) {
            return 0;
        }
        for (i = 0; i < 8; i++) {
            if (n->garrison[i] == b[1]) {
                return 1;
            }
        }
        return 0;
    }
    case 56: {
        int count = 0;

        if (b[0] > 2) {
            return -1;
        }
        for (i = 0; i < m->node_count; i++) {
            const MapNode* n = sim_node(i);

            if (n == NULL) {
                return -1;
            }
            count += n->owner == b[0];
        }
        return count == b[1];
    }
    case 57:
        return (b[0] == 0xF || b[0] == m->day) && b[1] == m->hour && b[2] == m->minute;
    case 58:
        return marshal_is_unlocked(SIDE_PLAYER, b[0]) != 0;
    case 59:
        return sim_owned(s, arg_w(c, 2));
    case 60:
        if (s->units_moved || b[0] > 1) {
            return -1;
        }
        if (b[0] == 0) {
            for (i = 0; i < m->player_units; i++) {
                const ArmySlot* a = (const ArmySlot*)g_map_units[0][i].data;
                const Formation* f;

                if (a == NULL) {
                    return -1;
                }
                f = formation_get(a->id >> 4, a->id & 0xF);
                if (f != NULL && b[1] == f->marshal && (g_map_units[0][i].flags & 0x10) != 0) {
                    return 1;
                }
            }
            return 0;
        }
        return b[1] < MAP_UNITS_PER_SIDE ? (g_map_units[1][b[1]].flags & 0x10) != 0 : -1;
    case 62:
        return (m->unk90 & 0x800) != 0;
    case 63:
        return game_get_story_clear() != 0;
    default:
        return -1;
    }
}

/* The targets of a condition: [0] when it holds, [1] when it does not (0 next, 0xFFFF return, else a call). */
static int sim_targets(const ScriptCmd* c, unsigned t[2])
{
    switch (c->op) {
    case 48:
    case 49:
    case 51:
    case 62:
        t[0] = arg_w(c, 2), t[1] = arg_w(c, 4);
        return 1;
    case 50:
    case 52:
    case 56:
    case 58:
    case 59:
    case 60:
        t[0] = arg_w(c, 4), t[1] = arg_w(c, 6);
        return 1;
    case 53:
    case 55:
    case 57:
        t[0] = arg_w(c, 6), t[1] = arg_w(c, 8);
        return 1;
    case 63: /* its first target is the "no" one */
        t[0] = arg_w(c, 4), t[1] = arg_w(c, 2);
        return 1;
    default:
        return 0;
    }
}

static int sim_win(const MissionScript* sc, int start)
{
    const HubScript* ctx = hub_get_script();
    WinSim s;
    int pc = start;
    int steps;

    memset(&s, 0, sizeof(s));
    memcpy(s.flag, ctx->flag, 16);
    memset(s.flag_known, 1, sizeof(s.flag_known));
    memset(s.owned, -1, sizeof(s.owned));
    for (steps = 0; steps < 4096; steps++) {
        const ScriptCmd* c;
        const PortScriptOp* op;
        unsigned t[2];
        unsigned target;
        int r;

        if (pc < 0 || pc >= CMD_SLOTS) {
            return 0;
        }
        c = &sc->cmd[pc];
        if (c->kind == PORT_SCRIPT_KIND_MARKER) {
            pc++;
            continue;
        }
        if (c->kind != 0) {
            return 0; /* a skip: outside a block */
        }
        if (sim_targets(c, t)) {
            r = sim_cond(c, &s);
            if (r < 0) {
                return 0;
            }
            target = t[r ? 0 : 1];
            if (target == 0) {
                pc++;
            } else if (target == 0xFFFF) {
                if (s.sp == 0) {
                    return 0; /* back in the main loop without an end */
                }
                pc = s.stack[--s.sp];
            } else {
                if (s.sp >= 4 || offset_to_index(target) < 0) {
                    return 0;
                }
                s.stack[s.sp++] = pc + 1;
                pc = offset_to_index(target);
            }
            continue;
        }
        switch (c->op) {
        case 39:
            return c->arg[0] != 0;
        case 30:
            if (s.sp == 0) {
                return 0;
            }
            pc = s.stack[--s.sp];
            continue;
        case 0:
        case 31:
        case 32:
        case 33:
        case 34:
        case 54:
        case 61:
            return 0;
        case 27:
            pc = offset_to_index(arg_w(c, 2));
            continue;
        case 28:
            if (c->arg[0] < 16) {
                s.flag[c->arg[0]] = c->arg[1];
                s.flag_known[c->arg[0]] = 1;
            }
            pc++;
            continue;
        case 18:
            if (c->arg[0] < 16) {
                s.flag_known[c->arg[0]] = 0;
            }
            pc++;
            continue;
        case 35:
            if (c->arg[2] == 0 && arg_w(c, 2) < 256) {
                s.owned[arg_w(c, 2)] = 1;
            }
            pc++;
            continue;
        case 36:
            if (c->arg[0] != 0) {
                s.owned[c->arg[1]] = 0;
            }
            pc++;
            continue;
        case 20:
        case 21:
        case 41:
        case 42:
        case 44:
        case 45:
        case 46:
        case 65:
            s.units_moved = 1;
            break;
        case 15:
        case 16:
        case 17:
            pc++;
            continue;
        default:
            break;
        }
        op = port_script_op(c->op);
        if (op == NULL) {
            return 0; /* the interpreter would wait at an opcode it does not know */
        }
        pc += 1 + op->extra_cmds;
    }
    return 0;
}

/* The call target (a file offset) of the first condition of the main loop (from the map entry, the marker of mode 4, to the loop's skip)
 * whose block ends in a victory: with `live` set, when run now (sim_win); otherwise on any path of the script (reaches_win, the disc
 * survey of the self test). 0 when there is none. */
static unsigned win_target(const MissionScript* sc, int entry, int live)
{
    int i;

    for (i = entry; i >= 0 && i < CMD_SLOTS; i++) {
        const ScriptCmd* c = &sc->cmd[i];
        const PortScriptOp* op;
        int k;

        if (c->kind == PORT_SCRIPT_KIND_SKIP) {
            break;
        }
        if (c->kind != 0) {
            continue;
        }
        op = port_script_op(c->op);
        if (op == NULL) {
            continue;
        }
        if (c->op == 32 || c->op == 33 || c->op == 34) {
            continue; /* a battle's outcome is not a direct win */
        }
        for (k = 0; k < op->nfields; k++) {
            if (op->fields[k].sem == SEM_BRANCH) {
                unsigned v = arg_w(c, op->fields[k].off);
                int t = (v == 0 || v == 0xFFFF) ? -1 : offset_to_index(v);

                if (t >= 0 && (live ? sim_win(sc, t) : reaches_win(sc, t))) {
                    return v;
                }
            }
        }
        i += op->extra_cmds;
    }
    return 0;
}

unsigned port_cheats_win_target_of(const void* script)
{
    const MissionScript* sc = (const MissionScript*)script;
    int entry;

    if (sc->start_cmd < CMD_BASE) {
        return 0; /* the story endings: no map part */
    }
    entry = offset_to_index(sc->start_cmd);
    return entry < 0 ? 0 : win_target(sc, entry, 0);
}

const char* port_cheats_win_unavailable(void)
{
    const MapScene* m = &g_map;
    const HubScript* ctx;
    const MissionScript* sc;

    if (!port_cheats_enabled()) {
        return "Cheats are off: turn on \"Enable cheats\" first.";
    }
    if (g_sys.cur_scene != SCENE_MAP) {
        return "Only on a mission's map.";
    }
    if (sys_paused_get() != 0) {
        return "Not while the game is paused.";
    }
    if ((m->flags2 & 1) != 0 || m->mode == MAPMODE_DEBUG) {
        return "Not on a debug or challenge map (no mission script to win).";
    }
    if (m->mode != MAPMODE_PLAY) {
        return m->mode == MAPMODE_END ? "The mission is ending already." : "Wait until the map is in play (no intro, battle start or ending).";
    }
    if (m->phase != 0 || (m->flags & 1) != 0 || (m->popup[0].flags & 1) != 0 || (m->popup[1].flags & 1) != 0) {
        return "Close the open window or message first.";
    }
    ctx = hub_get_script();
    if (ctx->mode != 4 || ctx->sp != 0 || (s32)ctx->pc != ctx->entry_b) {
        return "The mission's script is busy (a scene or message is running): try again in a moment.";
    }
    sc = map_get_script();
    if (sc == NULL || win_target(sc, ctx->entry_b, 0) == 0) {
        return "This mission has no win the script can start directly (it is won through a battle or a scene).";
    }
    if (win_target(sc, ctx->entry_b, 1) == 0) {
        return "Not yet: this mission's victory depends on something that has not happened (its closing scene would end in a loss now).";
    }
    return NULL;
}

int port_cheats_win_now(void)
{
    const char* why = port_cheats_win_unavailable();
    unsigned target;

    if (why != NULL) {
        port_cheats_say("%s", why);
        return 0;
    }
    target = win_target(map_get_script(), hub_get_script()->entry_b, 1);
    map_script_call((u16)target); /* as the loop's condition would: push the next command, run the block */
    port_cheats_world_note(1, 1);
    port_cheats_say("The mission's own win sequence has started (script block at 0x%04X).", target);
    return 1;
}
