/*
 * The versus records (port_versus.h, docs/versus-core.md): the session file's text format, the validator and the series scoring.
 * Nothing here touches game state; the validator reads the game's tables (monsters, marshals, cards, arenas, the combination tables of
 * the disc's main.dol).
 */
#include "port_versus.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <game/card.h>
#include <game/card_data.h>

#include "port_arena_check.h"
#include "port_dol_data.h"

const u8* DVDGetDOLLocation(s32* out_size); /* Aurora: the disc's main.dol */

#define GOD_FIRST 0xA1 /* Obelisk, Slifer, Ra (handbook 3.6: summoned by battle_fx_summon; 0xB4-0xB6 are their enemy forms, not roster ids) */
#define GOD_LAST 0xA3
#define COMBO_PAIR_ADDR 0x8017A6C4u /* battle.c battle_combo_pair[9][3]: two monsters and their result */
#define COMBO_TRIO_ADDR 0x8017A6E0u /* battle.c battle_combo_trio[3][4]: three monsters and their result */

static void say(char* err, int errlen, const char* fmt, ...)
{
    va_list ap;

    if (err == NULL || errlen <= 0) {
        return;
    }
    va_start(ap, fmt);
    vsnprintf(err, (size_t)errlen, fmt, ap);
    va_end(ap);
}

/* ---- defaults ------------------------------------------------------------------------------------------------------- */

void port_vs_team_clear(PortVsTeam* t)
{
    int i;

    memset(t, 0, sizeof(*t));
    t->marshal = 0xFF;
    for (i = 0; i < 3; i++) {
        t->monster[i].id = 0xFFFF;
        memset(t->monster[i].card, 0xFF, sizeof(t->monster[i].card));
    }
}

void port_vs_session_default(PortVsSession* s)
{
    int p;

    memset(s, 0, sizeof(*s));
    s->seed = 0x1234567u;
    s->rules.format = PORT_VS_SINGLE;
    s->rules.count = 1;
    s->rules.levels = PORT_VS_LEVELS_ANY;
    s->rules.level = 99;
    s->rules.cards = 3;
    s->rules.draw_replays = 1;
    s->rules.changes = PORT_VS_CHANGE_BOTH;
    s->rules.arena_order = PORT_VS_ARENA_ROTATE;
    s->rules.arena_count = 1;
    s->rules.arena[0] = 3;
    s->rules.stalemate_cap = 30;
    for (p = 0; p < 2; p++) {
        snprintf(s->player[p].name, sizeof(s->player[p].name), "Player %d", p + 1);
        s->player[p].controller = PORT_VS_COMPUTER;
        port_vs_team_clear(&s->player[p].team);
    }
    s->at_end = PORT_VS_END_STAY;
    s->round_reset = 1;
}

/* ---- the toggles -------------------------------------------------------------------------------------------------- */

int port_vs_is_god(int id)
{
    return id >= GOD_FIRST && id <= GOD_LAST;
}

/* The results of the disc's combination tables (the tables are the game's own .rodata of battle.c; read from the disc so an edited
 * main.dol is followed, as every other table is). */
int port_vs_fusion_ids(uint16_t* out, int max)
{
    s32 size = 0;
    const uint8_t* dol = DVDGetDOLLocation(&size);
    const uint8_t* pair;
    const uint8_t* trio;
    int n = 0;
    int i;

    if (dol == NULL || size <= 0) {
        return 0;
    }
    pair = port_dol_at(dol, (size_t)size, COMBO_PAIR_ADDR, 9 * 3);
    trio = port_dol_at(dol, (size_t)size, COMBO_TRIO_ADDR, 3 * 4);
    for (i = 0; pair != NULL && i < 9; i++) {
        if (n < max) {
            out[n] = pair[i * 3 + 2];
        }
        n++;
    }
    for (i = 0; trio != NULL && i < 3; i++) {
        if (n < max) {
            out[n] = trio[i * 4 + 3];
        }
        n++;
    }
    return n < max ? n : max;
}

