/*
 * Enemy routes of data mods (port_enemy_routes.h, port/docs/enemy-routes.md).
 */
#include "port_enemy_routes.h"

#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <game/card.h>
#include <game/game.h>
#include <game/hub.h>
#include <game/hud.h>
#include <game/map.h>
#include <game/model.h>

#include "port_data_tables.h"
#include "port_missions.h"
#include "port_mods_data.h"
#include "port_mouse.h"
#include "port_settings.h"

#define WALL_ID 0x63
#define IDS_OFF 0x8164 /* the id grid in a terrain file, after the 91 x 91 heights */
#define FAR 1.0e30f

extern u32* HSD_RandSeedPtr; /* sysdolphin random.c: the game's random state (read, never advanced here) */

static const char k_story_letter[3] = { 'y', 's', 'j' };

/* ---- the mod format ------------------------------------------------------------------------------------------------------- */

int port_routes_mission_name(const char* name, int* story, int* mission)
{
    int s, n = 0, digits = 0;
    const char* p;

    switch (tolower((unsigned char)name[0])) {
    case 'y': s = 0; break;
    case 's': s = 1; break;
    case 'j': s = 2; break;
    default: return 0;
    }
    for (p = name + 1; *p != '\0'; p++) {
        if (!isdigit((unsigned char)*p) || ++digits > 2) {
            return 0;
        }
        n = n * 10 + (*p - '0');
    }
    if (digits == 0 || n < 1) {
        return 0;
    }
    *story = s;
    *mission = n - 1;
    return 1;
}

static void lower_copy(char* dst, size_t size, const char* src)
{
    size_t i;

    for (i = 0; i + 1 < size && src[i] != '\0'; i++) {
        dst[i] = (char)tolower((unsigned char)src[i]);
    }
    dst[i] = '\0';
}

static int parse_small(const char* s, int lo, int hi, int* out)
{
    char* end;
    long v;

    if (s == NULL || !isdigit((unsigned char)s[0])) {
        return 0;
    }
    v = strtol(s, &end, 10);
    if (*end != '\0' || v < lo || v > hi) {
        return 0;
    }
    *out = (int)v;
    return 1;
}

static int number_of(const PortTomlValue* v, double* out)
{
    if (v->kind == PTOML_INT) {
        *out = (double)v->i;
        return 1;
    }
    if (v->kind == PTOML_FLOAT && isfinite(v->f)) {
        *out = v->f;
        return 1;
    }
    return 0;
}

int port_routes_resolve(char** seg, int nseg, const PortTomlValue* value, PortDataEditList* out, char* err, size_t err_size)
{
    char mission[48], why[200], name[64];
    int story, mnum, unit, r, attr, i;
    PortDataEdit* e;
    PortRoutePoint pts[PORT_ROUTE_MAX_POINTS];
    int n_pts = 0;
    int64_t iv = 0;

    if (nseg < 3) {
        snprintf(err, err_size, "[enemy_route.<mission>.<unit>]: name the mission (y05, s03, j10, or a new mission's key) and the enemy unit (0 to 7)");
        return 0;
    }
    if (!port_routes_mission_name(seg[1], &story, &mnum) && !port_missions_key_ok(seg[1], why, sizeof(why))) {
        snprintf(err, err_size, "enemy_route.%s: \"%s\" is not a mission: y01 to y38, s01 to s37, j01 to j26 (the story's letter and the "
                                "mission's number, as the script files are named) or a new mission's key (%s)", seg[1], seg[1], why);
        return 0;
    }
    lower_copy(mission, sizeof(mission), seg[1]);
    if (!parse_small(seg[2], 0, PORT_ROUTE_UNITS - 1, &unit)) {
        snprintf(err, err_size, "enemy_route.%s.%s: the enemy unit is 0 to 7 (enemy.<n> of the mission table)", mission, seg[2]);
        return 0;
    }
    snprintf(name, sizeof(name), "enemy_route.%s.%d", mission, unit);
    if (nseg != 6 || strcmp(seg[3], "route") != 0) {
        snprintf(err, err_size, "%s: the entries are route.<0-7>.points, route.<0-7>.weight, route.<0-7>.after and route.<0-7>.start", name);
        return 0;
    }
    if (!parse_small(seg[4], 0, PORT_ROUTE_MAX_ROUTES - 1, &r)) {
        snprintf(err, err_size, "%s.route.%s: a unit has routes 0 to %d", name, seg[4], PORT_ROUTE_MAX_ROUTES - 1);
        return 0;
    }
    if (strcmp(seg[5], "points") == 0) {
        attr = PORT_ROUTE_ATTR_POINTS;
        if (value->kind != PTOML_ARRAY || value->n_items < 1 || value->n_items > PORT_ROUTE_MAX_POINTS) {
            snprintf(err, err_size, "%s.route.%d.points needs 1 to %d points: [[x, z], \"base:<n>\", ...]", name, r, PORT_ROUTE_MAX_POINTS);
            return 0;
        }
        for (i = 0; i < value->n_items; i++) {
            const PortTomlValue* it = &value->items[i];
            PortRoutePoint* p = &pts[n_pts++];
            double x, z;
            int b;

            p->x = p->z = 0.0f;
            p->base = -1;
            if (it->kind == PTOML_STR && strncmp(it->s, "base:", 5) == 0 && parse_small(it->s + 5, 0, 7, &b)) {
                p->base = b;
                continue;
            }
            if (it->kind != PTOML_ARRAY || it->n_items != 2 || !number_of(&it->items[0], &x) || !number_of(&it->items[1], &z)) {
                snprintf(err, err_size, "%s.route.%d.points: point %d is neither [x, z] (two numbers) nor \"base:<0-7>\"", name, r, i);
                return 0;
            }
            if (fabs(x) > PORT_ROUTE_BORDER || fabs(z) > PORT_ROUTE_BORDER) {
                snprintf(err, err_size, "%s.route.%d.points: point %d (%g, %g) is off the map: x and z must be within -%.0f to %.0f (the map is "
                                        "90 x 90 cells of 32 units from -1440, and no team's middle passes %.0f)",
                         name, r, i, x, z, PORT_ROUTE_BORDER, PORT_ROUTE_BORDER, PORT_ROUTE_BORDER);
                return 0;
            }
            p->x = (float)x;
            p->z = (float)z;
        }
        iv = n_pts;
    } else if (strcmp(seg[5], "weight") == 0) {
        attr = PORT_ROUTE_ATTR_WEIGHT;
        if (value->kind != PTOML_INT || value->i < 1 || value->i > PORT_ROUTE_WEIGHT_MAX) {
            snprintf(err, err_size, "%s.route.%d.weight is a whole number from 1 to %d (its share of the random choice)", name, r, PORT_ROUTE_WEIGHT_MAX);
            return 0;
        }
        iv = value->i;
    } else if (strcmp(seg[5], "after") == 0) {
        attr = PORT_ROUTE_ATTR_AFTER;
        if (value->kind == PTOML_STR && strcmp(value->s, "ai") == 0) {
            iv = PORT_ROUTE_AFTER_AI;
        } else if (value->kind == PTOML_STR && strcmp(value->s, "stay") == 0) {
            iv = PORT_ROUTE_AFTER_STAY;
        } else if (value->kind == PTOML_STR && strcmp(value->s, "loop") == 0) {
            iv = PORT_ROUTE_AFTER_LOOP;
        } else {
            snprintf(err, err_size, "%s.route.%d.after is \"ai\" (the unit's own AI takes over, the default), \"stay\" (it stops at the last point) "
                                    "or \"loop\" (it walks the route again)", name, r);
            return 0;
        }
    } else if (strcmp(seg[5], "start") == 0) {
        attr = PORT_ROUTE_ATTR_START;
        if (value->kind == PTOML_STR && strcmp(value->s, "ai") == 0) {
            iv = PORT_ROUTE_START_AI;
        } else if (value->kind == PTOML_STR && strcmp(value->s, "mission") == 0) {
            iv = PORT_ROUTE_START_MISSION;
        } else {
            snprintf(err, err_size, "%s.route.%d.start is \"ai\" (the route starts when the unit's own AI first sends it out, the default) or "
                                    "\"mission\" (the team leaves at once when the mission starts)", name, r);
            return 0;
        }
    } else {
        snprintf(err, err_size, "%s.route.%d: unknown member \"%s\" (points, weight, after, start)", name, r, seg[5]);
        return 0;
    }
    if (out->n >= out->cap) {
        out->cap = out->cap ? out->cap * 2 : 32;
        out->v = (PortDataEdit*)realloc(out->v, (size_t)out->cap * sizeof(PortDataEdit));
        if (out->v == NULL) {
            abort();
        }
    }
    e = &out->v[out->n++];
    memset(e, 0, sizeof(*e));
    e->kind = PORT_EDIT_ROUTE;
    snprintf(e->key, sizeof(e->key), "%s.route.%d.%s", name, r, seg[5]);
    snprintf(e->route_mission, sizeof(e->route_mission), "%s", mission);
    e->route_unit = unit;
    e->route_index = r;
    e->route_attr = attr;
    e->ivalue = iv;
    if (attr == PORT_ROUTE_ATTR_POINTS) {
        e->blob_size = (size_t)n_pts * sizeof(PortRoutePoint);
        e->blob = (uint8_t*)malloc(e->blob_size);
        if (e->blob == NULL) {
            abort();
        }
        memcpy(e->blob, pts, e->blob_size);
    }
    return 1;
}

