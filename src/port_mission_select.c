/*
 * Mission select and story unlocks: see port_mission_select.h and docs/mission-select.md.
 *
 * How a mission's start state is built (port_ms_build):
 *
 *   1. NEW GAME's set-up of GameData, as the title does it (title.c, state 18): game_data_init, the story (game_set_story), and
 *      the story's start unit 0 (start_unit_give). With story-clear bits (a later playthrough, always for Joey), the title's other path:
 *      the bits, the story, the further-hero set-up of a loaded save (game_next_hero_setup: the hero's start monsters, +30 levels per cleared
 *      story), start unit 0.
 *   2. For each earlier mission of the story, what its own script gives and takes away (opcodes 35 and 36) and the script flags it sets
 *      (28), run "on paper" by a small walker that follows the script the way the two interpreters do (the hub part from command 0 to the
 *      hub's skip, the map's set-up part, then the blocks the main loop calls). Every gift and removal goes through the same game
 *      functions as the interpreters (roster_init_from_def + monster_set_owned, skill_card_add, start_unit_give, marshal_set_army_slot + marshal_set_unlocked, the formation
 *      clear + roster_set_formation + monster_set_owned). See "The walk" below for which blocks count.
 *   3. Optionally the mission's rewards (the prize money of node record 7 and the three reward skill cards, as opcode 39 pays them).
 *   4. The mission number (game_set_mission), GameData.flags 0 (as a won mission leaves it), the chosen mission's required units deployed
 *      the way the debug menu's WORLD-MAP row does (marshal_set_army_slot in mask order, any required unit the replay did not unlock is unlocked
 *      with start_unit_give like the debug code does), and optionally the levels (level_to_exp + roster_grow / marshal_grow, as the cheats).
 *
 * The request then starts the hub (scene_request_replace(5, 0), as the title's NEW GAME does), which runs the chosen mission's own
 * hub part from command 0 and opens Team Make Up once.
 */
#include "port_mission_select.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <dolphin/dvd.h>

#include <game/battle.h>
#include <game/card_data.h>
#include <game/game.h>
#include <game/map_types.h>
#include <game/save.h>
#include <game/sound_if.h>
#include <game/text.h>
#include <game/fade.h>
#include <game/scene.h>
#include <game/title.h>
#include <game/event.h>
#include <game/hub.h>

#include "file_convert.h"
#include "port_arena_check.h"
#include "port_arenas.h"
#include "port_cheats.h"
#include "port_missions.h"
#include "script_layout.h"

extern const MissionDef* mission_defs[3]; /* card_data.c: the missions of the three stories (the port's copy, port_data_tables.c) */
extern const u8 mission_counts[3];          /* card_data_missions.inc: missions per story */
extern TitleState title_state;           /* title.c: not static under TARGET_PC */

#define CMD_BASE 0x130 /* file offset of command 0 (map_script_offset_to_index: index = (offset - 0x130) / 16) */
#define CMD_SLOTS 0x400
#define TITLE_HERO_SELECT 14 /* TitleState.state of the hero select (the three models, sel[2]) */
#define TITLE_NEW_GAME 18
#define MS_NAMES (22 + PORT_NEW_MISSION_MAX) /* the longest story with every new mission it can have */

static struct {
    int pending;
    int from_cli;
    PortMissionPlan plan;
    int offer_all;
    int jumped;        /* a jump started the hub: watch for its hub part to finish */
    int raise_after_hub; /* the army level to apply then (0 none) */
    int offer_set;     /* the flag was raised by us and must be put back */
    u8 offer_saved;    /* story_clear before we raised it */
    char message[240];
    PortMissionReport report;
    char names[STORY_COUNT][MS_NAMES][80];
    int names_ready[STORY_COUNT]; /* the mission count the names were made for (mods can add missions: port_missions.h), 0 = none */
    int want_map;      /* --start-mission ...,map=1: the request asks for the map straight after the briefing */
    int go_map;        /* a jump with map=1 is on its way: skip the first Team Make Up and start the map from the world map menu */
    int battle_pending; /* --start-battle: a battle on an arena from the title (port_ms_battle_request_text) */
    int battle_arena;
    int battle_time;
    int battle_enemy;
    int battle_active; /* the battle was pushed: its end (back in the debug menu) goes on to the title */
} g;

static void say(const char* fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(g.message, sizeof(g.message), fmt, ap);
    va_end(ap);
}

const char* port_ms_message(void)
{
    return g.message;
}

const PortMissionReport* port_ms_last_report(void)
{
    return &g.report;
}

int port_ms_mission_count(int story)
{
    return story >= 0 && story < STORY_COUNT ? (int)mission_counts[story] : 0;
}

/* ---- the scripts --------------------------------------------------------------------------------------------------------------- */

static void script_name(int story, int mission, char* out, int size)
{
    static const char k_letter[STORY_COUNT] = { 'y', 's', 'j' };

    snprintf(out, (size_t)size, "%c%02d.lsc", k_letter[story], mission + 1);
    port_mission_script_name(story, mission, out, (size_t)size); /* a new mission of a mod has its own file */
}

/* Reads mission script `mission` of `story` from the disc (a mod's replacement included) and converts it to host order, as the game's
 * loader does (dvd_host.c). Returns a malloc block of sizeof(MissionScript) or NULL. */
static MissionScript* load_script(int story, int mission)
{
    char name[40];
    DVDFileInfo fi;
    MissionScript* sc;

    script_name(story, mission, name, sizeof(name));
    if (!DVDOpen(name, &fi)) {
        return NULL;
    }
    if (fi.length != sizeof(MissionScript)) {
        DVDClose(&fi);
        return NULL;
    }
    sc = (MissionScript*)malloc(sizeof(MissionScript) + 32);
    if (sc != NULL && DVDReadPrio(&fi, sc, (s32)sizeof(MissionScript), 0, 2) != (s32)sizeof(MissionScript)) {
        free(sc);
        sc = NULL;
    }
    DVDClose(&fi);
    if (sc != NULL && port_file_convert(name, sc, sizeof(MissionScript), NULL) != PORT_FILE_MISSION_SCRIPT) {
        free(sc);
        sc = NULL;
    }
    return sc;
}

static unsigned W(const ScriptCmd* c, int off)
{
    u16 v;

    memcpy(&v, &c->arg[off - 2], 2); /* host order after the conversion at load */
    return v;
}

static unsigned B(const ScriptCmd* c, int off)
{
    return c->arg[off - 2];
}

static int index_of(unsigned off)
{
    if (off < CMD_BASE || (off - CMD_BASE) % 16 != 0 || (off - CMD_BASE) / 16 >= CMD_SLOTS) {
        return -1;
    }
    return (int)((off - CMD_BASE) / 16);
}

/* ---- message text (the game's own glyphs back to ASCII; the same decoding as the Cheats tab's names) ---------------------------- */

static u16 g_glyph[2][0x5F];
static int g_glyph_ready;