int port_vs_is_fusion(int id)
{
    uint16_t ids[16];
    int n = port_vs_fusion_ids(ids, 16);
    int i;

    for (i = 0; i < n; i++) {
        if (ids[i] == id) {
            return 1;
        }
    }
    return 0;
}

/* ---- validation ---------------------------------------------------------------------------------------------------- */

int port_vs_rules_validate(const PortVsRules* r, char* err, int errlen)
{
    char why[200];
    int i;

    if (r->format > PORT_VS_FIRST_TO) {
        say(err, errlen, "unknown format %d", r->format);
        return 0;
    }
    if (r->count < 1 || r->count > PORT_VS_ROUNDS_MAX || (r->format == PORT_VS_SINGLE && r->count != 1)) {
        say(err, errlen, "format: %d rounds (1..%d; single is 1)", r->count, PORT_VS_ROUNDS_MAX);
        return 0;
    }
    if (r->levels > PORT_VS_LEVELS_CAP || r->level < 1 || r->level > MAX_LEVEL) {
        say(err, errlen, "levels: %d is not 1..%d", r->level, MAX_LEVEL);
        return 0;
    }
    if (r->cards > 3) {
        say(err, errlen, "cards: %d (0..3 per monster)", r->cards);
        return 0;
    }
    if (r->draw_replays > 9) {
        say(err, errlen, "draw_replays: %d (0..9)", r->draw_replays);
        return 0;
    }
    if (r->changes > PORT_VS_CHANGE_NONE || r->arena_order > PORT_VS_ARENA_RANDOM) {
        say(err, errlen, "changes or arena_order out of range");
        return 0;
    }
    if (r->time > 2) {
        say(err, errlen, "time: %d (0 day, 1 evening, 2 night)", r->time);
        return 0;
    }
    if (r->stalemate_cap > 255) {
        say(err, errlen, "stalemate_cap: %d (0 = off, 1..255 queue rounds)", r->stalemate_cap);
        return 0;
    }
    if (r->turn_time > 600) {
        say(err, errlen, "turn_time: %d (0 = off, 1..600 seconds)", r->turn_time);
        return 0;
    }
    if (r->arena_count < 1 || r->arena_count > PORT_VS_ARENAS_MAX) {
        say(err, errlen, "arena: %d entries (1..%d)", r->arena_count, PORT_VS_ARENAS_MAX);
        return 0;
    }
    for (i = 0; i < r->arena_count; i++) {
        if (!port_arena_usable(r->arena[i], why, sizeof(why))) {
            say(err, errlen, "arena %d cannot hold a battle: %s", r->arena[i], why);
            return 0;
        }
    }
    return 1;
}

static int level_ok(const PortVsRules* r, int level, const char* what, char* err, int errlen)
{
    if (level < 1 || level > MAX_LEVEL) {
        say(err, errlen, "%s: level %d is not 1..%d", what, level, MAX_LEVEL);
        return 0;
    }
    if (r->levels == PORT_VS_LEVELS_FIXED && level != r->level) {
        say(err, errlen, "%s: level %d, the rules fix every level at %d", what, level, r->level);
        return 0;
    }
    if (r->levels == PORT_VS_LEVELS_CAP && level > r->level) {
        say(err, errlen, "%s: level %d is above the cap %d", what, level, r->level);
        return 0;
    }
    return 1;
}

