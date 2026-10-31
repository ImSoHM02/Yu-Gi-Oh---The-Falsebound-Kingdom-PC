/*
 * Self test of the enemy routes of mods (port_enemy_routes.h, port/docs/enemy-routes.md): the TOML points, the entries and their
 * refusals, the plan of a set of mods against a synthetic mission and terrain (unknown missions and units, wall points, crossing
 * warnings, the later mod's routes), the weighted choice and its determinism, the resume rule, and the step on a simulated team (points
 * in turn, a base point, the stuck skip, the stop by a wall, the resume after an engagement, the hand-back, "stay" and "loop").
 * Needs no game state and installs nothing. Called from port_selftest.c.
 */
#include "port_loop.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_iostream.h>

#include "port_data_tables.h"
#include "port_enemy_routes.h"
#include "port_mods_data.h"
#include "port_mods_fs.h"
#include "port_toml.h"

static int failures;
static char g_tmp[400];

static void check(int ok, const char* what)
{
    printf("[selftest] %s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) {
        failures++;
    }
}

/* ---- the entries ---------------------------------------------------------------------------------------------------------- */

/* Resolves every entry of a TOML text; returns the number refused, the last reason in err. */
static int resolve_text(const char* text, PortDataEditList* l, char* err, size_t err_size)
{
    PortToml t;
    char e[600];
    int i, bad = 0;

    memset(&t, 0, sizeof(t));
    err[0] = '\0';
    if (!port_toml_parse(text, strlen(text), &t, e, sizeof(e))) {
        snprintf(err, err_size, "parse: %s", e);
        return -1;
    }
    for (i = 0; i < t.n_entries; i++) {
        if (t.entries[i].key[0] == '\0') {
            continue;
        }
        if (!port_data_resolve(t.entries[i].table, t.entries[i].key, &t.entries[i].value, l, e, sizeof(e))) {
            bad++;
            snprintf(err, err_size, "%s", e);
        }
    }
    port_toml_free(&t);
    return bad;
}

static int refused_with(const char* text, const char* needle)
{
    PortDataEditList l = { 0 };
    char err[600];
    int bad = resolve_text(text, &l, err, sizeof(err));

    port_data_edits_free(&l);
    if (bad != 1 || strstr(err, needle) == NULL) {
        printf("[selftest]   (refusal of %s: %d, \"%s\")\n", text, bad, err);
        return 0;
    }
    return 1;
}