/* ---- pure parts ------------------------------------------------------------------------------------------------------------ */

int port_routes_grid_cell(const uint8_t* ids, float x, float z)
{
    int gz = (int)((1440.0f + z) / 32.0f);
    int gx = (int)((1440.0f + x) / 32.0f);
    int id;

    gz = gz < 0 ? 0 : gz > 89 ? 89 : gz;
    gx = gx < 0 ? 0 : gx > 89 ? 89 : gx;
    id = ids[gz * 90 + gx];
    return id == 0x11 ? 3 : id;
}

int port_routes_segment_walls(float ax, float az, float bx, float bz, PortRouteCellFn cell, void* user, float* wx, float* wz)
{
    float dx = bx - ax, dz = bz - az;
    int steps = (int)ceilf(sqrtf(dx * dx + dz * dz) / 4.0f);
    int i;

    if (steps < 1) {
        steps = 1;
    }
    for (i = 0; i <= steps; i++) {
        float t = (float)i / (float)steps;
        float x = ax + dx * t, z = az + dz * t;

        if (cell(x, z, user) == WALL_ID) {
            if (wx != NULL) {
                *wx = x;
            }
            if (wz != NULL) {
                *wz = z;
            }
            return 1;
        }
    }
    return 0;
}

static uint32_t mix32(uint32_t h)
{
    h ^= h >> 16;
    h *= 0x7FEB352Du;
    h ^= h >> 15;
    h *= 0x846CA68Bu;
    h ^= h >> 16;
    return h;
}

int port_routes_pick(const PortRouteUnit* u, uint32_t seed)
{
    uint32_t total = 0, h, at;
    int i;

    for (i = 0; i < u->n_routes; i++) {
        total += (uint32_t)u->route[i].weight;
    }
    if (u->n_routes <= 1 || total == 0) {
        return 0;
    }
    h = mix32(seed ^ mix32(0x9E3779B9u + (uint32_t)u->story * 0x10000u + (uint32_t)u->mission * 0x100u + (uint32_t)u->unit));
    at = h % total;
    for (i = 0; i < u->n_routes; i++) {
        if (at < (uint32_t)u->route[i].weight) {
            return i;
        }
        at -= (uint32_t)u->route[i].weight;
    }
    return u->n_routes - 1;
}

int port_routes_resume(const float (*pos)[2], const uint8_t* valid, int n, int from, float x, float z, PortRouteCellFn cell, void* user)
{
    float best = FAR;
    int i, pick = from;

    for (i = from; i < n; i++) {
        float dx, dz, d;

        if (!valid[i]) {
            continue;
        }
        dx = pos[i][0] - x;
        dz = pos[i][1] - z;
        d = dx * dx + dz * dz;
        if (d < best && (cell == NULL || !port_routes_segment_walls(x, z, pos[i][0], pos[i][1], cell, user, NULL, NULL))) {
            best = d;
            pick = i;
        }
    }
    return pick;
}

static void emit(PortRouteOut* out, int ev, int point)
{
    out->event = ev;
    out->point = point;
    if (out->n_ev < 4) {
        out->ev[out->n_ev] = ev;
        out->ev_point[out->n_ev] = point;
        out->n_ev++;
    }
}

static void set_target(PortRouteOut* out, const float (*pos)[2], int i)
{
    out->action = PORT_ROUTE_TARGET;
    out->tx = pos[i][0];
    out->tz = pos[i][1];
}

static void restart_progress(PortRouteRun* run)
{
    run->best = FAR;
    run->idle = 0;
}