int port_vs_team_validate(const PortVsRules* r, const PortVsTeam* t, char* err, int errlen)
{
    char what[40];
    int k;
    int j;
    int c;

    if (t->marshal >= MARSHAL_COUNT || marshal_def_get(t->marshal) == NULL) {
        say(err, errlen, "a team needs a marshal (0..%d), not %d", MARSHAL_COUNT - 1, t->marshal);
        return 0;
    }
    if (!level_ok(r, t->marshal_level, "the marshal", err, errlen)) {
        return 0;
    }
    for (k = 0; k < 3; k++) {
        const PortVsMonster* m = &t->monster[k];
        int cards = 0;

        snprintf(what, sizeof(what), "monster %d (id %d)", k + 1, m->id);
        /* a roster monster with a definition: retail 0..0xB0 or a new monster of a mod (16-bit ids, port_mon_flags) */
        if (m->id >= MONSTER_CAP || !MON_IS_ROSTER(m->id) || monster_def_get(m->id) == NULL) {
            say(err, errlen, "%s: no such monster", what);
            return 0;
        }
        for (j = 0; j < k; j++) {
            if (t->monster[j].id == m->id) {
                say(err, errlen, "%s: a monster can be in a team once (the roster is per id)", what);
                return 0;
            }
        }
        if (!r->gods && port_vs_is_god(m->id)) {
            say(err, errlen, "%s: the Egyptian Gods are off in these rules", what);
            return 0;
        }
        if (!r->fusions && port_vs_is_fusion(m->id)) {
            say(err, errlen, "%s: combination results are off in these rules", what);
            return 0;
        }
        if (!level_ok(r, m->level, what, err, errlen)) {
            return 0;
        }
        for (c = 0; c < 3; c++) {
            const SkillDef* sk;

            if (m->card[c] == 0xFF) {
                continue;
            }
            sk = skill_def_get(m->card[c]);
            /* any card (R5) a monster can carry into a battle: not req_level 0 (never; no retail card has it), not category 3 (the map-use
             * cards, whose only entries are the two --DUMMY-- cards 0x3A and 0x3B, handbook 3.8) */
            if (sk == NULL || sk->req_level == 0 || sk->category == 3) {
                say(err, errlen, "%s: card %d cannot be carried into a battle", what, m->card[c]);
                return 0;
            }
            cards++;
        }
        if (cards > r->cards) {
            say(err, errlen, "%s: %d cards, the rules allow %d", what, cards, r->cards);
            return 0;
        }
    }
    return 1;
}

int port_vs_session_validate(const PortVsSession* s, char* err, int errlen)
{
    char why[200];
    int p;

    if (!port_vs_rules_validate(&s->rules, err, errlen)) {
        return 0;
    }
    for (p = 0; p < 2; p++) {
        if (s->player[p].controller > PORT_VS_REMOTE) {
            say(err, errlen, "player %d: unknown controller", p + 1);
            return 0;
        }
        if (!port_vs_team_validate(&s->rules, &s->player[p].team, why, sizeof(why))) {
            say(err, errlen, "player %d: %s", p + 1, why);
            return 0;
        }
    }
    if (s->at_end > PORT_VS_END_QUIT) {
        say(err, errlen, "at_end out of range");
        return 0;
    }
    return 1;
}

/* ---- the text format ------------------------------------------------------------------------------------------------ */

static char* trim(char* s)
{
    char* e;

    while (*s == ' ' || *s == '\t') {
        s++;
    }
    e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) {
        *--e = '\0';
    }
    return s;
}

static int read_int(const char* s, long lo, long hi, long* out)
{
    char* end;
    long v;

    if (s[0] == '\0') {
        return 0;
    }
    v = strtol(s, &end, 0);
    if (*end != '\0' || v < lo || v > hi) {
        return 0;
    }
    *out = v;
    return 1;
}

static int read_bool(const char* s, uint8_t* out)
{
    if (strcmp(s, "on") == 0 || strcmp(s, "1") == 0 || strcmp(s, "true") == 0 || strcmp(s, "yes") == 0) {
        *out = 1;
        return 1;
    }
    if (strcmp(s, "off") == 0 || strcmp(s, "0") == 0 || strcmp(s, "false") == 0 || strcmp(s, "no") == 0) {
        *out = 0;
        return 1;
    }
    return 0;
}