static void message_text(int msg, char* out, int size)
{
    u16 codes[96];
    int n;
    int i;
    int len = 0;

    if (size <= 0) {
        return;
    }
    out[0] = '\0';
    if (!g_glyph_ready) {
        int style;
        int c;

        for (style = 0; style < 2; style++) {
            for (c = 0x20; c < 0x7F; c++) {
                u16 code = 0;

                g_glyph[style][c - 0x20] = text_format_codes(1, &code, style, "%c", c) == 1 ? code : 0xFFFF;
            }
        }
        g_glyph_ready = 1;
    }
    n = text_get_message(96, codes, msg);
    for (i = 0; i < n && len < size - 1; i++) {
        int c;

        for (c = 0; c < 0x5F; c++) {
            if (codes[i] == g_glyph[0][c] || codes[i] == g_glyph[1][c]) {
                out[len++] = (char)(c + 0x20);
                break;
            }
        }
    }
    out[len] = '\0';
}

void port_ms_mission_name(int story, int mission, char* out, int size)
{
    char file[16];

    if (size <= 0) {
        return;
    }
    out[0] = '\0';
    if (mission < 0 || mission >= port_ms_mission_count(story)) {
        return;
    }
    if (g.names_ready[story] != port_ms_mission_count(story)) {
        int m;

        for (m = 0; m < port_ms_mission_count(story) && m < MS_NAMES; m++) {
            MissionScript* sc = load_script(story, m);
            char text[64];

            text[0] = '\0';
            if (sc != NULL) {
                if (sc->win_msg[0] != 0xFFFF) {
                    message_text(sc->win_msg[0], text, sizeof(text));
                }
                free(sc);
            }
            snprintf(file, sizeof(file), "%c%02d%s", "ysj"[story], m + 1, m >= port_missions_retail_count(story) ? " (mod)" : "");
            snprintf(g.names[story][m], sizeof(g.names[story][m]), "%s%s%s", file, text[0] != '\0' ? ": " : "", text);
        }
        g.names_ready[story] = port_ms_mission_count(story);
    }
    snprintf(out, (size_t)size, "%s", mission < MS_NAMES ? g.names[story][mission] : "");
}

static int ms_trace(void)
{
    static int v = -1;

    if (v < 0) {
        const char* e = getenv("PORT_TRACE_MISSIONSEL");

        v = e != NULL && e[0] != '\0' && e[0] != '0';
    }
    return v;
}

/* ---- the walk ------------------------------------------------------------------------------------------------------------------ */

/*
 * A mission's effect on the player's army is the gifts (35) and removals (36) its script makes on the way to its victory. The hub part
 * has no conditions: it runs from command 0 to the skip in mode 2. The map part's set-up runs from there to the goto into the main loop.
 * The main loop (from the map entry, the marker of mode 4, to its skip) is a list of conditions that call blocks. The walk runs every
 * block the loop calls, in the loop's order, with these rules:
 *
 *   - Conditions it can decide are decided as the game would: script flags (52, with the flags 28 sets on the way), marshal unlocked
 *     (58), monster owned (59), a story cleared (63). Everything else (the clock, bases, units, battles) is "the event happens": the
 *     outcome that calls a block is taken; with no call, the walk carries on instead of returning. A battle (32-34) is won.
 *   - A block whose walk ends in "end mission, lost" is left out with everything it gave or took (a lost mission does not change the
 *     army: y07's loss block takes Joey and Mai away again).
 *   - The first block of the loop that ends in "end mission, won" is run last (side events happen before the victory), and only one.
 *   - A gift of a monster that is owned at that point is skipped (the original scripts guard every gift with opcode 59; a repeat would
 *     reset the monster's level).
 */
enum { WALK_DONE = 0, WALK_DONE_ALL, WALK_WIN, WALK_LOSS };

typedef struct Sim {
    u8 flag[16];
    u8 flag_known[16];
    signed char owned[256];  /* -1: GameData's own answer */
    signed char unlocked[MARSHAL_SLOTS];
    const ScriptCmd* fx[512]; /* 35 and 36 in the order met */
    int nfx;
    int steps;
    u16 visits[CMD_SLOTS];
} Sim;

typedef struct Replay {
    const MissionScript* sc;
    int entry;     /* the map entry (marker of mode 4) */
    int loop_end;  /* the main loop's skip */
    u8 flag[16];   /* the committed script flags of this mission */
    u8 flag_known[16];
    PortMissionReport* rep;
    int side_events;  /* 0: monster gifts of side events (blocks that are not the victory) are left out */
    int dry;          /* replay_hub only notes the slots it would unlock (dry_unlock) */
    int dry_unlock;   /* bit n: the hub part leaves formation slot n unlocked (1) / locked (0), where dry_known has the bit */
    int dry_known;
} Replay;

static int sim_owned(const Sim* s, int id)
{
    if (id >= 0 && id < 256 && s->owned[id] >= 0) {
        return s->owned[id];
    }
    return monster_is_owned(SIDE_PLAYER, id) != 0;
}

static int sim_unlocked(const Sim* s, int slot)
{
    if (slot >= 0 && slot < MARSHAL_SLOTS && s->unlocked[slot] >= 0) {
        return s->unlocked[slot];
    }
    return marshal_is_unlocked(SIDE_PLAYER, slot) != 0;
}

/* The two targets of a branch command: [0] when it holds (a battle: when it is won), [1] otherwise. 0 = next, 0xFFFF = return. */
static int branch_targets(const ScriptCmd* c, unsigned t[2])
{
    const PortScriptOp* op = port_script_op(c->op);
    int k;
    int n = 0;

    if (op == NULL) {
        return 0;
    }
    for (k = 0; k < op->nfields && n < 2; k++) {
        if (op->fields[k].sem == SEM_BRANCH) {
            t[n++] = W(c, op->fields[k].off);
        }
    }
    if (n != 2) {
        return 0;
    }
    if (c->op == 63) { /* its first target is the "no" one (game-engine.md 3.3) */
        unsigned x = t[0];

        t[0] = t[1];
        t[1] = x;
    }
    return 1;
}

/* 1 holds, 0 does not, -1 not decidable on paper. */
static int sim_cond(const ScriptCmd* c, const Sim* s)
{
    switch (c->op) {
    case 52:
        return B(c, 2) < 16 && s->flag_known[B(c, 2)] ? s->flag[B(c, 2)] == B(c, 3) : -1;
    case 58:
        return sim_unlocked(s, (int)B(c, 2));
    case 59:
        return sim_owned(s, (int)W(c, 2));
    case 63:
        return game_get_story_clear() != 0;
    default:
        return -1;
    }
}

static int is_call(unsigned t)
{
    return t != 0 && t != 0xFFFF;
}

static void sim_effect(Sim* s, const ScriptCmd* c)
{
    if (s->nfx < (int)(sizeof(s->fx) / sizeof(s->fx[0]))) {
        s->fx[s->nfx++] = c;
    }
    if (c->op == 35) {
        unsigned id = W(c, 2);

        if (B(c, 4) == 0 && id < 256) {
            s->owned[id] = 1;
        } else if (B(c, 4) == 2 && id < MARSHAL_SLOTS) {
            s->unlocked[id] = 1;
        }
    } else if (c->op == 36) {
        if (B(c, 2) == 0) {
            if (B(c, 3) < MARSHAL_SLOTS) {
                s->unlocked[B(c, 3)] = 0;
            }
        } else {
            s->owned[B(c, 3)] = 0;
        }
    } else if (c->op == 42 && B(c, 4) < MARSHAL_SLOTS) {
        s->unlocked[B(c, 4)] = 1; /* a player unit taken from a formation: start_unit_give of that formation first */
    }
}