int port_routes_wants_depart(const PortRouteRun* run, const PortRoute* r, int in_base, int beaten)
{
    return r->start == PORT_ROUTE_START_MISSION && in_base && !beaten && (run->state == PORT_ROUTE_WAIT || run->state == PORT_ROUTE_RUN);
}

int port_routes_passes(const PortRouteRun* run, const PortRoute* r, int base, int own)
{
    return own && run->state == PORT_ROUTE_RUN && run->next < r->n && r->pt[run->next].base == base &&
           (run->next < r->n - 1 || r->after == PORT_ROUTE_AFTER_LOOP);
}

void port_routes_step(PortRouteRun* run, const PortRoute* r, const float (*pos)[2], const uint8_t* valid, const PortRouteView* v,
                      PortRouteCellFn cell, void* user, PortRouteOut* out)
{
    float reach, d = FAR;
    int guard;

    memset(out, 0, sizeof(*out));
    out->action = PORT_ROUTE_PASS;
    out->point = run->next;
    if (run->state == PORT_ROUTE_WAIT) {
        if (v->arriving || (!v->moving && r->start != PORT_ROUTE_START_MISSION)) {
            return; /* an "ai" route starts when the unit's own AI first sends it somewhere */
        }
        /* a "mission" route's team standing on the map walks at once */
        out->walk = !v->moving;
        run->state = PORT_ROUTE_RUN;
        run->next = run->restart ? port_routes_resume(pos, valid, r->n, 0, v->x, v->z, cell, user) : 0;
        run->restart = 0;
        run->laps = 0;
        run->arrived = -1;
        restart_progress(run);
        emit(out, PORT_ROUTE_EV_START, run->next);
    }
    if (run->state == PORT_ROUTE_STAY) {
        if (v->moving && !v->arriving && r->n > 0 && valid[r->n - 1]) {
            set_target(out, pos, r->n - 1); /* the game's own arrival test stops it at the last point */
            out->stop_there = 1;
        }
        return;
    }
    if (run->state != PORT_ROUTE_RUN) {
        return;
    }
    if (v->arriving) {
        /* it touched a base and the game takes it in (garrison, capture or an engagement): a "base:<n>" point is reached by entering it */
        if (run->arrived != v->base) {
            run->arrived = v->base;
            if (run->next < r->n && r->pt[run->next].base == v->base) {
                emit(out, PORT_ROUTE_EV_REACHED, run->next);
                run->next++;
                restart_progress(run);
                if (run->next >= r->n) {
                    if (r->after == PORT_ROUTE_AFTER_LOOP) {
                        run->next = 0;
                        run->laps++;
                        emit(out, PORT_ROUTE_EV_LOOP, run->next);
                    } else if (r->after == PORT_ROUTE_AFTER_STAY) {
                        run->state = PORT_ROUTE_STAY;
                        emit(out, PORT_ROUTE_EV_STAY, run->next);
                    } else {
                        run->state = PORT_ROUTE_DONE;
                        emit(out, PORT_ROUTE_EV_HANDBACK, run->next);
                    }
                }
            }
        }
        out->action = PORT_ROUTE_HOLD;
        return;
    }
    run->arrived = -1;
    /* the unit's middle within half a cell: the walls stop a unit's middle, not its circle (move_blocked), so a big team still walks
     * all the way through a gate before it turns */
    reach = fmaxf(PORT_ROUTE_REACH, 2.0f + 2.0f * v->step);
    if (run->engaged) {
        /* after an engagement it survived: on from the nearest remaining point it can walk to */
        run->engaged = 0;
        run->next = port_routes_resume(pos, valid, r->n, run->next, v->x, v->z, cell, user);
        restart_progress(run);
        emit(out, PORT_ROUTE_EV_RESUME, run->next);
        out->walk = !v->moving;
    } else if (!v->moving && !out->walk) { /* (out->walk here: a "mission" route just started on a standing team) */
        /* the game stopped it: its step ended on a wall cell (or the map's border) and could not be undone, or its own arrival test
         * fired on the point (a team just out of a base, whose circle already touches it) */
        if (run->next < r->n) {
            float dx = valid[run->next] ? pos[run->next][0] - v->x : FAR, dz = valid[run->next] ? pos[run->next][1] - v->z : 0.0f;

            emit(out, dx * dx + dz * dz <= (v->radius + reach) * (v->radius + reach) ? PORT_ROUTE_EV_REACHED : PORT_ROUTE_EV_STOPPED, run->next);
            run->next++;
            restart_progress(run);
        }
        out->walk = 1;
    }
again:
    for (guard = 0; guard < 2 * PORT_ROUTE_MAX_POINTS + 2; guard++) {
        float dx, dz;

        if (run->next >= r->n) {
            if (r->after == PORT_ROUTE_AFTER_LOOP && r->n > 0) {
                run->next = 0;
                run->laps++;
                emit(out, PORT_ROUTE_EV_LOOP, run->next);
                continue;
            }
            if (r->after == PORT_ROUTE_AFTER_STAY) {
                run->state = PORT_ROUTE_STAY;
                emit(out, PORT_ROUTE_EV_STAY, run->next);
                if (r->n > 0 && valid[r->n - 1]) {
                    set_target(out, pos, r->n - 1);
                    out->stop_there = 1;
                } else {
                    out->walk = 0;
                }
                return;
            }
            run->state = PORT_ROUTE_DONE;
            emit(out, PORT_ROUTE_EV_HANDBACK, run->next);
            out->action = PORT_ROUTE_PASS;
            out->walk = out->walk || !v->moving; /* the AI only retargets a unit that walks */
            return;
        }
        if (!valid[run->next]) {
            emit(out, PORT_ROUTE_EV_NOBASE, run->next);
            run->next++;
            continue;
        }
        dx = pos[run->next][0] - v->x;
        dz = pos[run->next][1] - v->z;
        d = sqrtf(dx * dx + dz * dz);
        if (d <= reach && r->pt[run->next].base < 0) {
            emit(out, PORT_ROUTE_EV_REACHED, run->next);
            run->next++;
            restart_progress(run);
            continue;
        }
        break;
    }
    if (guard >= 2 * PORT_ROUTE_MAX_POINTS + 2) {
        run->state = PORT_ROUTE_DONE; /* a loop whose points are all reached at once (or gone): the AI takes over */
        emit(out, PORT_ROUTE_EV_HANDBACK, run->next);
        out->action = PORT_ROUTE_PASS;
        return;
    }
    if (v->can_move) {
        if (d < run->best - 0.01f) {
            run->best = d;
            run->idle = 0;
        } else if (++run->idle >= PORT_ROUTE_STUCK_FRAMES) {
            emit(out, PORT_ROUTE_EV_STUCK, run->next);
            run->next++;
            restart_progress(run);
            goto again;
        }
    }
    set_target(out, pos, run->next);
}