/* "id@level" with an optional "+card" list; returns the end, or NULL */
static const char* read_member(const char* s, long* id, long* level, long cards[3], int max_cards)
{
    char* end;
    int c;

    while (*s == ' ') {
        s++;
    }
    if (!isdigit((unsigned char)*s)) {
        return NULL;
    }
    *id = strtol(s, &end, 0);
    while (*end == ' ') {
        end++;
    }
    if (*end != '@') {
        return NULL;
    }
    s = end + 1;
    while (*s == ' ') {
        s++;
    }
    if (!isdigit((unsigned char)*s)) {
        return NULL;
    }
    *level = strtol(s, &end, 10);
    for (c = 0; c < 3; c++) {
        cards[c] = 0xFF;
    }
    for (c = 0;; c++) {
        while (*end == ' ') {
            end++;
        }
        if (*end != '+') {
            break;
        }
        if (c >= max_cards) {
            return NULL;
        }
        s = end + 1;
        while (*s == ' ') {
            s++;
        }
        if (!isdigit((unsigned char)*s)) {
            return NULL;
        }
        cards[c] = strtol(s, &end, 0);
    }
    return end;
}

int port_vs_team_parse(const char* text, PortVsTeam* out, char* err, int errlen)
{
    PortVsTeam t;
    const char* s;
    long id;
    long level;
    long cards[3];
    int k;
    int c;

    port_vs_team_clear(&t);
    s = read_member(text, &id, &level, cards, 0);
    if (s == NULL || id < 0 || id > 0xFF || level < 0 || level > 0xFF) {
        say(err, errlen, "team '%s': expected 'marshal@level; id@level[+card...], id@level, id@level'", text);
        return 0;
    }
    t.marshal = (uint8_t)id;
    t.marshal_level = (uint8_t)level;
    for (k = 0; k < 3; k++) {
        while (*s == ' ') {
            s++;
        }
        if (*s != (k == 0 ? ';' : ',')) {
            say(err, errlen, "team '%s': three monsters after the marshal ('%c' expected)", text, k == 0 ? ';' : ',');
            return 0;
        }
        s = read_member(s + 1, &id, &level, cards, 3);
        if (s == NULL || id < 0 || id > 0xFFFF || level < 0 || level > 0xFF) {
            say(err, errlen, "team '%s': monster %d is not 'id@level[+card...]'", text, k + 1);
            return 0;
        }
        t.monster[k].id = (uint16_t)id;
        t.monster[k].level = (uint8_t)level;
        for (c = 0; c < 3; c++) {
            if (cards[c] < 0 || cards[c] > 0xFF) {
                say(err, errlen, "team '%s': card %ld", text, cards[c]);
                return 0;
            }
            t.monster[k].card[c] = (uint8_t)cards[c];
        }
    }
    while (*s == ' ') {
        s++;
    }
    if (*s != '\0') {
        say(err, errlen, "team '%s': unexpected '%s' after three monsters", text, s);
        return 0;
    }
    *out = t;
    return 1;
}

int port_vs_team_write(const PortVsTeam* t, char* out, int size)
{
    int n = snprintf(out, (size_t)size, "%d@%d", t->marshal, t->marshal_level);
    int k;
    int c;

    for (k = 0; k < 3 && n >= 0 && n < size; k++) {
        n += snprintf(out + n, (size_t)(size - n), "%s%d@%d", k == 0 ? "; " : ", ", t->monster[k].id, t->monster[k].level);
        for (c = 0; c < 3 && n < size; c++) {
            if (t->monster[k].card[c] != 0xFF) {
                n += snprintf(out + n, (size_t)(size - n), "+%d", t->monster[k].card[c]);
            }
        }
    }
    return n >= 0 && n < size ? n : -1;
}

static const char* const k_formats[] = { "single", "best_of", "first_to" };
static const char* const k_controllers[] = { "human", "computer", "remote" };
static const char* const k_changes[] = { "both", "loser", "none" };
static const char* const k_levels[] = { "any", "fixed", "cap" };
static const char* const k_orders[] = { "rotate", "random" };
static const char* const k_times[] = { "day", "evening", "night" };
static const char* const k_ends[] = { "stay", "title", "quit" };

static int pick(const char* s, const char* const* names, int n)
{
    int i;

    for (i = 0; i < n; i++) {
        if (strcmp(s, names[i]) == 0) {
            return i;
        }
    }
    return -1;
}