static int walk(Replay* r, Sim* s, int pc, int depth);

/* Follows target `t` of a branch at `pc`: a call runs the block and comes back to pc + 1. Returns a WALK_* or -1 to carry on at *next. */
static int follow(Replay* r, Sim* s, int pc, unsigned t, int depth, int* next)
{
    int res;

    if (t == 0) {
        *next = pc + 1;
        return -1;
    }
    if (t == 0xFFFF) {
        return WALK_DONE;
    }
    if (index_of(t) < 0) {
        return WALK_DONE;
    }
    res = walk(r, s, index_of(t), depth + 1);
    if (res != WALK_DONE) {
        return res; /* a win, a loss, or a return to the main loop (31) */
    }
    *next = pc + 1;
    return -1;
}

static int walk(Replay* r, Sim* s, int pc, int depth)
{
    const MissionScript* sc = r->sc;

    if (depth > 8) {
        return WALK_DONE;
    }
    for (;;) {
        const ScriptCmd* c;
        const PortScriptOp* op;
        unsigned t[2];
        int next;
        int res;

        if (pc < 0 || pc >= CMD_SLOTS || ++s->steps > 20000 || ++s->visits[pc] > 4) {
            return WALK_DONE;
        }
        c = &sc->cmd[pc];
        if (c->kind == PORT_SCRIPT_KIND_MARKER) {
            pc++;
            continue;
        }
        if (c->kind != 0) {
            return WALK_DONE; /* a skip ends a section */
        }
        switch (c->op) {
        case 0:
            return WALK_DONE; /* an empty record: the interpreter waits there for ever */
        case 39:
            return B(c, 2) != 0 ? WALK_WIN : WALK_LOSS;
        case 30:
            return WALK_DONE;
        case 31:
            return WALK_DONE_ALL;
        case 27: {
            int to = index_of(W(c, 2));

            if (to < 0 || (to >= r->entry && to <= r->loop_end)) {
                return WALK_DONE_ALL; /* back to the main loop */
            }
            pc = to;
            continue;
        }
        case 18: /* a random flag */
            if (B(c, 2) < 16) {
                s->flag_known[B(c, 2)] = 0;
            }
            pc++;
            continue;
        case 28:
            if (B(c, 2) < 16) {
                s->flag[B(c, 2)] = (u8)B(c, 3);
                s->flag_known[B(c, 2)] = 1;
            }
            pc++;
            continue;
        case 35:
        case 36:
            sim_effect(s, c);
            pc++;
            continue;
        case 42: /* a player unit from a formation: the map interpreter unlocks that start unit first (start_unit_give) */
            sim_effect(s, c);
            pc++;
            continue;
        case 32: /* the engagements: the battle is won, its first target runs */
        case 33:
        case 34:
            if (!branch_targets(c, t)) {
                return WALK_DONE;
            }
            res = follow(r, s, pc, t[0], depth, &next);
            if (res >= 0) {
                return res;
            }
            pc = next;
            continue;
        default:
            break;
        }
        op = port_script_op(c->op);
        if (op == NULL) {
            if (c->op >= 15 && c->op <= 17) {
                pc++;
                continue;
            }
            return WALK_DONE; /* an opcode the interpreter does not know: it waits there */
        }
        if (c->op >= 48 && c->op <= 63 && branch_targets(c, t)) {
            int v = sim_cond(c, s);
            unsigned target;

            if (v >= 0) {
                target = t[v ? 0 : 1];
            } else if (is_call(t[0])) {
                target = t[0];
            } else if (is_call(t[1])) {
                target = t[1];
            } else {
                target = 0; /* neither calls: carry on rather than return */
            }
            res = follow(r, s, pc, target, depth, &next);
            if (res >= 0) {
                return res;
            }
            pc = next;
            continue;
        }
        pc += 1 + op->extra_cmds;
    }
}

static void sim_start(const Replay* r, Sim* s)
{
    memset(s, 0, sizeof(*s));
    memcpy(s->flag, r->flag, 16);
    memcpy(s->flag_known, r->flag_known, 16);
    memset(s->owned, -1, sizeof(s->owned));
    memset(s->unlocked, -1, sizeof(s->unlocked));
}

/* Applies one gift or removal through the game's functions, as hub_script_step / map_script_step do (cases 35 and 36). */
static void apply_effect(const ScriptCmd* c, PortMissionReport* rep)
{
    if (c->op == 42) {
        start_unit_give((int)B(c, 4)); /* map_script_step case 42: the formation is set up from the player's start unit (and unlocked) */
        rep->gifts++;
        return;
    }
    if (c->op == 35) {
        unsigned id = W(c, 2);

        switch (B(c, 4)) {
        case 0:
            if (monster_is_owned(SIDE_PLAYER, (int)id)) {
                return; /* owned already: the originals never give it twice (opcode 59 guards) */
            }
            roster_init_from_def((int)B(c, 5), monster_def_get((int)id), roster_get(SIDE_PLAYER, (int)id));
            monster_set_owned(SIDE_PLAYER, (int)id, 1);
            break;
        case 1:
            skill_card_add((int)id);
            break;
        default:
            start_unit_give((int)id);
            break;
        }
        rep->gifts++;
        return;
    }
    if (B(c, 2) == 0) {
        marshal_set_army_slot(SIDE_PLAYER, (int)B(c, 3), 8);
        marshal_set_unlocked(SIDE_PLAYER, (int)B(c, 3), 0);
    } else {
        int i;
        int mon = MON_SCRIPT_ID(c, 3, (int)B(c, 3)); /* the script escape for ids past a byte (card.h) */

        for (i = 0; i < MARSHAL_SLOTS; i++) {
            Formation* f = formation_get(SIDE_PLAYER, i);
            int k;

            for (k = 0; f != NULL && k < ARMY_MONSTERS; k++) {
                if (f->monster[k] == mon) {
                    f->monster[k] = MONSTER_NONE;
                }
            }
        }
        roster_set_formation(SIDE_PLAYER, mon, 10);
        monster_set_owned(SIDE_PLAYER, mon, 0);
    }
    rep->removals++;
}

static int is_monster_gift(const ScriptCmd* c)
{
    return c->op == 35 && B(c, 4) == 0;
}

/* `side`: the walk is a side event (not the hub part, the set-up or the victory). */
static void commit(Replay* r, const Sim* s, int side)
{
    int i;

    for (i = 0; i < s->nfx; i++) {
        if (side && !r->side_events && is_monster_gift(s->fx[i])) {
            r->rep->skipped_side++;
            continue;
        }
        apply_effect(s->fx[i], r->rep);
    }
    memcpy(r->flag, s->flag, 16);
    memcpy(r->flag_known, s->flag_known, 16);
}