static void test_entries(void)
{
    PortToml t;
    PortDataEditList l = { 0 };
    char err[600];
    const PortRoutePoint* p;
    int story = -1, mission = -1;

    memset(&t, 0, sizeof(t));
    check(port_toml_parse("p = [[1, -2.5], \"base:3\", [ 4 , 5 ]]\n", 37, &t, err, sizeof(err)) && t.n_entries == 1 &&
              t.entries[0].value.n_items == 3 && t.entries[0].value.items[0].kind == PTOML_ARRAY && t.entries[0].value.items[0].n_items == 2 &&
              t.entries[0].value.items[0].items[1].f == -2.5 && t.entries[0].value.items[1].kind == PTOML_STR,
          "routes: TOML takes an array of [x, z] pairs and strings (one level of nesting)");
    port_toml_free(&t);

    check(resolve_text("[enemy_route.y05.1]\nroute.0.points = [[100, -300.5], \"base:2\"]\nroute.0.weight = 3\nroute.0.after = \"loop\"\n"
                       "route.1.points = [[0, 0]]\n",
                       &l, err, sizeof(err)) == 0 &&
              l.n == 4,
          "routes: [enemy_route.y05.1] with points, weight, after and a second route is accepted");
    p = l.n == 4 ? (const PortRoutePoint*)l.v[0].blob : NULL;
    check(p != NULL && l.v[0].kind == PORT_EDIT_ROUTE && strcmp(l.v[0].key, "enemy_route.y05.1.route.0.points") == 0 && l.v[0].ivalue == 2 &&
              p[0].x == 100.0f && p[0].z == -300.5f && p[0].base == -1 && p[1].base == 2 && l.v[0].route_unit == 1 &&
              strcmp(l.v[0].route_mission, "y05") == 0,
          "routes: the points edit holds (100, -300.5) and base 2, keyed by mission, unit, route and member");
    check(l.n == 4 && l.v[1].route_attr == PORT_ROUTE_ATTR_WEIGHT && l.v[1].ivalue == 3 && l.v[2].route_attr == PORT_ROUTE_ATTR_AFTER &&
              l.v[2].ivalue == PORT_ROUTE_AFTER_LOOP && l.v[3].route_index == 1,
          "routes: weight 3, after \"loop\" and route 1 are read");
    port_data_edits_free(&l);
    check(resolve_text("[enemy_route.Riverlands-y23.0]\nroute.7.points = [\"base:0\"]\n", &l, err, sizeof(err)) == 0 && l.n == 1 &&
              strcmp(l.v[0].route_mission, "riverlands-y23") == 0,
          "routes: a new mission's key names the mission (kept lower case)");
    port_data_edits_free(&l);

    check(refused_with("[enemy_route.a123456789b123456789c123456789d123456789e1234567.1]\nroute.0.points = [[0, 0]]\n", "is not a mission"),
          "routes: refused: a mission that is no yNN/sNN/jNN and no possible key (48 characters)");
    check(refused_with("[enemy_route.y05.8]\nroute.0.points = [[0, 0]]\n", "enemy unit is 0 to 7"), "routes: refused: enemy unit 8");
    check(refused_with("[enemy_route.y05.1]\nroute.8.points = [[0, 0]]\n", "routes 0 to 7"), "routes: refused: route 8 (a unit has 8 at most)");
    check(refused_with("[enemy_route.y05.1]\nroute.0.points = []\n", "1 to 32 points"), "routes: refused: no points");
    check(refused_with("[enemy_route.y05.1]\nroute.0.points = [[0,0],[0,0],[0,0],[0,0],[0,0],[0,0],[0,0],[0,0],[0,0],[0,0],[0,0],[0,0],[0,0],"
                       "[0,0],[0,0],[0,0],[0,0],[0,0],[0,0],[0,0],[0,0],[0,0],[0,0],[0,0],[0,0],[0,0],[0,0],[0,0],[0,0],[0,0],[0,0],[0,0],[0,0]]\n",
                       "1 to 32 points"),
          "routes: refused: 33 points");
    check(refused_with("[enemy_route.y05.1]\nroute.0.points = [[1500, 0]]\n", "off the map"), "routes: refused: a point off the map (x 1500)");
    check(refused_with("[enemy_route.y05.1]\nroute.0.points = [[0, -1409]]\n", "off the map"), "routes: refused: a point past the border (z -1409)");
    check(refused_with("[enemy_route.y05.1]\nroute.0.points = [[1]]\n", "neither [x, z]"), "routes: refused: a point with one number");
    check(refused_with("[enemy_route.y05.1]\nroute.0.points = [\"base:9\"]\n", "neither [x, z]"), "routes: refused: base 9");
    check(refused_with("[enemy_route.y05.1]\nroute.0.weight = 0\n", "1 to 1000"), "routes: refused: weight 0");
    check(refused_with("[enemy_route.y05.1]\nroute.0.after = \"wander\"\n", "\"ai\""), "routes: refused: an unknown after rule");
    check(refused_with("[enemy_route.y05.1]\nroute.0.speed = 2\n", "unknown member"), "routes: refused: an unknown member");
    check(refused_with("[enemy_route.y05.1]\nroute.0.start = \"now\"\n", "\"mission\""), "routes: refused: an unknown start rule");
    check(resolve_text("[enemy_route.y05.1]\nroute.2.start = \"mission\"\nroute.3.start = \"ai\"\n", &l, err, sizeof(err)) == 0 && l.n == 2 &&
              l.v[0].route_attr == PORT_ROUTE_ATTR_START && l.v[0].ivalue == PORT_ROUTE_START_MISSION && l.v[1].ivalue == PORT_ROUTE_START_AI,
          "routes: start \"mission\" and \"ai\" are read");
    port_data_edits_free(&l);
    check(refused_with("[enemy_route.y05.1]\npoints = [[0, 0]]\n", "route.<0-7>.points"), "routes: refused: points outside a route");

    check(port_routes_mission_name("y23", &story, &mission) && story == 0 && mission == 22 && port_routes_mission_name("S03", &story, &mission) &&
              story == 1 && mission == 2 && port_routes_mission_name("j10", &story, &mission) && story == 2 && mission == 9 &&
              !port_routes_mission_name("y0", &story, &mission) && !port_routes_mission_name("y123", &story, &mission) &&
              !port_routes_mission_name("y", &story, &mission),
          "routes: mission names y23 (Yugi, 22), S03 (Seto, 2), j10 (Joey, 9); y0, y123 and y are not missions");
}