/* one "key = value" of the top section; 0 with err on a bad value, -1 for an unknown key */
static int top_key(PortVsSession* s, const char* key, char* val, char* err, int errlen)
{
    PortVsRules* r = &s->rules;
    long v;
    int i;

    if (strcmp(key, "version") == 0) {
        if (!read_int(val, 1, 1, &v)) {
            say(err, errlen, "version %s (this program reads version 1)", val);
            return 0;
        }
    } else if (strcmp(key, "seed") == 0) {
        char* end;
        unsigned long long u = strtoull(val, &end, 0);

        if (val[0] == '\0' || *end != '\0' || u > 0xFFFFFFFFull) {
            say(err, errlen, "seed '%s' (a 32-bit number, 0x... for hex)", val);
            return 0;
        }
        s->seed = (uint32_t)u;
    } else if (strcmp(key, "format") == 0) {
        char* arg = strchr(val, ' ');

        if (arg != NULL) {
            *arg++ = '\0';
            arg = trim(arg);
        }
        i = pick(val, k_formats, 3);
        if (i < 0 || (i == PORT_VS_SINGLE) != (arg == NULL) || (arg != NULL && !read_int(arg, 1, PORT_VS_ROUNDS_MAX, &v))) {
            say(err, errlen, "format: single, best_of N or first_to N (N 1..%d)", PORT_VS_ROUNDS_MAX);
            return 0;
        }
        r->format = (uint8_t)i;
        r->count = i == PORT_VS_SINGLE ? 1 : (uint8_t)v;
    } else if (strcmp(key, "levels") == 0) {
        char* arg = strchr(val, ' ');

        if (arg != NULL) {
            *arg++ = '\0';
            arg = trim(arg);
        }
        i = pick(val, k_levels, 3);
        if (i < 0 || (i == PORT_VS_LEVELS_ANY) != (arg == NULL) || (arg != NULL && !read_int(arg, 1, MAX_LEVEL, &v))) {
            say(err, errlen, "levels: any, fixed N or cap N (N 1..%d)", MAX_LEVEL);
            return 0;
        }
        r->levels = (uint8_t)i;
        r->level = i == PORT_VS_LEVELS_ANY ? MAX_LEVEL : (uint8_t)v;
    } else if (strcmp(key, "gods") == 0 || strcmp(key, "fusions") == 0 || strcmp(key, "round_reset") == 0 ||
               strcmp(key, "test_same_seed") == 0) {
        uint8_t* dst = key[0] == 'g' ? &r->gods : key[0] == 'f' ? &r->fusions : key[0] == 'r' ? &s->round_reset : &s->test_same_seed;

        if (!read_bool(val, dst)) {
            say(err, errlen, "%s: on or off", key);
            return 0;
        }
    } else if (strcmp(key, "cards") == 0) {
        if (!read_int(val, 0, 3, &v)) {
            say(err, errlen, "cards: 0..3");
            return 0;
        }
        r->cards = (uint8_t)v;
    } else if (strcmp(key, "draw_replays") == 0) {
        if (!read_int(val, 0, 9, &v)) {
            say(err, errlen, "draw_replays: 0..9");
            return 0;
        }
        r->draw_replays = (uint8_t)v;
    } else if (strcmp(key, "changes") == 0) {
        if ((i = pick(val, k_changes, 3)) < 0) {
            say(err, errlen, "changes: both, loser or none");
            return 0;
        }
        r->changes = (uint8_t)i;
    } else if (strcmp(key, "arena") == 0) {
        char* tok = val;

        r->arena_count = 0;
        for (;;) {
            char* comma = strchr(tok, ',');

            if (comma != NULL) {
                *comma = '\0';
            }
            if (r->arena_count >= PORT_VS_ARENAS_MAX || !read_int(trim(tok), 0, 255, &v)) {
                say(err, errlen, "arena: 1 to %d arena numbers separated by commas", PORT_VS_ARENAS_MAX);
                return 0;
            }
            r->arena[r->arena_count++] = (uint8_t)v;
            if (comma == NULL) {
                break;
            }
            tok = comma + 1;
        }
    } else if (strcmp(key, "arena_order") == 0) {
        if ((i = pick(val, k_orders, 2)) < 0) {
            say(err, errlen, "arena_order: rotate or random");
            return 0;
        }
        r->arena_order = (uint8_t)i;
    } else if (strcmp(key, "time") == 0) {
        if ((i = pick(val, k_times, 3)) < 0) {
            if (!read_int(val, 0, 2, &v)) {
                say(err, errlen, "time: day, evening, night or 0..2");
                return 0;
            }
            i = (int)v;
        }
        r->time = (uint8_t)i;
    } else if (strcmp(key, "stalemate_cap") == 0 || strcmp(key, "turn_time") == 0) {
        int cap = key[0] == 's';

        if (strcmp(val, "off") == 0) {
            v = 0;
        } else if (!read_int(val, 0, cap ? 255 : 600, &v)) {
            say(err, errlen, "%s: off or 1..%d", key, cap ? 255 : 600);
            return 0;
        }
        if (cap) {
            r->stalemate_cap = (uint16_t)v;
        } else {
            r->turn_time = (uint16_t)v;
        }
    } else if (strcmp(key, "at_end") == 0) {
        if ((i = pick(val, k_ends, 3)) < 0) {
            say(err, errlen, "at_end: stay, title or quit");
            return 0;
        }
        s->at_end = (uint8_t)i;
    } else {
        return -1;
    }
    return 1;
}