/* The hub part: from command 0, markers set the mode while it is below 4, the skip in mode 2 ends it (hub_script_step). Returns the
 * index after that skip, or -1. Its gifts happen in order and at once (the hub has no conditions). */
static int replay_hub(Replay* r)
{
    const MissionScript* sc = r->sc;
    int pc = 0;
    int mode = 0;
    int steps;

    for (steps = 0; steps < 4096 && pc >= 0 && pc < CMD_SLOTS; steps++) {
        const ScriptCmd* c = &sc->cmd[pc];
        const PortScriptOp* op;

        if (c->kind == PORT_SCRIPT_KIND_MARKER) {
            unsigned m = W(c, PORT_SCRIPT_MARKER_MODE_OFF);

            if (mode < 4) {
                mode = (int)m;
            }
            pc++;
            continue;
        }
        if (c->kind != 0) {
            if (mode == 2) {
                return pc + 1;
            }
            pc++;
            continue;
        }
        switch (c->op) {
        case 27:
            pc = index_of(W(c, 2));
            continue;
        case 28:
            if (B(c, 2) < 16) {
                r->flag[B(c, 2)] = (u8)B(c, 3);
                r->flag_known[B(c, 2)] = 1;
            }
            break;
        case 35:
        case 36:
            if (!r->dry) {
                apply_effect(c, r->rep);
            } else if (c->op == 35 && B(c, 4) == 2 && W(c, 2) < MARSHAL_SLOTS) {
                r->dry_unlock |= 1 << W(c, 2);
                r->dry_known |= 1 << W(c, 2);
            } else if (c->op == 36 && B(c, 2) == 0 && B(c, 3) < MARSHAL_SLOTS) {
                r->dry_unlock &= ~(1 << B(c, 3));
                r->dry_known |= 1 << B(c, 3);
            }
            break;
        case 0:
            return -1;
        default:
            break;
        }
        op = port_script_op(c->op);
        pc += 1 + (op != NULL ? op->extra_cmds : 0);
    }
    return -1;
}

/* One earlier mission: its hub part, its map set-up, its main loop's blocks, its victory. */
static void replay_mission(int story, int mission, const PortMissionPlan* plan, unsigned* gold, PortMissionReport* rep)
{
    MissionScript* sc = load_script(story, mission);
    Replay r;
    Sim* s;
    int setup;
    int i;
    int win_target = -1;

    if (sc == NULL) {
        return;
    }
    s = (Sim*)malloc(sizeof(Sim));
    if (s == NULL) {
        free(sc);
        return;
    }
    memset(&r, 0, sizeof(r));
    memset(r.flag_known, 1, sizeof(r.flag_known));
    r.sc = sc;
    r.rep = rep;
    r.side_events = plan->side_events;
    r.entry = index_of(sc->start_cmd);
    r.loop_end = r.entry;
    if (r.entry >= 0) {
        for (i = r.entry + 1; i < CMD_SLOTS; i++) {
            if (sc->cmd[i].kind == PORT_SCRIPT_KIND_SKIP) {
                break;
            }
        }
        r.loop_end = i < CMD_SLOTS ? i : CMD_SLOTS - 1;
    }
    setup = replay_hub(&r);
    if (r.entry >= 0) {
        int res;
        int pass;

        if (setup >= 0 && setup < r.entry) {
            sim_start(&r, s);
            res = walk(&r, s, setup, 0);
            if (res != WALK_LOSS) {
                commit(&r, s, 0);
            }
        }
        /* pass 0: the side events, in the loop's order; pass 1: the first block that now ends in a victory (Y13's closing block wins only
         * when an earlier event, Mai's team meeting Joey, set flag 1 to 2) */
        for (pass = 0; pass < 2 && win_target < 0; pass++) {
            for (i = r.entry + 1; i < r.loop_end && win_target < 0; i++) {
                const ScriptCmd* c = &sc->cmd[i];
                const PortScriptOp* op;
                unsigned t[2];
                int k;

                if (c->kind != 0) {
                    continue;
                }
                op = port_script_op(c->op);
                if (op == NULL) {
                    continue;
                }
                if (branch_targets(c, t)) {
                    for (k = 0; k < 2 && win_target < 0; k++) {
                        int v;

                        if (!is_call(t[k]) || index_of(t[k]) < 0) {
                            continue;
                        }
                        sim_start(&r, s);
                        v = c->op >= 48 && c->op <= 63 ? sim_cond(c, s) : -1;
                        if (v >= 0 && v != (k == 0)) {
                            continue; /* decided: this outcome does not happen */
                        }
                        res = walk(&r, s, index_of(t[k]), 1);
                        if (ms_trace()) {
                            static const char* const k_res[4] = { "done", "done", "WIN", "LOSS" };

                            printf("[missionsel] %c%02d pass %d loop cmd %d op %d -> block %d: %s, %d effect(s)\n", "ysj"[story], mission + 1, pass, i,
                                   c->op, index_of(t[k]), k_res[res], s->nfx);
                        }
                        if (pass == 0) {
                            if (res == WALK_LOSS) {
                                rep->loss_blocks++;
                            } else if (res != WALK_WIN) {
                                commit(&r, s, 1);
                            }
                        } else if (res == WALK_WIN) {
                            win_target = index_of(t[k]);
                        }
                    }
                }
                i += op->extra_cmds;
            }
        }
        if (win_target >= 0) {
            sim_start(&r, s);
            if (walk(&r, s, win_target, 1) == WALK_WIN) {
                commit(&r, s, 0);
            }
        } else {
            rep->no_win++;
        }
    }
    if (plan->rewards) {
        *gold += (unsigned)sc->node[7].clear_gold10 * 10u; /* opcode 39: node record 7's clear gold x 10 (minus the army's rating, not known here) */
        for (i = 0; i < 3; i++) {
            if (sc->reward_cards[i] != 0xFF) {
                skill_card_add(sc->reward_cards[i]);
            }
        }
    }
    rep->missions_replayed++;
    free(s);
    free(sc);
}

/* The formation slots that mission `mission`'s own hub part unlocks (bit set) or locks (bit clear), for the bits in *known. */
static int hub_part_unlocks(int story, int mission, int* known)
{
    MissionScript* sc = load_script(story, mission);
    Replay r;

    *known = 0;
    if (sc == NULL) {
        return 0;
    }
    memset(&r, 0, sizeof(r));
    r.sc = sc;
    r.dry = 1;
    replay_hub(&r);
    free(sc);
    *known = r.dry_known;
    return r.dry_unlock;
}

/* ---- levels -------------------------------------------------------------------------------------------------------------------- */