/* ---- the plan --------------------------------------------------------------------------------------------------------------- */

static unsigned char g_grid[90 * 90];

/* A field with a wall column at cells x 50 (x 160..192) and a gate in it at row 45 (z 0..32). */
static void make_grid(void)
{
    int z;

    memset(g_grid, 16, sizeof(g_grid));
    for (z = 0; z < 90; z++) {
        if (z != 45) {
            g_grid[z * 90 + 50] = 0x63;
        }
    }
}

static int grid_cell(float x, float z, void* user)
{
    (void)user;
    return port_routes_grid_cell(g_grid, x, z);
}

typedef struct Notes {
    int n;
    int pos[64], level[64];
    char text[64][600];
} Notes;

static Notes g_notes;

static void env_note(void* user, int mod_pos, int level, const char* text)
{
    (void)user;
    if (g_notes.n < 64) {
        g_notes.pos[g_notes.n] = mod_pos;
        g_notes.level[g_notes.n] = level;
        snprintf(g_notes.text[g_notes.n], sizeof(g_notes.text[0]), "%s", text);
        g_notes.n++;
    }
}

static int has_note(int pos, int level, const char* a, const char* b)
{
    int i;

    for (i = 0; i < g_notes.n; i++) {
        if (g_notes.pos[i] == pos && g_notes.level[i] == level && strstr(g_notes.text[i], a) != NULL && (b == NULL || strstr(g_notes.text[i], b) != NULL)) {
            return 1;
        }
    }
    return 0;
}

static const uint8_t* env_terrain(void* user, int stage)
{
    (void)user;
    return stage == 5 ? g_grid : NULL;
}

static int env_stage(void* user, int story, int mission)
{
    (void)user;
    (void)story;
    (void)mission;
    return 5;
}

static int env_marshal(void* user, int story, int mission, int unit)
{
    (void)user;
    (void)story;
    (void)mission;
    return unit == 3 ? 0xFF : 10;
}

static void scan_msg(void* user, int level, const char* text)
{
    (void)user;
    if (level >= 2) {
        printf("[selftest]   (scan: %s)\n", text);
    }
}

static void put_text(const char* rel, const char* text)
{
    char path[900];
    char* p;
    SDL_IOStream* io;

    snprintf(path, sizeof(path), "%s/%s", g_tmp, rel);
    for (p = path + strlen(g_tmp) + 1; *p != '\0'; p++) {
        if (*p == '/') {
            *p = '\0';
            SDL_CreateDirectory(path);
            *p = '/';
        }
    }
    io = SDL_IOFromFile(path, "wb");
    if (io != NULL) {
        SDL_WriteIO(io, text, strlen(text));
        SDL_CloseIO(io);
    }
}

static const PortRouteUnit* plan_unit(const PortRoutePlan* p, int story, int mission, int unit)
{
    int i;

    for (i = 0; i < p->n; i++) {
        if (p->v[i].story == story && p->v[i].mission == mission && p->v[i].unit == unit) {
            return &p->v[i];
        }
    }
    return NULL;
}