/* ---- the plan --------------------------------------------------------------------------------------------------------------- */

typedef struct PlanEdit {
    const PortDataEdit* e;
    int mod_pos;
    const char* mod_name;
} PlanEdit;

typedef struct PlanList {
    PlanEdit* v;
    int n, cap;
} PlanList;

static void collect(void* user, const PortDataEdit* e, int mod_pos, const char* mod_name)
{
    PlanList* l = (PlanList*)user;

    if (l->n >= l->cap) {
        l->cap = l->cap ? l->cap * 2 : 64;
        l->v = (PlanEdit*)realloc(l->v, (size_t)l->cap * sizeof(PlanEdit));
        if (l->v == NULL) {
            abort();
        }
    }
    l->v[l->n].e = e;
    l->v[l->n].mod_pos = mod_pos;
    l->v[l->n].mod_name = mod_name;
    l->n++;
}

static int same_unit(const PortDataEdit* a, const PortDataEdit* b)
{
    return a->route_unit == b->route_unit && strcmp(a->route_mission, b->route_mission) == 0;
}

static void note(const PortRoutePlanEnv* env, int mod_pos, int level, const char* fmt, ...)
{
    char text[600];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    if (env != NULL && env->note != NULL) {
        env->note(env->user, mod_pos, level, text);
    } else {
        printf("[routes] %s\n", text);
    }
}

typedef struct GridUser {
    const uint8_t* ids;
} GridUser;

static int grid_fn(float x, float z, void* user)
{
    return port_routes_grid_cell(((const GridUser*)user)->ids, x, z);
}

/* The mission a section names: 1 and story/mission, or 0 with the reason. */
static int find_mission(const PortRoutePlanEnv* env, const char* name, int* story, int* mission, char* why, size_t why_size)
{
    int s, k;

    if (port_routes_mission_name(name, story, mission)) {
        int retail = port_missions_retail_count(*story);
        int extra = env != NULL ? env->new_missions[*story] : 0;

        if (*mission < retail + extra) {
            return 1;
        }
        snprintf(why, why_size, "%s's story has %d missions (%d retail%s%d new from the installed mods), so there is no %s", *story == 0 ? "Yugi" : *story == 1 ? "Seto" : "Joey",
                 retail + extra, retail, ", ", extra, name);
        return 0;
    }
    for (s = 0; env != NULL && s < 3; s++) {
        for (k = 0; k < env->new_missions[s] && k < 16; k++) {
            const char* key = env->new_keys[s][k];
            size_t i;

            if (key == NULL) {
                continue;
            }
            for (i = 0; key[i] != '\0' && name[i] != '\0' && tolower((unsigned char)key[i]) == name[i]; i++) {
            }
            if (key[i] == '\0' && name[i] == '\0') {
                *story = s;
                *mission = port_missions_retail_count(s) + k;
                return 1;
            }
        }
    }
    snprintf(why, why_size, "no installed mod has a new mission with the key \"%s\"", name);
    return 0;
}