int port_ms_auto_level(int story, int mission, int cleared)
{
    const MissionDef* md;
    int bonus = 0;
    int sum = 0;
    int n = 0;
    int i;
    int k;

    if (mission < 0 || mission >= port_ms_mission_count(story)) {
        return 1;
    }
    for (i = 0; i < STORY_COUNT; i++) {
        bonus += (cleared >> i) & 1;
    }
    bonus *= 30; /* mission_setup_enemy: +30 levels per cleared story */
    md = &mission_defs[story][mission];
    for (i = 0; i < ARMY_SLOTS; i++) {
        const UnitSetup* u = &md->enemy[i];

        if (u->marshal >= MARSHAL_COUNT) {
            continue;
        }
        for (k = 0; k < ARMY_MONSTERS; k++) {
            if (u->monster[k].id == 0xFF) {
                continue;
            }
            sum += u->monster[k].exp + bonus;
            n++;
        }
    }
    if (n == 0) {
        return 1;
    }
    sum = (sum + n / 2) / n;
    return sum < 1 ? 1 : (sum > MAX_LEVEL ? MAX_LEVEL : sum);
}

static int owned_or_in_team(int id)
{
    int i;
    int k;

    if (monster_is_owned(SIDE_PLAYER, id)) {
        return 1;
    }
    for (i = 0; i < MARSHAL_SLOTS; i++) {
        const Formation* f = formation_get(SIDE_PLAYER, i);

        if (f == NULL || f->marshal >= MARSHAL_COUNT || !marshal_is_unlocked(SIDE_PLAYER, i)) {
            continue;
        }
        for (k = 0; k < ARMY_MONSTERS; k++) {
            if (f->monster[k] == id) {
                return 1;
            }
        }
    }
    return 0;
}

static void raise_levels(int level)
{
    int i;

    MON_FOR_ROSTER(i) {
        MonsterRoster* r;
        const MonsterDef* def;

        if (!owned_or_in_team(i)) {
            continue;
        }
        r = roster_get(SIDE_PLAYER, i);
        def = monster_def_get(i);
        if (r != NULL && def != NULL && exp_to_level(r->exp) < level) {
            roster_grow(level_to_exp(level), def, r); /* the game's level-up: the stat growth of every level gained */
        }
    }
    for (i = 0; i < MARSHAL_SLOTS; i++) {
        const Formation* f = formation_get(SIDE_PLAYER, i);
        const MarshalDef* def;
        MarshalRec* rec;

        if (f == NULL || (def = marshal_def_get(f->marshal)) == NULL || !marshal_is_unlocked(SIDE_PLAYER, i)) {
            continue;
        }
        rec = marshal_rec_get(SIDE_PLAYER, i);
        if (rec != NULL && exp_to_level(rec->exp) < level) {
            marshal_grow(level_to_exp(level), def, rec);
        }
    }
}

/* ---- the builder --------------------------------------------------------------------------------------------------------------- */

static int natural_cleared(int story)
{
    return story == 2 ? (STORY_CLEAR_YUGI | STORY_CLEAR_SETO) : 0; /* the title offers Joey only with both (title.c) */
}

int port_ms_build(const PortMissionPlan* plan, PortMissionReport* out)
{
    PortMissionReport rep;
    int story = plan->story;
    int mission = plan->mission;
    int cleared = plan->cleared == PORT_MS_CLEARED_AUTO ? natural_cleared(story) : (plan->cleared & 7);
    unsigned gold;
    u16 mask;
    int hub;
    int hub_known;
    int found = 0;
    int i;
    int m;

    memset(&rep, 0, sizeof(rep));
    if (story < 0 || story >= STORY_COUNT || mission < 0 || mission >= port_ms_mission_count(story)) {
        say("No such mission.");
        if (out != NULL) {
            *out = rep;
        }
        return 0;
    }
    /* 1. a new game of that story, the title's way */
    game_data_init();
    if (cleared == 0) {
        game_set_story(story);
    } else {
        game_set_story_clear((u8)cleared);
        game_set_story(story);
        game_next_hero_setup();
    }
    start_unit_give(0);
    gold = (unsigned)game_get_gold();

    /* 2, 3. the earlier missions */
    for (m = 0; m < mission; m++) {
        game_set_mission(m);
        replay_mission(story, m, plan, &gold, &rep);
    }
    if (mission > 0 && rep.missions_replayed != mission) {
        say("Could not read the mission scripts from the disc (%d of %d).", rep.missions_replayed, mission);
    }

    /* 4. the chosen mission */
    game_set_mission(mission);
    game_set_flags(0);
    game_set_gold((s32)gold);
    mask = mission_get_required_mask();
    hub = hub_part_unlocks(story, mission, &hub_known);
    for (i = 0; i < MARSHAL_SLOTS; i++) {
        marshal_set_army_slot(SIDE_PLAYER, i, 8);
    }
    for (i = 0; i < MARSHAL_SLOTS; i++) {
        int after_hub;

        if (!(mask & (1 << i))) {
            continue;
        }
        after_hub = (hub_known & (1 << i)) ? (hub >> i) & 1 : marshal_is_unlocked(SIDE_PLAYER, i) != 0;
        if (!after_hub) {
            /* required, but neither the replay nor the mission's own hub part unlocks it: the debug menu's way (start_unit_give) */
            if (!start_unit_give(i)) {
                continue;
            }
            rep.forced_units++;
        }
        if (marshal_is_unlocked(SIDE_PLAYER, i)) {
            marshal_set_army_slot(SIDE_PLAYER, i, found++);
        }
    }
    rep.deployed = found;
    if (plan->level != PORT_MS_LEVEL_KEEP) {
        int level = plan->level == PORT_MS_LEVEL_AUTO ? port_ms_auto_level(story, mission, cleared) : plan->level;

        level = level < 1 ? 1 : (level > MAX_LEVEL ? MAX_LEVEL : level);
        raise_levels(level);
        rep.level = level;
    }
    skill_cards_sort(); /* the skill cards sorted, as the new-game set-ups leave them */

    MON_FOR_ROSTER(i) {
        rep.owned += monster_is_owned(SIDE_PLAYER, i) != 0;
    }
    for (i = 0; i < MARSHAL_SLOTS; i++) {
        rep.marshals += marshal_is_unlocked(SIDE_PLAYER, i) != 0;
    }
    rep.gold = (unsigned)game_get_gold();
    rep.cards = skill_card_count();
    rep.cleared = game_get_story_clear();
    rep.ok = 1;
    if (out != NULL) {
        *out = rep;
    }
    return 1;
}

/* ---- the request --------------------------------------------------------------------------------------------------------------- */

static int title_idle(void)
{
    const TitleState* t = &title_state;

    if (t->movie_playing) {
        return 0;
    }
    switch (t->state) {
    case 3:  /* the logo */
    case 4:  /* the main menu */
    case 5:  /* NEW GAME: STORY / CHALLENGE */
    case 13: /* the challenge list */
    case TITLE_HERO_SELECT:
        return 1;
    default:
        return 0;
    }
}