static int player_key(PortVsPlayer* p, const char* key, char* val, char* err, int errlen)
{
    int i;

    if (strcmp(key, "name") == 0) {
        if (strlen(val) >= sizeof(p->name)) {
            say(err, errlen, "name: at most %d characters", (int)sizeof(p->name) - 1);
            return 0;
        }
        snprintf(p->name, sizeof(p->name), "%s", val);
    } else if (strcmp(key, "controller") == 0) {
        if ((i = pick(val, k_controllers, 3)) < 0) {
            say(err, errlen, "controller: human, computer or remote");
            return 0;
        }
        p->controller = (uint8_t)i;
    } else if (strcmp(key, "hide_menu") == 0) {
        if (!read_bool(val, &p->hide_menu)) {
            say(err, errlen, "hide_menu: on or off");
            return 0;
        }
    } else if (strcmp(key, "team") == 0) {
        return port_vs_team_parse(val, &p->team, err, errlen);
    } else {
        return -1;
    }
    return 1;
}

int port_vs_session_parse(const char* text, PortVsSession* out, char* err, int errlen)
{
    PortVsSession s;
    char line[512];
    char why[300];
    int section = -1; /* -1 the top, 0 / 1 a player */
    int lineno = 0;
    const char* p = text;

    port_vs_session_default(&s);
    while (*p != '\0') {
        const char* nl = strchr(p, '\n');
        size_t n = nl != NULL ? (size_t)(nl - p) : strlen(p);
        char* l;
        char* eq;
        char* key;
        char* val;
        int r;

        lineno++;
        if (n >= sizeof(line)) {
            say(err, errlen, "line %d: too long", lineno);
            return 0;
        }
        memcpy(line, p, n);
        line[n] = '\0';
        p += n + (nl != NULL);
        l = trim(line);
        if (l[0] == '\0' || l[0] == '#' || l[0] == ';') {
            continue;
        }
        if (l[0] == '[') {
            if (strcmp(l, "[player.1]") == 0 || strcmp(l, "[player.2]") == 0) {
                section = l[8] - '1';
                continue;
            }
            say(err, errlen, "line %d: unknown section %s ([player.1] or [player.2])", lineno, l);
            return 0;
        }
        eq = strchr(l, '=');
        if (eq == NULL) {
            say(err, errlen, "line %d: 'key = value' expected", lineno);
            return 0;
        }
        *eq = '\0';
        key = trim(l);
        val = trim(eq + 1);
        why[0] = '\0';
        r = section < 0 ? top_key(&s, key, val, why, sizeof(why)) : player_key(&s.player[section], key, val, why, sizeof(why));
        if (r < 0) {
            say(err, errlen, "line %d: unknown key '%s'%s", lineno, key, section < 0 ? "" : " in a [player] section");
            return 0;
        }
        if (r == 0) {
            say(err, errlen, "line %d: %s", lineno, why);
            return 0;
        }
    }
    *out = s;
    return 1;
}