PortRoutePlan* port_routes_plan(const PortDataSet* s, const PortRoutePlanEnv* env)
{
    PortRoutePlan* p = (PortRoutePlan*)calloc(1, sizeof(*p));
    PlanList l = { 0 };
    int i, j;

    if (p == NULL) {
        abort();
    }
    port_dataset_each(s, PORT_EDIT_ROUTE, collect, &l);
    for (i = 0; i < l.n; i++) {
        const PortDataEdit* e = l.v[i].e;
        int top = l.v[i].mod_pos, owner = -1;
        PortRouteUnit* u;
        uint8_t has_points[PORT_ROUTE_MAX_ROUTES] = { 0 };
        char why[300];
        int k, st, mi, marshal, stage;
        const uint8_t* ids = NULL;

        /* the first edit of each unit builds it, from the last mod in the load order that gives the unit routes */
        for (j = 0; j < i; j++) {
            if (same_unit(l.v[j].e, e)) {
                break;
            }
        }
        if (j < i) {
            continue;
        }
        for (j = i; j < l.n; j++) {
            if (same_unit(l.v[j].e, e) && l.v[j].mod_pos > top) {
                top = l.v[j].mod_pos;
            }
        }
        for (j = i; j < l.n; j++) {
            if (same_unit(l.v[j].e, e) && l.v[j].mod_pos == top) {
                owner = j;
                break;
            }
        }
        for (j = i; j < l.n; j++) {
            if (same_unit(l.v[j].e, e) && l.v[j].mod_pos != top) {
                int seen = 0, q; /* one message per overruled mod */

                for (q = i; q < j; q++) {
                    seen |= same_unit(l.v[q].e, e) && l.v[q].mod_pos == l.v[j].mod_pos;
                }
                if (!seen) {
                    note(env, l.v[j].mod_pos, 1, "enemy_route.%s.%d: the routes of \"%s\" (later in the load order) are used for this unit, not this mod's",
                         e->route_mission, e->route_unit, l.v[owner].mod_name);
                }
            }
        }
        p->v = (PortRouteUnit*)realloc(p->v, (size_t)(p->n + 1) * sizeof(PortRouteUnit));
        if (p->v == NULL) {
            abort();
        }
        u = &p->v[p->n];
        memset(u, 0, sizeof(*u));
        u->unit = e->route_unit;
        snprintf(u->mod_name, sizeof(u->mod_name), "%s", l.v[owner].mod_name);
        snprintf(u->section, sizeof(u->section), "enemy_route.%s.%d", e->route_mission, e->route_unit);
        if (!find_mission(env, e->route_mission, &st, &mi, why, sizeof(why))) {
            note(env, top, 2, "%s: unknown mission: %s; its routes are not used", u->section, why);
            continue;
        }
        u->story = st;
        u->mission = mi;
        marshal = env != NULL && env->enemy_marshal != NULL ? env->enemy_marshal(env->user, st, mi, u->unit) : 0;
        if (marshal >= MARSHAL_COUNT) {
            note(env, top, 2, "%s: unknown unit: mission %c%02d has no enemy unit %d (its enemy.%d.marshal is %d, an empty slot); its routes are not used",
                 u->section, k_story_letter[st], mi + 1, u->unit, u->unit, marshal);
            continue;
        }
        /* the routes, in route number order */
        for (k = 0; k < PORT_ROUTE_MAX_ROUTES; k++) {
            PortRoute* r = &u->route[k];

            r->index = k;
            r->weight = 1;
            r->after = PORT_ROUTE_AFTER_AI;
        }
        for (j = i; j < l.n; j++) {
            const PortDataEdit* f = l.v[j].e;
            PortRoute* r;

            if (!same_unit(f, e) || l.v[j].mod_pos != top) {
                continue;
            }
            r = &u->route[f->route_index];
            if (f->route_attr == PORT_ROUTE_ATTR_POINTS) {
                r->n = (int)(f->blob_size / sizeof(PortRoutePoint));
                memcpy(r->pt, f->blob, (size_t)r->n * sizeof(PortRoutePoint));
                has_points[f->route_index] = 1;
            } else if (f->route_attr == PORT_ROUTE_ATTR_WEIGHT) {
                r->weight = (int)f->ivalue;
            } else if (f->route_attr == PORT_ROUTE_ATTR_START) {
                r->start = (int)f->ivalue;
            } else {
                r->after = (int)f->ivalue;
            }
        }
        stage = env != NULL && env->mission_stage != NULL ? env->mission_stage(env->user, st, mi) : -1;
        if (env != NULL && env->terrain != NULL && stage >= 0) {
            ids = env->terrain(env->user, stage);
        }
        u->n_routes = 0;
        for (k = 0; k < PORT_ROUTE_MAX_ROUTES; k++) {
            PortRoute* r = &u->route[k];
            int bad = 0, q;

            if (!has_points[k]) {
                int given = 0;

                for (j = i; j < l.n; j++) {
                    given |= same_unit(l.v[j].e, e) && l.v[j].mod_pos == top && l.v[j].e->route_index == k;
                }
                if (given) {
                    note(env, top, 2, "%s.route.%d has a weight or an after rule but no points; it is not used", u->section, k);
                }
                continue;
            }
            if (ids != NULL) {
                GridUser g = { ids };

                for (q = 0; q < r->n && !bad; q++) {
                    if (r->pt[q].base < 0 && port_routes_grid_cell(ids, r->pt[q].x, r->pt[q].z) == WALL_ID) {
                        note(env, top, 2, "%s.route.%d: point %d (%.0f, %.0f) is on a wall cell (column %d, row %d of stage %d's terrain); the route is not used",
                             u->section, k, q, r->pt[q].x, r->pt[q].z, (int)((1440.0f + r->pt[q].x) / 32.0f), (int)((1440.0f + r->pt[q].z) / 32.0f),
                             stage);
                        bad = 1;
                    }
                }
                for (q = 0; q + 1 < r->n && !bad; q++) {
                    float wx, wz;

                    if (r->pt[q].base < 0 && r->pt[q + 1].base < 0 &&
                        port_routes_segment_walls(r->pt[q].x, r->pt[q].z, r->pt[q + 1].x, r->pt[q + 1].z, grid_fn, &g, &wx, &wz)) {
                        note(env, top, 1, "%s.route.%d: the way from point %d (%.0f, %.0f) to point %d (%.0f, %.0f) crosses a wall cell at (%.0f, %.0f); "
                                          "the team stops there and goes on to the next point (after %d s at most)",
                             u->section, k, q, r->pt[q].x, r->pt[q].z, q + 1, r->pt[q + 1].x, r->pt[q + 1].z, wx, wz, PORT_ROUTE_STUCK_FRAMES / 30);
                    }
                }
            }
            if (bad) {
                continue;
            }
            if (u->n_routes != k) {
                u->route[u->n_routes] = *r;
            }
            u->n_routes++;
        }
        if (u->n_routes > 0) {
            p->n++;
        }
    }
    free(l.v);
    return p;
}

void port_routes_plan_free(PortRoutePlan* p)
{
    if (p != NULL) {
        free(p->v);
        free(p);
    }
}

/* ---- the live routes and the game's hooks ------------------------------------------------------------------------------------- */

static PortRouteUnit* g_units;
static int g_n_units;
static const PortRouteUnit* g_ru[PORT_ROUTE_UNITS]; /* this mission's routes of each enemy unit, NULL = none */
static PortRouteRun g_run[PORT_ROUTE_UNITS];
static int g_any;
static char g_label[8]; /* "y23" */

void port_routes_install(const PortRoutePlan* p)
{
    free(g_units);
    g_units = NULL;
    g_n_units = 0;
    if (p != NULL && p->n > 0) {
        g_units = (PortRouteUnit*)malloc((size_t)p->n * sizeof(PortRouteUnit));
        if (g_units == NULL) {
            abort();
        }
        memcpy(g_units, p->v, (size_t)p->n * sizeof(PortRouteUnit));
        g_n_units = p->n;
        printf("[routes] %d enemy unit(s) of the installed mods have routes\n", g_n_units);
    }
    /* a mission that is running loses its routes (its records are gone); the new ones take effect at the next mission start */
    memset((void*)g_ru, 0, sizeof(g_ru));
    g_any = 0;
}

int port_routes_installed(void)
{
    return g_n_units;
}

static int live_cell(float x, float z, void* user)
{
    (void)user;
    return port_routes_grid_cell((const uint8_t*)map_get_terrain_file() + IDS_OFF, x, z);
}

/* The positions of a route's points this frame: a base point is where that base stands (gone: not valid). */
static void route_positions(const PortRoute* r, float (*pos)[2], uint8_t* valid)
{
    int i;

    for (i = 0; i < r->n; i++) {
        const PortRoutePoint* p = &r->pt[i];

        if (p->base < 0) {
            pos[i][0] = p->x;
            pos[i][1] = p->z;
            valid[i] = 1;
        } else if (p->base < (int)g_map.node_count) {
            pos[i][0] = g_map_units[2][p->base].x;
            pos[i][1] = g_map_units[2][p->base].z;
            valid[i] = 1;
        } else {
            pos[i][0] = pos[i][1] = 0.0f;
            valid[i] = 0;
        }
    }
}

static const char* point_text(const PortRoute* r, int i, char* buf, size_t size)
{
    if (i < 0 || i >= r->n) {
        snprintf(buf, size, "-");
    } else if (r->pt[i].base >= 0) {
        snprintf(buf, size, "point %d (base %d)", i, (int)r->pt[i].base);
    } else {
        snprintf(buf, size, "point %d (%.0f, %.0f)", i, r->pt[i].x, r->pt[i].z);
    }
    return buf;
}