const char* port_ms_unavailable(void)
{
    if (g_sys.cur_scene == SCENE_TRANSITION) {
        return "The game is changing scene: wait a moment.";
    }
    if (sys_paused_get() != 0 || g_sys.save_busy != 0) {
        return "Not while the game is paused or a memory card screen is open.";
    }
    if (fade_frames_left(0) >= 0) {
        return "Wait until the fade is over.";
    }
    if (evt_is_running() != 0) {
        return "Wait until the cut-scene is over.";
    }
    switch (g_sys.cur_scene) {
    case SCENE_TITLE:
        return title_idle() ? NULL : "Wait for the title screen or its menus (not the movie or a memory card screen).";
    case SCENE_HUB: {
        const HubScript* hs = hub_get_script();

        /* GameData.flags bit 8: the hub part reached its skip (it opens Team Make Up once); the menu runs in hub mode 0 */
        if (g_hub.mode != 0 || hs->mode != 2 || (game_get_flags() & 8) == 0) {
            return "Wait until the world map menu is up (the briefing and Team Make Up are over).";
        }
        return NULL;
    }
    default:
        return "Only on the title screen or the world map menu between missions.";
    }
}

int port_ms_request(const PortMissionPlan* plan, int from_cli)
{
    if (!from_cli && !port_cheats_enabled()) {
        say("Cheats are off: turn on \"Enable cheats\" first.");
        return 0;
    }
    if (plan->story < 0 || plan->story >= STORY_COUNT || plan->mission < 0 || plan->mission >= port_ms_mission_count(plan->story)) {
        say("No such mission.");
        return 0;
    }
    g.plan = *plan;
    g.from_cli = from_cli;
    g.pending = 1;
    g.want_map = 0; /* --start-mission's map=1 sets it after this */
    say("Mission %c%02d queued: it starts as soon as the title or the world map menu is idle.", "ysj"[plan->story], plan->mission + 1);
    return 1;
}

int port_ms_pending(void)
{
    return g.pending;
}

void port_ms_cancel(void)
{
    g.pending = 0;
    g.battle_pending = 0;
    say("Mission select cancelled.");
}

int port_ms_request_text(const char* spec, char* err, int errlen)
{
    PortMissionPlan p;
    char buf[160];
    char* opt;
    char* tok;
    int story = -1;
    int mission = -1;
    int map = 0;

    p.cleared = PORT_MS_CLEARED_AUTO;
    p.rewards = 1;
    p.level = PORT_MS_LEVEL_AUTO;
    p.side_events = 1;
    snprintf(buf, sizeof(buf), "%s", spec);
    opt = strchr(buf, ',');
    if (opt != NULL) {
        *opt++ = '\0';
    }
    if ((buf[0] == 'y' || buf[0] == 'Y' || buf[0] == 's' || buf[0] == 'S' || buf[0] == 'j' || buf[0] == 'J') && buf[1] >= '0' && buf[1] <= '9') {
        story = (buf[0] == 'y' || buf[0] == 'Y') ? 0 : (buf[0] == 's' || buf[0] == 'S') ? 1 : 2;
        mission = atoi(buf + 1) - 1;
    } else if (strchr(buf, ':') != NULL) {
        story = atoi(buf) - 1;
        mission = atoi(strchr(buf, ':') + 1) - 1;
    }
    if (story < 0 || story >= STORY_COUNT || mission < 0 || mission >= port_ms_mission_count(story)) {
        snprintf(err, (size_t)errlen, "--start-mission: '%s' is not a mission (y01..y%02d, s01..s%02d, j01..j%02d, or STORY:N with STORY 1..3)", spec,
                 port_ms_mission_count(0), port_ms_mission_count(1), port_ms_mission_count(2));
        return 0;
    }
    p.story = story;
    p.mission = mission;
    for (tok = opt != NULL ? strtok(opt, ",") : NULL; tok != NULL; tok = strtok(NULL, ",")) {
        if (strncmp(tok, "levels=", 7) == 0) {
            p.level = strcmp(tok + 7, "auto") == 0 ? PORT_MS_LEVEL_AUTO : strcmp(tok + 7, "keep") == 0 ? PORT_MS_LEVEL_KEEP : atoi(tok + 7);
        } else if (strncmp(tok, "rewards=", 8) == 0) {
            p.rewards = atoi(tok + 8) != 0;
        } else if (strncmp(tok, "cleared=", 8) == 0) {
            p.cleared = atoi(tok + 8) & 7;
        } else if (strncmp(tok, "side=", 5) == 0) {
            p.side_events = atoi(tok + 5) != 0;
        } else if (strcmp(tok, "map=1") == 0 || strcmp(tok, "map=0") == 0) {
            map = tok[4] == '1';
        } else {
            snprintf(err, (size_t)errlen, "--start-mission: unknown option '%s' (levels=auto|keep|N, rewards=0|1, cleared=0..7, side=0|1, map=0|1)",
                     tok);
            return 0;
        }
    }
    if (!port_ms_request(&p, 1)) {
        snprintf(err, (size_t)errlen, "--start-mission: %s", g.message);
        return 0;
    }
    g.want_map = map;
    return 1;
}

/* map=1: the state a save made at the chosen mission's world map menu holds. The mission's own hub part (the briefing) is run on paper
 * as for the earlier missions (its gifts and removals, in order), the mission's units are deployed again with what it unlocked, and
 * GameData flags 2 (the hub part is over) and 8 (Team Make Up was opened) are set: the hub then starts the script at its menu part
 * (hub_on_script_loaded's loaded-save path, entry_a in mode 2), with no briefing and no Team Make Up, and go_map_frame starts the map.
 * The briefing's script flags (opcode 28) are not kept, as a loaded save does not keep them (they live in the hub's script state). */
static void skip_briefing(PortMissionReport* rep)
{
    MissionScript* sc = load_script(g.plan.story, g.plan.mission);
    u16 mask = mission_get_required_mask();
    int found = 0;
    int i;

    if (sc != NULL) {
        Replay r;

        memset(&r, 0, sizeof(r));
        memset(r.flag_known, 1, sizeof(r.flag_known));
        r.sc = sc;
        r.rep = rep;
        r.side_events = 1;
        replay_hub(&r);
        free(sc);
    }
    for (i = 0; i < MARSHAL_SLOTS; i++) {
        marshal_set_army_slot(SIDE_PLAYER, i, 8);
    }
    for (i = 0; i < MARSHAL_SLOTS; i++) {
        if ((mask & (1 << i)) && marshal_is_unlocked(SIDE_PLAYER, i)) {
            marshal_set_army_slot(SIDE_PLAYER, i, found++);
        }
    }
    rep->deployed = found;
    game_set_flags(2 | 8);
}