int port_vs_session_load(const char* path, PortVsSession* out, char* err, int errlen)
{
    FILE* f = fopen(path, "rb");
    char* buf;
    long size;
    int ok;

    if (f == NULL) {
        say(err, errlen, "%s: cannot be opened", path);
        return 0;
    }
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size < 0 || size > 65536) {
        fclose(f);
        say(err, errlen, "%s: not a session file (%ld bytes)", path, size);
        return 0;
    }
    buf = (char*)malloc((size_t)size + 1);
    if (buf == NULL) {
        fclose(f);
        say(err, errlen, "out of memory");
        return 0;
    }
    size = (long)fread(buf, 1, (size_t)size, f);
    fclose(f);
    buf[size] = '\0';
    ok = port_vs_session_parse(buf, out, err, errlen);
    free(buf);
    return ok;
}

int port_vs_session_write(const PortVsSession* s, char* out, int size)
{
    const PortVsRules* r = &s->rules;
    char team[160];
    int n = 0;
    int i;
    int p;

#define PUT(...)                                                                    \
    do {                                                                            \
        int k_ = snprintf(out + n, (size_t)(n < size ? size - n : 0), __VA_ARGS__); \
        if (k_ < 0 || n + k_ >= size) {                                             \
            return -1;                                                              \
        }                                                                           \
        n += k_;                                                                    \
    } while (0)

    PUT("# Falsebound Kingdom versus session (docs/versus-core.md)\nversion = 1\nseed = 0x%08X\n", (unsigned)s->seed);
    if (r->format == PORT_VS_SINGLE) {
        PUT("format = single\n");
    } else {
        PUT("format = %s %d\n", k_formats[r->format], r->count);
    }
    if (r->levels == PORT_VS_LEVELS_ANY) {
        PUT("levels = any\n");
    } else {
        PUT("levels = %s %d\n", k_levels[r->levels], r->level);
    }
    PUT("gods = %s\nfusions = %s\ncards = %d\ndraw_replays = %d\nchanges = %s\narena = ", r->gods ? "on" : "off", r->fusions ? "on" : "off",
        r->cards, r->draw_replays, k_changes[r->changes]);
    for (i = 0; i < r->arena_count; i++) {
        PUT("%s%d", i > 0 ? "," : "", r->arena[i]);
    }
    PUT("\narena_order = %s\ntime = %s\n", k_orders[r->arena_order], k_times[r->time]);
    if (r->stalemate_cap != 0) {
        PUT("stalemate_cap = %d\n", r->stalemate_cap);
    } else {
        PUT("stalemate_cap = off\n");
    }
    if (r->turn_time != 0) {
        PUT("turn_time = %d\n", r->turn_time);
    } else {
        PUT("turn_time = off\n");
    }
    PUT("at_end = %s\nround_reset = %s\n", k_ends[s->at_end], s->round_reset ? "on" : "off");
    if (s->test_same_seed) {
        PUT("test_same_seed = on\n");
    }
    for (p = 0; p < 2; p++) {
        if (port_vs_team_write(&s->player[p].team, team, sizeof(team)) < 0) {
            return -1;
        }
        PUT("\n[player.%d]\nname = %s\ncontroller = %s\nhide_menu = %s\nteam = %s\n", p + 1, s->player[p].name,
            k_controllers[s->player[p].controller], s->player[p].hide_menu ? "on" : "off", team);
    }
#undef PUT
    return n;
}

/* ---- series scoring ------------------------------------------------------------------------------------------------- */