static void test_plan(void)
{
    char dir[600];
    PortModData* a;
    PortModData* b;
    PortDataSet* s;
    PortRoutePlan* p;
    PortRoutePlanEnv env;
    const PortRouteUnit* u;

    make_grid();
    put_text("RA/data/routes.toml",
             "[enemy_route.y05.1]\nroute.0.points = [[-500, -500], [500, 500]]\n"
             "[enemy_route.y05.2]\nroute.0.points = [[176, 400]]\nroute.1.points = [[0, 0], [600, 16]]\nroute.1.weight = 4\n"
             "[enemy_route.y05.3]\nroute.0.points = [[0, 0]]\n"
             "[enemy_route.y05.4]\nroute.0.points = [[0, 300], [400, 300], \"base:1\"]\nroute.0.after = \"stay\"\nroute.0.start = \"mission\"\n"
             "[enemy_route.y05.5]\nroute.0.points = [[0, 0]]\nroute.1.weight = 2\n"
             "[enemy_route.y40.0]\nroute.0.points = [[0, 0]]\n"
             "[enemy_route.y23.0]\nroute.0.points = [[0, 0]]\n"
             "[enemy_route.y24.0]\nroute.0.points = [[0, 0]]\n"
             "[enemy_route.test-key.2]\nroute.0.points = [[0, 0]]\n"
             "[enemy_route.other-key.2]\nroute.0.points = [[0, 0]]\n");
    put_text("RB/data/routes.toml", "[enemy_route.y05.1]\nroute.3.points = [[10, 20]]\n");
    snprintf(dir, sizeof(dir), "%s/RA", g_tmp);
    a = port_moddata_scan(dir, NULL, scan_msg, NULL);
    snprintf(dir, sizeof(dir), "%s/RB", g_tmp);
    b = port_moddata_scan(dir, NULL, scan_msg, NULL);
    s = port_dataset_new();
    port_dataset_add_mod(s, a, "RA", 0, NULL, NULL);
    port_dataset_add_mod(s, b, "RB", 1, NULL, NULL);
    memset(&env, 0, sizeof(env));
    memset(&g_notes, 0, sizeof(g_notes));
    env.note = env_note;
    env.terrain = env_terrain;
    env.mission_stage = env_stage;
    env.enemy_marshal = env_marshal;
    env.new_missions[0] = 1;
    env.new_keys[0][0] = "Test-Key";
    p = port_routes_plan(s, &env);

    u = plan_unit(p, 0, 4, 1);
    check(u != NULL && u->n_routes == 1 && u->route[0].index == 3 && u->route[0].pt[0].x == 10.0f && strcmp(u->mod_name, "RB") == 0 &&
              has_note(0, 1, "enemy_route.y05.1", "\"RB\""),
          "plan: two mods give y05's unit 1 routes: the later mod's (RB) are used as a whole, RA is told");
    u = plan_unit(p, 0, 4, 2);
    check(u != NULL && u->n_routes == 1 && u->route[0].index == 1 && u->route[0].weight == 4 &&
              has_note(0, 2, "enemy_route.y05.2.route.0", "wall cell"),
          "plan: refused: a route with a point on a wall cell (176, 400); the unit's other route stays");
    check(plan_unit(p, 0, 4, 3) == NULL && has_note(0, 2, "enemy_route.y05.3", "unknown unit"), "plan: refused: an enemy unit the mission does not have");
    u = plan_unit(p, 0, 4, 4);
    check(u != NULL && u->route[0].after == PORT_ROUTE_AFTER_STAY && u->route[0].start == PORT_ROUTE_START_MISSION &&
              has_note(0, 1, "enemy_route.y05.4.route.0", "crosses a wall cell"),
          "plan: warning: a segment that crosses the wall column; the route is kept (with its after and start rules)");
    check(plan_unit(p, 0, 4, 2) != NULL && plan_unit(p, 0, 4, 2)->route[0].start == PORT_ROUTE_START_AI, "plan: start defaults to \"ai\"");
    check(plan_unit(p, 0, 4, 5) != NULL && plan_unit(p, 0, 4, 5)->n_routes == 1 && has_note(0, 2, "enemy_route.y05.5.route.1", "no points"),
          "plan: refused: a route with a weight and no points");
    check(plan_unit(p, 0, 39, 0) == NULL && has_note(0, 2, "enemy_route.y40.0", "unknown mission") && plan_unit(p, 0, 23, 0) == NULL &&
              has_note(0, 2, "enemy_route.y24.0", "unknown mission"),
          "plan: refused: missions y40 and y24 (Yugi has 22 retail missions and 1 new one here)");
    check(plan_unit(p, 0, 22, 0) != NULL, "plan: y23, the set's new mission, takes routes");
    check(plan_unit(p, 0, 22, 2) != NULL && has_note(0, 2, "enemy_route.other-key.2", "no installed mod has a new mission with the key"),
          "plan: a new mission's key finds it (compared without case); an unknown key is refused");
    check(g_notes.n == 8, "plan: no other message");
    if (g_notes.n != 8) {
        int i;

        for (i = 0; i < g_notes.n; i++) {
            printf("[selftest]   note %d (%d): %s\n", g_notes.pos[i], g_notes.level[i], g_notes.text[i]);
        }
    }
    port_routes_plan_free(p);
    port_dataset_free(s);
    port_moddata_free(a);
    port_moddata_free(b);
}