static void run_request(void)
{
    int from_title = g_sys.cur_scene == SCENE_TITLE;
    PortMissionReport rep;

    g.pending = 0;
    if (from_title && g.offer_set) {
        game_set_story_clear(g.offer_saved); /* the hero select's raised flag never outlives it */
        g.offer_set = 0;
    }
    if (!port_ms_build(&g.plan, &rep)) {
        g.report = rep;
        return;
    }
    if (g.want_map) {
        skip_briefing(&rep);
    }
    g.report = rep;
    if (from_title) {
        dbg_overlay_set(0);
    }
    scene_request_replace(SCENE_HUB, 0); /* as the title's NEW GAME: the hub runs the mission's own start */
    snd_play(BGM_FADE_TRACK);
    g.raise_after_hub = rep.level; /* the monsters the mission's own hub part gives are raised too, once it is done */
    g.jumped = 1;
    g.go_map = g.want_map;
    g.want_map = 0;
    say("Mission %c%02d: %d earlier mission(s) replayed, %d monsters, %d marshals, %u gold, %d skill cards%s.", "ysj"[g.plan.story],
        g.plan.mission + 1, rep.missions_replayed, rep.owned, rep.marshals, rep.gold, rep.cards, rep.level > 0 ? ", army raised" : "");
    printf("[missionsel] %c%02d replayed=%d gifts=%d removals=%d loss_blocks=%d no_win=%d forced=%d owned=%d marshals=%d deployed=%d gold=%u cards=%d "
           "level=%d cleared=%d\n",
           "ysj"[g.plan.story], g.plan.mission + 1, rep.missions_replayed, rep.gifts, rep.removals, rep.loss_blocks, rep.no_win, rep.forced_units,
           rep.owned, rep.marshals, rep.deployed, rep.gold, rep.cards, rep.level, rep.cleared);
}

/* ---- map=1: from the briefing straight to the map ------------------------------------------------------------------------------ */

/* hub.c's hub_army_ready (static there): every deployed unit with a marshal has at least one monster, the condition under which the
 * world map menu's START starts the mission. */
static int army_ready(void)
{
    int i;

    for (i = 0; i < ARMY_SLOTS; i++) {
        ArmySlot* a = army_slot_get(SIDE_PLAYER, i);
        Formation* f;

        if (a == NULL) {
            continue;
        }
        f = formation_get(a->id >> 4, a->id & 0xF);
        if (f != NULL && f->marshal < MARSHAL_COUNT && a->monster[0].id == MONSTER_NONE && a->monster[1].id == MONSTER_NONE &&
            a->monster[2].id == MONSTER_NONE) {
            return 0;
        }
    }
    return 1;
}

/* After a jump with map=1: the hub part's skip record opens Team Make Up once (HUBFLAG_OPEN_CARDS with GameData flag 8); the request
 * already deployed the mission's units, so that first opening is dropped, and as soon as the world map menu takes input (hub mode 0,
 * flag 2 set, the 0x80 input guard over) the mission starts the way the menu's START does it (hub_update_menu: the army check, sound
 * 0x9002, HUBFLAG_START_MISSION; hub_update then deploys the armies and pushes the map). */
static void go_map_frame(void)
{
    u32 flags;

    if (!g.go_map) {
        return;
    }
    if (g_sys.cur_scene != SCENE_HUB) {
        if (g_sys.cur_scene != SCENE_TRANSITION && g_sys.cur_scene != SCENE_TITLE) {
            g.go_map = 0; /* left some other way (Team Make Up after all, the title) */
        }
        return;
    }
    flags = (u32)game_get_flags();
    if ((g_hub.flags & HUBFLAG_OPEN_CARDS) && (flags & 8) && hub_get_script()->mode == 2) {
        g_hub.flags &= ~HUBFLAG_OPEN_CARDS;
        printf("[missionsel] map=1: the first Team Make Up skipped (the mission's units are deployed)\n");
    }
    if (g_hub.mode != 0 || hub_get_script()->mode != 2 || !(flags & 8) || !(flags & 2) || (flags & 0x80) || fade_frames_left(0) >= 0 ||
        evt_is_running() != 0 || sys_paused_get() != 0) {
        return;
    }
    g.go_map = 0;
    if (!army_ready()) {
        g_hub.flags |= HUBFLAG_OPEN_CARDS; /* a unit without monsters: Team Make Up after all, as the menu would say */
        say("map=1: a deployed unit has no monsters: Team Make Up opens instead of the map.");
        printf("[missionsel] map=1: a deployed unit has no monsters, Team Make Up opens\n");
        return;
    }
    snd_play(SE_DECIDE);
    g_hub.flags |= HUBFLAG_START_MISSION;
    printf("[missionsel] map=1: the mission's map starts (stage %d)\n", (int)mission_get_stage());
}

/* ---- --start-battle: a battle on one arena ------------------------------------------------------------------------------------- */

static int parse_mission_letter(const char* v, int* story, int* mission)
{
    *story = (v[0] == 'y' || v[0] == 'Y') ? 0 : (v[0] == 's' || v[0] == 'S') ? 1 : (v[0] == 'j' || v[0] == 'J') ? 2 : -1;
    if (*story < 0 || v[1] < '0' || v[1] > '9') {
        return 0;
    }
    *mission = atoi(v + 1) - 1;
    return *mission >= 0 && *mission < port_ms_mission_count(*story);
}

int port_ms_battle_request_text(const char* spec, char* err, int errlen)
{
    PortMissionPlan p;
    char buf[160];
    char why[200];
    char* opt;
    char* tok;
    char* end;
    long arena;
    int time = 0;
    int enemy = 0;

    p.story = 0;
    p.mission = 0;
    p.cleared = PORT_MS_CLEARED_AUTO;
    p.rewards = 1;
    p.level = PORT_MS_LEVEL_AUTO;
    p.side_events = 1;
    snprintf(buf, sizeof(buf), "%s", spec);
    opt = strchr(buf, ',');
    if (opt != NULL) {
        *opt++ = '\0';
    }
    arena = strtol(buf, &end, 10);
    if (buf[0] == '\0' || *end != '\0' || arena < 0 || arena >= PORT_ARENA_IDS) {
        snprintf(err, (size_t)errlen, "--start-battle: '%s' is not an arena number (0..%d)", buf, PORT_ARENA_IDS - 1);
        return 0;
    }
    if (!port_arena_usable((int)arena, why, sizeof(why))) {
        snprintf(err, (size_t)errlen, "--start-battle: arena %ld cannot hold a battle: %s", arena, why);
        return 0;
    }
    for (tok = opt != NULL ? strtok(opt, ",") : NULL; tok != NULL; tok = strtok(NULL, ",")) {
        if (strncmp(tok, "time=", 5) == 0) {
            const char* v = tok + 5;

            time = strcmp(v, "day") == 0       ? 0
                   : strcmp(v, "evening") == 0 ? 1
                   : strcmp(v, "night") == 0   ? 2
                   : (v[0] >= '0' && v[0] <= '2' && v[1] == '\0') ? v[0] - '0'
                                                                   : -1;
            if (time < 0) {
                snprintf(err, (size_t)errlen, "--start-battle: time '%s' is not day, evening, night or 0..2", v);
                return 0;
            }
        } else if (strncmp(tok, "mission=", 8) == 0) {
            if (!parse_mission_letter(tok + 8, &p.story, &p.mission)) {
                snprintf(err, (size_t)errlen, "--start-battle: '%s' is not a mission (y01..y%02d, s01..s%02d, j01..j%02d)", tok + 8,
                         port_ms_mission_count(0), port_ms_mission_count(1), port_ms_mission_count(2));
                return 0;
            }
        } else if (strncmp(tok, "levels=", 7) == 0) {
            p.level = strcmp(tok + 7, "auto") == 0 ? PORT_MS_LEVEL_AUTO : strcmp(tok + 7, "keep") == 0 ? PORT_MS_LEVEL_KEEP : atoi(tok + 7);
        } else if (strncmp(tok, "enemy=", 6) == 0 && tok[6] >= '0' && tok[6] <= '7' && tok[7] == '\0') {
            enemy = tok[6] - '0';
        } else {
            snprintf(err, (size_t)errlen,
                     "--start-battle: unknown option '%s' (time=day|evening|night, mission=<m>, levels=auto|keep|N, enemy=0..7)", tok);
            return 0;
        }
    }
    g.plan = p;
    g.from_cli = 1;
    g.battle_pending = 1;
    g.battle_arena = (int)arena;
    g.battle_time = time;
    g.battle_enemy = enemy;
    say("Battle on arena %d queued: it starts as soon as the title is idle.", g.battle_arena);
    return 1;
}