void port_routes_mission_start(void)
{
    uint32_t seed = *HSD_RandSeedPtr; /* read only: the game's random sequence is not touched */
    int i, story = g_map.story, mission = g_map.mission;

    memset((void*)g_ru, 0, sizeof(g_ru));
    memset(g_run, 0, sizeof(g_run));
    g_any = 0;
    snprintf(g_label, sizeof(g_label), "%c%02d", story >= 0 && story < 3 ? k_story_letter[story] : '?', mission + 1);
    for (i = 0; i < g_n_units; i++) {
        const PortRouteUnit* u = &g_units[i];
        PortRouteRun* run;
        char w[120];
        size_t n = 0;
        int k;

        if (u->story != story || u->mission != mission || u->unit < 0 || u->unit >= PORT_ROUTE_UNITS) {
            continue;
        }
        g_ru[u->unit] = u;
        run = &g_run[u->unit];
        run->state = PORT_ROUTE_WAIT;
        run->route = port_routes_pick(u, seed);
        run->arrived = -1;
        g_any = 1;
        w[0] = '\0';
        for (k = 0; k < u->n_routes && n < sizeof(w); k++) {
            n += (size_t)snprintf(w + n, sizeof(w) - n, "%s%d", k ? ", " : "", u->route[k].weight);
        }
        printf("[routes] %s enemy %d: takes route %d (%d of %d; weights %s; random state 0x%08X at the mission's start) from \"%s\"\n", g_label,
               u->unit, u->route[run->route].index, run->route + 1, u->n_routes, w, (unsigned)seed, u->mod_name);
    }
}

void port_routes_frame(void)
{
    if (g_any && g_map.mode == MAPMODE_ENGAGE && g_map.sel_enemy < PORT_ROUTE_UNITS && g_ru[g_map.sel_enemy] != NULL) {
        g_run[g_map.sel_enemy].engaged = 1;
    }
}

static void snapshot_ai(PortRouteRun* run, const MapUnit* u)
{
    run->ai[0] = u->ai_kind;
    run->ai[1] = u->ai_state;
    run->ai[2] = u->ai_target;
}

static int route_leave(int side, int unit, int tkind, int tidx, int fallback);

void port_routes_watch(int unit)
{
    const MapUnit* u;
    PortRouteRun* run;

    if (!g_any || unit < 0 || unit >= PORT_ROUTE_UNITS || g_ru[unit] == NULL) {
        return;
    }
    run = &g_run[unit];
    u = &g_map_units[1][unit];
    if (run->state == PORT_ROUTE_IDLE || run->ended) {
        return;
    }
    if (u->flags & 0x10) {
        if (!run->beaten) {
            run->beaten = 1;
            printf("[routes] %s enemy %d: beaten; when it comes back from its headquarters it walks its route again\n", g_label, unit);
        }
        return;
    }
    if (run->beaten) {
        /* back in its headquarters (map_units_upkeep): the route starts over, also a finished one (the way out of a walled
         * headquarters is the same as the first time) */
        run->beaten = 0;
        run->restart = 1;
        run->engaged = 0;
        run->passing = 0;
        run->state = PORT_ROUTE_WAIT;
        return;
    }
    if ((run->state == PORT_ROUTE_RUN || run->state == PORT_ROUTE_STAY) &&
        (run->ai[0] != u->ai_kind || run->ai[1] != u->ai_state || run->ai[2] != u->ai_target)) {
        run->state = PORT_ROUTE_DONE;
        run->ended = 1;
        printf("[routes] %s enemy %d: the mission script gave it new orders (AI kind %d, state %d, target %d); the route ends and its AI takes over\n",
               g_label, unit, u->ai_kind, u->ai_state, u->ai_target);
        return;
    }
    /* a "mission" route does not wait for the AI: out of its base now (the mission's first frame of play, back from its headquarters, or
     * taken into a base on the way); no room on that side: again next frame. The AI's in-base branch then sees a unit on the map. */
    if (port_routes_wants_depart(run, &g_ru[unit]->route[run->route], !(u->flags & 1) && u->base < 8, (u->flags & 0x10) != 0)) {
        route_leave(1, unit, 0xFF, 0xFF, 0);
    }
}

static void log_event(int unit, const PortRouteUnit* ru, const PortRouteRun* run, int ev, int point, const MapUnit* u)
{
    const PortRoute* r = &ru->route[run->route];
    char a[64], b[64];

    switch (ev) {
    case PORT_ROUTE_EV_START:
        printf("[routes] %s enemy %d: starts route %d at (%.0f, %.0f), to %s\n", g_label, unit, r->index, u->x, u->z, point_text(r, point, a, sizeof(a)));
        break;
    case PORT_ROUTE_EV_REACHED:
        printf("[routes] %s enemy %d: reached %s at (%.0f, %.0f)\n", g_label, unit, point_text(r, point, a, sizeof(a)), u->x, u->z);
        break;
    case PORT_ROUTE_EV_STUCK:
        printf("[routes] %s enemy %d: no nearer to %s for %d s at (%.0f, %.0f): skips it\n", g_label, unit, point_text(r, point, a, sizeof(a)),
               PORT_ROUTE_STUCK_FRAMES / 30, u->x, u->z);
        break;
    case PORT_ROUTE_EV_STOPPED:
        printf("[routes] %s enemy %d: stopped by a wall at (%.0f, %.0f) on the way to %s: skips it\n", g_label, unit, u->x, u->z,
               point_text(r, point, a, sizeof(a)));
        break;
    case PORT_ROUTE_EV_RESUME:
        printf("[routes] %s enemy %d: after its engagement, at (%.0f, %.0f): on to %s\n", g_label, unit, u->x, u->z, point_text(r, point, a, sizeof(a)));
        break;
    case PORT_ROUTE_EV_HANDBACK:
        printf("[routes] %s enemy %d: route %d done at (%.0f, %.0f); its own AI takes over (kind %d, state %d, target %d)\n", g_label, unit, r->index, u->x,
               u->z, u->ai_kind, u->ai_state, u->ai_target);
        break;
    case PORT_ROUTE_EV_STAY:
        printf("[routes] %s enemy %d: route %d done; it stays at its last point\n", g_label, unit, r->index);
        break;
    case PORT_ROUTE_EV_LOOP:
        if (run->laps == 1) {
            printf("[routes] %s enemy %d: route %d done; it walks it again (loop)\n", g_label, unit, r->index);
        }
        break;
    case PORT_ROUTE_EV_NOBASE:
        printf("[routes] %s enemy %d: %s names a base the stage does not have; skipped\n", g_label, unit, point_text(r, point, a, sizeof(a)));
        break;
    default:
        break;
    }
    (void)b;
}

static void start_walking(MapUnit* u, int unit)
{
    u->flags |= 2 | 4;
    model_play_set(8 + unit, 4);
    model_set_default_set(8 + unit, 4);
}