/* ---- the choice and the resume rule ----------------------------------------------------------------------------------------- */

static void test_choice(void)
{
    PortRouteUnit u;
    int counts[2] = { 0, 0 }, i, same = 1, differ = 0;
    float pos[4][2] = { { -300, 0 }, { 300, 0 }, { 300, 300 }, { 0, -600 } };
    uint8_t valid[4] = { 1, 1, 1, 1 };

    memset(&u, 0, sizeof(u));
    u.story = 0;
    u.mission = 22;
    u.unit = 1;
    u.n_routes = 2;
    u.route[0].weight = 1;
    u.route[1].weight = 3;
    for (i = 0; i < 4000; i++) {
        uint32_t seed = (uint32_t)i * 2654435761u;
        int r = port_routes_pick(&u, seed);

        counts[r]++;
        same &= port_routes_pick(&u, seed) == r;
    }
    check(same && counts[1] > 2800 && counts[1] < 3200, "choice: weights 1 and 3 give route 1 about 3 times in 4 (of 4,000 random states), "
                                                       "the same state always the same route");
    for (i = 0; i < 64; i++) {
        PortRouteUnit v = u;

        v.unit = 2;
        differ += port_routes_pick(&u, (uint32_t)i * 77u) != port_routes_pick(&v, (uint32_t)i * 77u);
    }
    check(differ > 0, "choice: two units of a mission do not always take the same route number from one state");
    u.n_routes = 1;
    check(port_routes_pick(&u, 12345) == 0, "choice: a single route is always taken");

    make_grid();
    check(port_routes_resume((const float(*)[2])pos, valid, 4, 0, 250.0f, 20.0f, grid_cell, NULL) == 1,
          "resume: on from the nearest remaining point it can walk to");
    check(port_routes_resume((const float(*)[2])pos, valid, 4, 0, 100.0f, 400.0f, grid_cell, NULL) == 0,
          "resume: a nearer point behind the wall (300, 300) is passed over for one in the open");
    check(port_routes_resume((const float(*)[2])pos, valid, 4, 2, 100.0f, 400.0f, grid_cell, NULL) == 3,
          "resume: never back to a point already passed");
    valid[3] = 0;
    check(port_routes_resume((const float(*)[2])pos, valid, 4, 2, 100.0f, 400.0f, grid_cell, NULL) == 2,
          "resume: none in the open: the current point");
}

/* ---- the step on a simulated team ------------------------------------------------------------------------------------------- */

typedef struct Sim {
    float x, z, tx, tz, vx, vz;
    int moving, events[16], points[16], n_ev, frames;
} Sim;

/* Runs the step and a team that walks 2 units a frame at its target and does not move onto a wall cell (it stands, as the game's
 * blocked step does). Stops at `until` frames or when the step hands back. */