int port_ms_battle_pending(void)
{
    return g.battle_pending;
}

/* The state of the plan's mission (port_ms_build: its start units, the earlier missions' gifts, the army level), its armies set up the
 * way the hub does before the map (mission_setup_player, mission_setup_enemy), then the battle the debug menu's BATTLE row starts:
 * debug_var[3] the arena, debug_var[7] the time of day, scene 3 pushed over the title (scene_enter: battle_enter(BATTLE_FROM_MENU, arena,
 * time), as the BATTLE row pushes it from the debug menu the run started in (port_debug_menu.c: a battle entered from the title is the title's demo)); its end pops back to the menu and goes on to the title. Terrain and its bonus as the debug menu's ROUTE row leaves them (7). */
static void run_battle(void)
{
    PortMissionReport rep;

    g.battle_pending = 0;
    if (g.offer_set) {
        game_set_story_clear(g.offer_saved); /* the hero select's raised flag never outlives it */
        g.offer_set = 0;
    }
    if (!port_ms_build(&g.plan, &rep)) {
        g.report = rep;
        return;
    }
    g.report = rep;
    mission_setup_player();
    mission_setup_enemy();
    game_set_terrain(7);
    game_set_terrain_bonus(7);
    game_set_time_of_day(g.battle_time);
    dbg_var_set(3, g.battle_arena);
    dbg_var_set(7, g.battle_time);
    battle_side_set_army_slot(SIDE_PLAYER, 0);
    battle_side_set_army_slot(SIDE_OPPONENT, g.battle_enemy);
    /* who decides each side's turns (BattleSide.cpu): title_enter sets player 0 and computer 1 (title.c), but this run started in the
     * debug menu and the title never ran, so both were still 0 and the command menu opened for the opponent's monsters too */
    battle_side_set_cpu(SIDE_PLAYER, 0);
    battle_side_set_cpu(SIDE_OPPONENT, 1);
    scene_request_push(3, 0); /* the BATTLE row's own request */
    g.battle_active = 1;
    say("Battle on arena %d (%s): the army of %c%02d against its enemy unit %d.", g.battle_arena,
        g.battle_time == 0 ? "day" : g.battle_time == 1 ? "evening" : "night", "ysj"[g.plan.story], g.plan.mission + 1, g.battle_enemy);
    printf("[missionsel] battle arena=%d time=%d mission=%c%02d enemy=%d owned=%d level=%d\n", g.battle_arena, g.battle_time,
           "ysj"[g.plan.story], g.plan.mission + 1, g.battle_enemy, rep.owned, rep.level);
}

/* ---- story unlocks ------------------------------------------------------------------------------------------------------------- */

int port_story_offer_all(void)
{
    return g.offer_all;
}

void port_story_set_offer_all(int on)
{
    g.offer_all = on != 0;
}

int port_story_cleared(void)
{
    return game_get_story_clear();
}

int port_story_set_cleared(int bits)
{
    switch (g_sys.cur_scene) {
    case SCENE_TITLE:
    case SCENE_HUB:
    case SCENE_CARD_MENU_A:
    case SCENE_CARD_MENU_B:
        break;
    default:
        say("Only on the title, the world map or Team Make Up.");
        return 0;
    }
    if (g.offer_set) {
        g.offer_saved = (u8)(bits & 7); /* the hero select has it raised now: this is the value it goes back to */
    } else {
        game_set_story_clear((u8)(bits & 7));
    }
    say("Cleared stories set to%s%s%s%s.", (bits & 1) ? " Yugi" : "", (bits & 2) ? " Seto" : "", (bits & 4) ? " Joey" : "", (bits & 7) == 0 ? " none" : "");
    return 1;
}

/* The hero select shows three heroes when (story_clear & 3) == 3 (title.c, states 14 and the draw); NEW GAME clears GameData
 * (game_data_init) before the hero select and again when the pick starts the game, LOAD GAME's pick keeps it (game_next_hero_setup). So the flag is
 * raised only while the hero select is up and put back the tick after it is left, before state 18 reads it. */
static void offer_frame(void)
{
    int in_select = g_sys.cur_scene == SCENE_TITLE && title_state.state == TITLE_HERO_SELECT;

    if (g.offer_all && port_cheats_enabled() && in_select) {
        if (!g.offer_set) {
            g.offer_saved = (u8)game_get_story_clear();
            g.offer_set = 1;
        }
        if ((game_get_story_clear() & 3) != 3) {
            game_set_story_clear((u8)(game_get_story_clear() | 3));
        }
    } else if (g.offer_set && (g_sys.cur_scene != SCENE_TITLE || title_state.state != TITLE_HERO_SELECT || !g.offer_all || !port_cheats_enabled())) {
        game_set_story_clear(g.offer_saved);
        g.offer_set = 0;
    }
}

void port_ms_frame(int frame)
{
    (void)frame;
    offer_frame();
    if (g.jumped && g_sys.cur_scene == SCENE_HUB && hub_get_script()->mode == 2 && (game_get_flags() & 8) != 0) {
        /* the chosen mission's hub part has run (the hub waits at its skip and opens Team Make Up next): raise what it gave */
        if (g.raise_after_hub > 0) {
            raise_levels(g.raise_after_hub);
        }
        g.jumped = 0;
        g.raise_after_hub = 0;
        printf("[missionsel] the mission's hub part is done: %s\n", g.report.level > 0 ? "its gifts raised to the army level" : "levels kept");
    } else if (g.jumped && g_sys.cur_scene != SCENE_HUB && g_sys.cur_scene != SCENE_TRANSITION && g_sys.cur_scene != SCENE_TITLE) {
        g.jumped = 0; /* left some other way */
    }
    go_map_frame();
    if (g.pending && (g.from_cli || port_cheats_enabled()) && port_ms_unavailable() == NULL) {
        run_request();
    }
    if ((g.battle_pending || g.battle_active) && g_sys.cur_scene == SCENE_DEBUG_MENU && fade_frames_left(0) < 0 && sys_paused_get() == 0 &&
        g_sys.save_busy == 0 && evt_is_running() == 0) {
        if (g.battle_pending) {
            run_battle();
        } else {
            g.battle_active = 0; /* the battle is over and popped back to the menu: on to the title, as the menu's START would */
            printf("[missionsel] the battle is over: to the title\n");
            scene_request_replace(SCENE_TITLE, 0);
        }
    }
}