int port_routes_steer(int unit)
{
    const PortRouteUnit* ru;
    const PortRoute* r;
    PortRouteRun* run;
    MapUnit* u;
    PortRouteView v;
    PortRouteOut out;
    float pos[PORT_ROUTE_MAX_POINTS][2];
    uint8_t valid[PORT_ROUTE_MAX_POINTS];
    HubScript* ctx;
    int was, i;

    if (!g_any || unit < 0 || unit >= PORT_ROUTE_UNITS || (ru = g_ru[unit]) == NULL) {
        return 0;
    }
    run = &g_run[unit];
    if (run->state == PORT_ROUTE_IDLE || run->state == PORT_ROUTE_DONE) {
        return 0;
    }
    r = &ru->route[run->route];
    u = &g_map_units[1][unit];
    ctx = hub_get_script();
    memset(&v, 0, sizeof(v));
    v.x = u->x;
    v.z = u->z;
    v.radius = u->radius;
    v.step = sqrtf(u->vel_x * u->vel_x + u->vel_z * u->vel_z);
    v.moving = (u->flags & 2) != 0;
    v.can_move = (s32)ctx->pc == ctx->entry_b && u->timer == 0;
    v.arriving = (u->flags & 8) != 0;
    v.base = u->base;
    if (run->passing > 0) {
        const MapUnit* b = &g_map_units[2][run->passing - 1];
        float dx = b->x - u->x, dz = b->z - u->z;

        if (sqrtf(dx * dx + dz * dz) >= u->radius + b->radius) {
            run->passing = 0; /* out of the base it walked through: the game's rule again */
        }
    }
    route_positions(r, pos, valid);
    was = run->state;
    port_routes_step(run, r, (const float(*)[2])pos, valid, &v, live_cell, NULL, &out);
    if (was == PORT_ROUTE_WAIT && run->state != PORT_ROUTE_WAIT) {
        snapshot_ai(run, u);
    }
    for (i = 0; i < out.n_ev; i++) {
        log_event(unit, ru, run, out.ev[i], out.ev_point[i], u);
    }
    if (out.action == PORT_ROUTE_TARGET) {
        u->target_x = out.tx;
        u->target_z = out.tz;
        u->target_group = 0xFF; /* a point, as the player's move order to the pointer */
        u->target_index = 0xFF;
        /* the game's arrival test (map_units_move: circles of the unit's radius and target_radius touch) would stop the team as soon as
         * its circle touches the point; the route layer decides instead (its middle within PORT_ROUTE_REACH), so the test is kept from
         * firing (d < radius - radius never holds). Only the arrival test reads target_radius. The last point of a "stay" route keeps
         * the player's move order value 1.0: the game stops the team there. */
        u->target_radius = out.stop_there ? 1.0f : -u->radius;
        u->flags |= 4; /* the velocity is recomputed before the step */
        if (out.walk) {
            start_walking(u, unit);
        }
        return 1;
    }
    if (out.action == PORT_ROUTE_HOLD) {
        return 1;
    }
    if (out.walk) {
        start_walking(u, unit); /* handed back standing: the AI only retargets a unit that walks */
    }
    return 0;
}

int port_routes_pass_base(int slot, int base)
{
    const PortRoute* r;
    PortRouteRun* run;
    const MapNode* node;
    int unit = slot - 8;
    char a[64];

    if (!g_any || unit < 0 || unit >= PORT_ROUTE_UNITS || g_ru[unit] == NULL || base < 0 || base >= 8) {
        return 0;
    }
    run = &g_run[unit];
    if (run->passing == base + 1) {
        return 1; /* still crossing the base it walks through */
    }
    r = &g_ru[unit]->route[run->route];
    node = (const MapNode*)g_map_units[2][base].data;
    if (!port_routes_passes(run, r, base, node != NULL && node->owner == 1)) {
        return 0; /* the game's rule: taken in (garrison, capture or an engagement) */
    }
    printf("[routes] %s enemy %d: walks through its own base %d (%s)\n", g_label, unit, base, point_text(r, run->next, a, sizeof(a)));
    run->next++;
    if (run->next >= r->n) {
        run->next = 0; /* only a "loop" route passes its last point */
        run->laps++;
    }
    run->passing = base + 1;
    restart_progress(run);
    return 1;
}

/* Out of its base toward the route's next point. `fallback`: the AI asked (port_routes_leave): when there is no room on that side, or no
 * point left, the team leaves toward the AI's target (tkind, tidx) instead; 0: the route sends it on its own (a "mission" route): it
 * stays when there is no room, and tries again the next frame. */
static int route_leave(int side, int unit, int tkind, int tidx, int fallback)
{
    const PortRouteUnit* ru;
    const PortRoute* r;
    PortRouteRun* run;
    MapUnit* u;
    float pos[PORT_ROUTE_MAX_POINTS][2];
    uint8_t valid[PORT_ROUTE_MAX_POINTS];
    float bx, bz, keep_x, keep_z;
    int from, ok;

    if (side != 1 || !g_any || unit < 0 || unit >= PORT_ROUTE_UNITS || (ru = g_ru[unit]) == NULL) {
        return map_unit_leave_base((u8)side, (u8)unit, (u8)tkind, (u8)tidx);
    }
    run = &g_run[unit];
    u = &g_map_units[1][unit];
    if ((run->state != PORT_ROUTE_WAIT && run->state != PORT_ROUTE_RUN) || u->base >= 8) {
        return map_unit_leave_base((u8)side, (u8)unit, (u8)tkind, (u8)tidx);
    }
    r = &ru->route[run->route];
    route_positions(r, pos, valid);
    bx = g_map_units[2][u->base].x;
    bz = g_map_units[2][u->base].z;
    if (run->state == PORT_ROUTE_WAIT) {
        from = run->restart ? port_routes_resume((const float(*)[2])pos, valid, r->n, 0, bx, bz, live_cell, NULL) : 0;
    } else {
        from = port_routes_resume((const float(*)[2])pos, valid, r->n, run->next, bx, bz, live_cell, NULL);
    }
    while (from < r->n && (!valid[from] || (r->pt[from].base == u->base))) {
        from++; /* a point that is the base it leaves counts as reached */
    }
    if (from >= r->n) {
        return fallback ? map_unit_leave_base((u8)side, (u8)unit, (u8)tkind, (u8)tidx) : 0;
    }
    keep_x = u->target_x;
    keep_z = u->target_z;
    u->target_x = pos[from][0];
    u->target_z = pos[from][1];
    ok = map_unit_leave_base(1, (u8)unit, 0xFF, 0xFF); /* out of the base on its side toward the point */
    if (!ok) {
        u->target_x = keep_x;
        u->target_z = keep_z;
        if (!fallback) {
            return 0;
        }
        ok = map_unit_leave_base((u8)side, (u8)unit, (u8)tkind, (u8)tidx); /* toward the AI's target; the route steers it from the next frame */
        if (!ok) {
            return 0;
        }
    } else {
        u->target_radius = -u->radius; /* as port_routes_steer sets it: the route layer decides when the point is reached */
    }
    if (run->state == PORT_ROUTE_WAIT) {
        run->state = PORT_ROUTE_RUN;
        run->laps = 0;
        run->restart = 0;
    }
    run->next = from;
    run->arrived = -1;
    run->engaged = 0;
    restart_progress(run);
    snapshot_ai(run, u);
    {
        char a[64];

        printf("[routes] %s enemy %d: leaves base at (%.0f, %.0f) on route %d%s, to %s\n", g_label, unit, bx, bz, r->index,
               fallback ? "" : " on its own (start \"mission\")", point_text(r, from, a, sizeof(a)));
    }
    return ok;
}