static void run_sim(Sim* s, PortRouteRun* run, const PortRoute* r, int until)
{
    float pos[PORT_ROUTE_MAX_POINTS][2];
    uint8_t valid[PORT_ROUTE_MAX_POINTS];
    int i;

    for (i = 0; i < r->n; i++) {
        pos[i][0] = r->pt[i].x;
        pos[i][1] = r->pt[i].z;
        valid[i] = 1;
    }
    for (; s->frames < until; s->frames++) {
        PortRouteView v;
        PortRouteOut out;

        memset(&v, 0, sizeof(v));
        v.x = s->x;
        v.z = s->z;
        v.radius = 20.0f;
        v.step = 2.0f;
        v.moving = s->moving;
        v.can_move = 1;
        port_routes_step(run, r, (const float(*)[2])pos, valid, &v, grid_cell, NULL, &out);
        for (i = 0; i < out.n_ev && s->n_ev < 16; i++) {
            s->events[s->n_ev] = out.ev[i];
            s->points[s->n_ev] = out.ev_point[i];
            s->n_ev++;
        }
        if (out.walk) {
            s->moving = 1;
        }
        if (out.action == PORT_ROUTE_TARGET) {
            s->tx = out.tx;
            s->tz = out.tz;
        }
        if (out.action == PORT_ROUTE_PASS && run->state == PORT_ROUTE_DONE) {
            return;
        }
        if (s->moving) {
            float dx = s->tx - s->x, dz = s->tz - s->z, d = sqrtf(dx * dx + dz * dz);

            if (d > 2.0f) {
                float nx = s->x + dx / d * 2.0f, nz = s->z + dz / d * 2.0f;

                if (grid_cell(nx, nz, NULL) != 0x63) {
                    s->x = nx;
                    s->z = nz;
                }
            }
        }
    }
}

static int has_event(const Sim* s, int ev, int point)
{
    int i;

    for (i = 0; i < s->n_ev; i++) {
        if (s->events[i] == ev && (point < 0 || s->points[i] == point)) {
            return 1;
        }
    }
    return 0;
}

static void init_run(PortRouteRun* run)
{
    memset(run, 0, sizeof(*run));
    run->state = PORT_ROUTE_WAIT;
    run->arrived = -1;
}