uint32_t port_vs_derive(uint32_t seed, uint32_t what, uint32_t a, uint32_t b)
{
    uint64_t z = ((uint64_t)seed << 32) ^ ((uint64_t)what * 0x9E3779B97F4A7C15ull) ^ ((uint64_t)a << 16) ^ ((uint64_t)b * 0xD6E8FEB86659FD93ull);

    z += 0x9E3779B97F4A7C15ull;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    z ^= z >> 31;
    return (uint32_t)z ^ (uint32_t)(z >> 32);
}

void port_vs_series_reset(PortVsSeries* s)
{
    memset(s, 0, sizeof(*s));
    s->outcome = PORT_VS_ONGOING;
    s->winner = -1;
    s->forfeit = -1;
    s->last_loser = -1;
}

static void finish_by_count(PortVsSeries* s)
{
    if (s->wins[0] != s->wins[1]) {
        s->outcome = PORT_VS_WON;
        s->winner = s->wins[0] > s->wins[1] ? 0 : 1;
    } else {
        s->outcome = PORT_VS_DRAWN;
    }
}

void port_vs_series_add(PortVsSeries* s, const PortVsRules* r, PortVsRoundResult* res)
{
    int need;

    if (s->outcome != PORT_VS_ONGOING) {
        return;
    }
    res->counted = 1;
    if (res->winner > 1 && s->replays < r->draw_replays) {
        res->counted = 0; /* R4: a draw is played again (draw_replays times) */
        s->replays++;
    }
    s->played++;
    if (s->result_count < PORT_VS_RESULTS_MAX) {
        s->result[s->result_count++] = *res;
    }
    if (!res->counted) {
        return;
    }
    s->replays = 0;
    s->counted++;
    if (res->winner == 0 || res->winner == 1) {
        s->wins[res->winner]++;
        s->last_loser = (int8_t)(res->winner ^ 1);
    } else {
        s->nobody++; /* then it counts for nobody */
        s->last_loser = -1;
    }
    if (r->format == PORT_VS_FIRST_TO) {
        if (s->wins[0] >= r->count || s->wins[1] >= r->count) {
            s->outcome = PORT_VS_WON;
            s->winner = s->wins[0] >= r->count ? 0 : 1;
        } else if (s->counted >= PORT_VS_ROUNDS_MAX) {
            finish_by_count(s);
        }
        return;
    }
    need = r->count / 2 + 1; /* single = best of 1 */
    if (s->wins[0] >= need || s->wins[1] >= need) {
        s->outcome = PORT_VS_WON;
        s->winner = s->wins[0] >= need ? 0 : 1;
    } else if (s->counted >= r->count) {
        finish_by_count(s);
    }
}

void port_vs_series_forfeit(PortVsSeries* s, int player)
{
    if (s->outcome != PORT_VS_ONGOING || (player != 0 && player != 1)) {
        return;
    }
    s->outcome = PORT_VS_FORFEIT;
    s->forfeit = (int8_t)player;
    s->winner = (int8_t)(player ^ 1);
}

int port_vs_may_change(const PortVsSeries* s, const PortVsRules* r, int player)
{
    if (s->outcome != PORT_VS_ONGOING) {
        return 0;
    }
    if (s->played == 0) {
        return 1; /* the picks before the first round */
    }
    if (s->replays > 0) {
        return 0; /* a drawn round is played again with the same teams */
    }
    switch (r->changes) {
    case PORT_VS_CHANGE_BOTH:
        return 1;
    case PORT_VS_CHANGE_LOSER:
        return s->last_loser == player;
    default:
        return 0;
    }
}

int port_vs_next_arena(const PortVsSession* s, const PortVsSeries* series)
{
    const PortVsRules* r = &s->rules;
    uint32_t k = series->counted; /* a replayed draw stays on its arena */

    if (r->arena_count <= 1) {
        return r->arena[0];
    }
    if (r->arena_order == PORT_VS_ARENA_RANDOM) {
        return r->arena[port_vs_derive(s->seed, 0x4152454Eu /* "AREN" */, k, 0) % r->arena_count];
    }
    return r->arena[k % r->arena_count];
}