int port_routes_leave(int side, int unit, int tkind, int tidx)
{
    return route_leave(side, unit, tkind, tidx, 1);
}

int port_routes_state_text(char* out, size_t size)
{
    size_t n = 0;
    int unit, count = 0;

    if (size > 0) {
        out[0] = '\0';
    }
    for (unit = 0; g_any && unit < PORT_ROUTE_UNITS; unit++) {
        if (g_ru[unit] != NULL && n < size) {
            n += (size_t)snprintf(out + n, size - n, "%s%d:%d:%d:%d", count ? "," : "", unit, g_ru[unit]->route[g_run[unit].route].index,
                                  g_run[unit].next, g_run[unit].state);
            count++;
        }
    }
    return count;
}

/* ---- the debug view --------------------------------------------------------------------------------------------------------- */

int port_routes_view_on(void)
{
    static int env = -1;

    if (env < 0) {
        const char* e = getenv("PORT_ROUTE_VIEW");

        env = e != NULL && e[0] != '\0' && e[0] != '0';
    }
    return env || port_settings_get_int("dev.route_view") != 0;
}

typedef struct ViewCtx {
    PortRouteViewLine* out;
    int n, max;
    float w, h;
    int aspect;
} ViewCtx;

/* A ground point through the map camera into the window: 0 when it is behind the camera or off the picture's plane. */
static int project(const ViewCtx* c, float x, float z, float* wx, float* wy)
{
    Vec p, s;
    f32 depth;

    p.x = x;
    p.y = 0.0f;
    p.z = z;
    map_terrain_at(&p); /* the ground's height there (only p.y is written) */
    p.y += 4.0f;
    depth = map_world_to_screen(&p, &s);
    if (!(depth > 1.0f)) {
        return 0;
    }
    port_mouse_view_to_window(s.x, s.y, c->w, c->h, c->aspect, wx, wy);
    return 1;
}

static void add_line(ViewCtx* c, float ax, float ay, float bx, float by, uint32_t rgba, float width)
{
    if (c->n < c->max) {
        PortRouteViewLine* l = &c->out[c->n++];

        l->ax = ax;
        l->ay = ay;
        l->bx = bx;
        l->by = by;
        l->rgba = rgba;
        l->width = width;
    }
}

static void add_segment(ViewCtx* c, float x0, float z0, float x1, float z1, uint32_t rgba, float width)
{
    float dx = x1 - x0, dz = z1 - z0;
    int steps = (int)(sqrtf(dx * dx + dz * dz) / 64.0f) + 1; /* pieces of 64 units follow the ground */
    float px = 0.0f, py = 0.0f;
    int i, have = 0;

    for (i = 0; i <= steps; i++) {
        float t = (float)i / (float)steps, wx, wy;

        if (project(c, x0 + dx * t, z0 + dz * t, &wx, &wy)) {
            if (have) {
                add_line(c, px, py, wx, wy, rgba, width);
            }
            px = wx;
            py = wy;
            have = 1;
        } else {
            have = 0;
        }
    }
}

static void add_mark(ViewCtx* c, float x, float z, uint32_t rgba, float size)
{
    float wx, wy;

    if (project(c, x, z, &wx, &wy)) {
        add_line(c, wx - size, wy - size, wx + size, wy + size, rgba, 2.0f);
        add_line(c, wx - size, wy + size, wx + size, wy - size, rgba, 2.0f);
    }
}

int port_routes_view_lines(PortRouteViewLine* out, int max, float win_w, float win_h, int aspect)
{
    ViewCtx c;
    int unit;

    if (!g_any || g_sys.cur_scene != 6 || map_get_terrain_file() == NULL) {
        return 0;
    }
    c.out = out;
    c.n = 0;
    c.max = max;
    c.w = win_w;
    c.h = win_h;
    c.aspect = aspect;
    for (unit = 0; unit < PORT_ROUTE_UNITS; unit++) {
        const PortRouteUnit* ru = g_ru[unit];
        const PortRouteRun* run = &g_run[unit];
        const MapUnit* u = &g_map_units[1][unit];
        int k, i;

        if (ru == NULL) {
            continue;
        }
        for (k = 0; k < ru->n_routes; k++) {
            const PortRoute* r = &ru->route[k];
            float pos[PORT_ROUTE_MAX_POINTS][2];
            uint8_t valid[PORT_ROUTE_MAX_POINTS];
            int chosen = k == run->route;
            uint32_t col = chosen ? 0xFFD040FFu : 0xB0B0B0A0u;

            route_positions(r, pos, valid);
            for (i = 0; i + 1 < r->n; i++) {
                if (valid[i] && valid[i + 1]) {
                    add_segment(&c, pos[i][0], pos[i][1], pos[i + 1][0], pos[i + 1][1], col, chosen ? 3.0f : 1.5f);
                }
            }
            for (i = 0; i < r->n; i++) {
                if (valid[i]) {
                    add_mark(&c, pos[i][0], pos[i][1], chosen && run->state == PORT_ROUTE_RUN && i == run->next ? 0xFF4030FFu : col, chosen ? 6.0f : 4.0f);
                }
            }
            if (chosen && run->state == PORT_ROUTE_RUN && (u->flags & 1) && !(u->flags & 0x10) && run->next < r->n && valid[run->next]) {
                add_segment(&c, u->x, u->z, pos[run->next][0], pos[run->next][1], 0xFF4030FFu, 2.0f); /* the unit to its next point */
            }
        }
    }
    return c.n;
}