static void test_step(void)
{
    PortRoute r;
    PortRouteRun run;
    Sim s;

    make_grid();
    memset(&r, 0, sizeof(r));
    r.n = 3;
    r.pt[0].x = -400; r.pt[0].z = 0; r.pt[0].base = -1;
    r.pt[1].x = 176; r.pt[1].z = 16; r.pt[1].base = -1;  /* the gate */
    r.pt[2].x = 600; r.pt[2].z = 16; r.pt[2].base = -1;
    r.weight = 1;

    /* waits for the AI to send it */
    init_run(&run);
    memset(&s, 0, sizeof(s));
    s.x = -600;
    s.z = 300;
    run_sim(&s, &run, &r, 10);
    check(run.state == PORT_ROUTE_WAIT && s.n_ev == 0, "step: a standing team's route waits for its AI to send it out");

    /* points in turn, then the hand-back */
    s.moving = 1;
    s.frames = 0;
    run_sim(&s, &run, &r, 3000);
    check(has_event(&s, PORT_ROUTE_EV_START, 0) && has_event(&s, PORT_ROUTE_EV_REACHED, 0) && has_event(&s, PORT_ROUTE_EV_REACHED, 1) &&
              has_event(&s, PORT_ROUTE_EV_REACHED, 2) && has_event(&s, PORT_ROUTE_EV_HANDBACK, -1) && run.state == PORT_ROUTE_DONE &&
              !has_event(&s, PORT_ROUTE_EV_STUCK, -1) && s.x > 500.0f,
          "step: the team walks to points 0, 1 (through the gate) and 2 in turn, then its own AI takes over");

    /* a point it cannot reach: the stuck skip */
    r.pt[1].x = 400; /* behind the wall, away from the gate */
    r.pt[1].z = 400;
    init_run(&run);
    memset(&s, 0, sizeof(s));
    s.x = -600;
    s.z = 300;
    s.moving = 1;
    run_sim(&s, &run, &r, 3000);
    check(has_event(&s, PORT_ROUTE_EV_STUCK, 1) && has_event(&s, PORT_ROUTE_EV_HANDBACK, -1),
          "step: blocked by the wall on the way to point 1 for 5 s, it skips to point 2 (and hands back when that is no better)");

    /* stopped by the game (a wall undo): skips at once */
    init_run(&run);
    run.state = PORT_ROUTE_RUN;
    run.next = 1;
    memset(&s, 0, sizeof(s));
    s.x = 100;
    s.z = 400;
    s.moving = 0;
    run_sim(&s, &run, &r, 1);
    check(has_event(&s, PORT_ROUTE_EV_STOPPED, 1) && run.next == 2 && s.moving == 1, "step: a team the game stopped against a wall goes on to its "
                                                                                     "next point and walks again");

    /* resume after an engagement: the nearest remaining point in the open */
    r.pt[1].x = 176;
    r.pt[1].z = 16;
    init_run(&run);
    run.state = PORT_ROUTE_RUN;
    run.next = 0;
    run.engaged = 1;
    memset(&s, 0, sizeof(s));
    s.x = 100;
    s.z = 16; /* in front of the gate */
    s.moving = 0;
    run_sim(&s, &run, &r, 1);
    check(has_event(&s, PORT_ROUTE_EV_RESUME, 1) && run.next == 1 && s.moving == 1,
          "step: after an engagement it goes on from the nearest remaining point (1, not back to 0) and walks again");

    /* stay */
    r.after = PORT_ROUTE_AFTER_STAY;
    init_run(&run);
    memset(&s, 0, sizeof(s));
    s.x = -600;
    s.z = 0;
    s.moving = 1;
    run_sim(&s, &run, &r, 3000);
    check(run.state == PORT_ROUTE_STAY && has_event(&s, PORT_ROUTE_EV_STAY, -1) && fabsf(s.x - 600.0f) < 3.0f && fabsf(s.z - 16.0f) < 3.0f,
          "step: \"stay\": after the last point it keeps walking to it and stands there");

    /* loop */
    r.after = PORT_ROUTE_AFTER_LOOP;
    init_run(&run);
    memset(&s, 0, sizeof(s));
    s.x = -600;
    s.z = 0;
    s.moving = 1;
    run_sim(&s, &run, &r, 3000);
    check(run.state == PORT_ROUTE_RUN && run.laps >= 2 && has_event(&s, PORT_ROUTE_EV_LOOP, -1), "step: \"loop\": it walks the route again and again");

    /* a base point is reached by entering the base */
    {
        float pos[2][2] = { { 0, 0 }, { 300, 300 } };
        uint8_t valid[2] = { 1, 1 };
        PortRoute rb;
        PortRouteView v;
        PortRouteOut out;

        memset(&rb, 0, sizeof(rb));
        rb.n = 2;
        rb.pt[0].base = 4;
        rb.pt[1].base = -1;
        rb.pt[1].x = 300;
        rb.pt[1].z = 300;
        init_run(&run);
        run.state = PORT_ROUTE_RUN;
        memset(&v, 0, sizeof(v));
        v.x = 0.0f;
        v.z = 0.0f;
        v.radius = 20.0f;
        v.moving = 1;
        v.can_move = 1;
        port_routes_step(&run, &rb, (const float(*)[2])pos, valid, &v, grid_cell, NULL, &out);
        check(out.action == PORT_ROUTE_TARGET && run.next == 0, "step: standing on a base point's centre does not count until the team enters "
                                                                "the base");
        v.moving = 0;
        v.arriving = 1;
        v.base = 4;
        port_routes_step(&run, &rb, (const float(*)[2])pos, valid, &v, grid_cell, NULL, &out);
        check(out.action == PORT_ROUTE_HOLD && out.event == PORT_ROUTE_EV_REACHED && run.next == 1,
              "step: entering base 4 reaches \"base:4\"; the game takes the team in undisturbed");
        port_routes_step(&run, &rb, (const float(*)[2])pos, valid, &v, grid_cell, NULL, &out);
        check(run.next == 1 && out.event == PORT_ROUTE_EV_NONE, "step: the same arrival counts once");
    }
    /* start "mission" */
    {
        PortRoute rm = r;
        PortRouteRun w;

        rm.after = PORT_ROUTE_AFTER_AI;
        rm.start = PORT_ROUTE_START_MISSION;
        init_run(&run);
        memset(&s, 0, sizeof(s));
        s.x = -600;
        s.z = 0;
        s.moving = 0;
        run_sim(&s, &run, &rm, 1);
        check(run.state == PORT_ROUTE_RUN && run.next == 0 && s.moving == 1 && has_event(&s, PORT_ROUTE_EV_START, 0) &&
                  !has_event(&s, PORT_ROUTE_EV_STOPPED, -1),
              "start: a \"mission\" route's team standing on the map walks at once, to point 0");
        init_run(&run);
        memset(&s, 0, sizeof(s));
        s.x = -600;
        s.z = 0;
        run_sim(&s, &run, &r, 1);
        check(run.state == PORT_ROUTE_WAIT && s.moving == 0, "start: an \"ai\" route's standing team still waits for its AI");
        init_run(&w);
        check(port_routes_wants_depart(&w, &rm, 1, 0) && !port_routes_wants_depart(&w, &r, 1, 0) && !port_routes_wants_depart(&w, &rm, 0, 0) &&
                  !port_routes_wants_depart(&w, &rm, 1, 1),
              "start: a \"mission\" route sends its team out of its base on its own (not an \"ai\" route, not a team on the map, not a beaten one)");
        w.state = PORT_ROUTE_RUN;
        check(port_routes_wants_depart(&w, &rm, 1, 0), "start: a \"mission\" team taken into a base on the way leaves again on its own");
        w.state = PORT_ROUTE_STAY;
        check(!port_routes_wants_depart(&w, &rm, 1, 0), "start: a team that stays at its last point stays");
        w.state = PORT_ROUTE_DONE;
        check(!port_routes_wants_depart(&w, &rm, 1, 0), "start: after its route the AI decides");
    }

    /* walking through its own base */
    {
        PortRoute rb;
        PortRouteRun w;

        memset(&rb, 0, sizeof(rb));
        rb.n = 3;
        rb.pt[0].base = -1;
        rb.pt[1].base = 3;
        rb.pt[2].base = 1;
        init_run(&w);
        w.state = PORT_ROUTE_RUN;
        w.next = 1;
        check(port_routes_passes(&w, &rb, 3, 1), "own base: a base of its own side that is the current point is walked through");
        check(!port_routes_passes(&w, &rb, 3, 0), "own base: an enemy or neutral base is the game's rule (capture, engagement)");
        check(!port_routes_passes(&w, &rb, 2, 1), "own base: another own base on the way is the game's rule (garrison)");
        w.next = 2;
        check(!port_routes_passes(&w, &rb, 1, 1), "own base: the route's last point garrisons the team");
        rb.after = PORT_ROUTE_AFTER_LOOP;
        check(port_routes_passes(&w, &rb, 1, 1), "own base: ... except for a \"loop\" route, which goes on");
        w.state = PORT_ROUTE_WAIT;
        check(!port_routes_passes(&w, &rb, 1, 1), "own base: not before the route started");
    }
    check(port_routes_steer(0) == 0 && port_routes_steer(7) == 0 && port_routes_pass_base(9, 0) == 0,
          "hooks: with no routes for the mission the AI and the bases run as before");
}

int port_selftest_routes(void)
{
    char tmp[300];

    failures = 0;
    test_entries();
    test_choice();
    test_step();
    if (port_fs_temp_dir(tmp, sizeof(tmp))) {
        snprintf(g_tmp, sizeof(g_tmp), "%syugioh_fk_routes_%u", tmp, (unsigned)(time(NULL) ^ (unsigned)clock()));
        port_fs_remove_tree(g_tmp);
        SDL_CreateDirectory(g_tmp);
        test_plan();
        port_fs_remove_tree(g_tmp);
    } else {
        check(0, "routes: no temp folder");
    }
    printf("[selftest] routes: %d failure(s)\n", failures);
    return failures;
}
