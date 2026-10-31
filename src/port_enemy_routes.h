/*
 * Enemy routes of data mods (lane ENEMYROUTES, port/docs/enemy-routes.md).
 *
 * The game has no paths: an enemy team walks a straight line at what its AI picked (map_enemy_ai, handbook 3.5), so a walled compound
 * traps it at a corner. A mod may give an enemy unit of a mission one or more routes, each a list of points; at mission start one route
 * is chosen per unit (weighted, from the game's random state without consuming it) and the team walks to its points in turn, in straight
 * lines, with the game's own movement, speed, collision and engagements, before its own AI takes over again.
 *
 *     [enemy_route.y23.1]                      # mission y23 (Yugi's 23rd, a new one) or a new mission's key; enemy unit 1 (enemy.1)
 *     route.0.points = [[912, -680], [912, -560], [-600, -540], "base:1"]
 *     route.0.weight = 2                       # 1..1000, default 1
 *     route.0.after = "ai"                     # after the last point: "ai" (default), "stay" or "loop"
 *     route.0.start = "ai"                     # "ai" (default: when its AI sends it out) or "mission" (it leaves its base at once)
 *     route.1.points = [[912, -680], [944, -150], "base:1"]
 *
 * Hooks in the generated map.c (port/tools/gen_pc_sources.py): map_enter's fresh start (port_routes_mission_start), every map frame
 * (port_routes_frame), the top of map_enemy_ai's unit loop (port_routes_watch), its on-map branch (port_routes_steer) and its six calls
 * of map_unit_leave_base (port_routes_leave), and enter_node (port_routes_pass_base: a team walks through a base of its own side that is
 * its current point). Without a route for the mission every hook leaves the game as it is. Plain C.
 */
#ifndef PORT_ENEMY_ROUTES_H
#define PORT_ENEMY_ROUTES_H

#include <stddef.h>
#include <stdint.h>

#include "port_toml.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PORT_ROUTE_UNITS 8         /* enemy units of a mission (MapUnit units[1][8]) */
#define PORT_ROUTE_MAX_ROUTES 8    /* routes a unit may have */
#define PORT_ROUTE_MAX_POINTS 32   /* points a route may have */
#define PORT_ROUTE_WEIGHT_MAX 1000
#define PORT_ROUTE_BORDER 1408.0f  /* the map's border (move_blocked keeps a unit's middle inside 1408 minus its radius) */
#define PORT_ROUTE_REACH 16.0f     /* a point counts as reached within the unit's radius plus this (half a terrain cell) */
#define PORT_ROUTE_STUCK_FRAMES 150 /* 5 s (30 Hz) without getting closer to the point: skip to the next one */

enum { PORT_ROUTE_ATTR_POINTS, PORT_ROUTE_ATTR_WEIGHT, PORT_ROUTE_ATTR_AFTER, PORT_ROUTE_ATTR_START };
enum { PORT_ROUTE_AFTER_AI, PORT_ROUTE_AFTER_STAY, PORT_ROUTE_AFTER_LOOP };
enum { PORT_ROUTE_START_AI, PORT_ROUTE_START_MISSION }; /* "ai": when its AI first sends it out; "mission": at once */

typedef struct PortRoutePoint {
    float x, z;  /* map coordinates (world units, -1440..1440) */
    int32_t base; /* -1: the point (x, z); 0..7: the position of base `base` (read when the team walks to it) */
} PortRoutePoint;

typedef struct PortRoute {
    int n;
    PortRoutePoint pt[PORT_ROUTE_MAX_POINTS];
    int weight;
    int after; /* PORT_ROUTE_AFTER_* */
    int start; /* PORT_ROUTE_START_* */
    int index; /* its number in the mod (route.<index>), for messages */
} PortRoute;

typedef struct PortRouteUnit {
    int story, mission, unit; /* the mission's story (0 Yugi, 1 Seto, 2 Joey) and index (0-based: y23 is 22), the enemy unit */
    int n_routes;
    PortRoute route[PORT_ROUTE_MAX_ROUTES];
    char mod_name[96];
    char section[64]; /* "enemy_route.y23.1", for messages */
} PortRouteUnit;

typedef struct PortRoutePlan {
    PortRouteUnit* v;
    int n;
} PortRoutePlan;

/* ---- the mod format ---------------------------------------------------------------------------------------------------- */

/* port_data_resolve's branch for `[enemy_route.<mission>.<unit>]` (seg[0] == "enemy_route"): checks one entry (route.<r>.points,
 * route.<r>.weight, route.<r>.after) and appends its edit (PORT_EDIT_ROUTE). 1, or 0 with the reason in `err`. */
struct PortDataEditList;
int port_routes_resolve(char** seg, int nseg, const PortTomlValue* value, struct PortDataEditList* out, char* err, size_t err_size);

/* "y05" / "S03" / "j10" -> story and 0-based mission (1, or 0 when `name` is not of that form). */
int port_routes_mission_name(const char* name, int* story, int* mission);

/* ---- the plan (the mod loader's resolve) ------------------------------------------------------------------------------------- */

typedef struct PortRoutePlanEnv {
    void* user;
    /* a message for the Mods tab of mod `mod_pos` (level 1 warning, 2 refused) */
    void (*note)(void* user, int mod_pos, int level, const char* text);
    /* the 90 x 90 id grid of stage `stage` as the set will play it (a mod's terrain file or the disc's), or NULL when unknown */
    const uint8_t* (*terrain)(void* user, int stage);
    int new_missions[3];         /* the set's new missions per story (after the retail ones) */
    const char* new_keys[3][16]; /* their keys (port_dataset_mission_key) */
    /* the mission's table member after the set's edits: its stage, enemy unit u's marshal (>= 57: no unit) */
    int (*mission_stage)(void* user, int story, int mission);
    int (*enemy_marshal)(void* user, int story, int mission, int unit);
} PortRoutePlanEnv;

/* Builds the routes of a set of mods from its PORT_EDIT_ROUTE edits (port_dataset_each): a unit's routes come from the last mod in the
 * load order that gives the unit any; unknown missions and units, points off the map or on a wall cell are refused, a segment that
 * crosses wall cells is a warning. Returns a plan (port_routes_plan_free), never NULL. */
struct PortDataSet;
PortRoutePlan* port_routes_plan(const struct PortDataSet* s, const PortRoutePlanEnv* env);
void port_routes_plan_free(PortRoutePlan* p);

/* Makes `p` (NULL = none) the routes the game uses from the next mission start on (a copy is kept). */
void port_routes_install(const PortRoutePlan* p);
int port_routes_installed(void);

/* ---- pure parts (the self test) -------------------------------------------------------------------------------------------- */

typedef int (*PortRouteCellFn)(float x, float z, void* user); /* the terrain id under (x, z), as map_terrain_at picks the cell */

/* The terrain id of an id grid (90 x 90, row z) under (x, z): map_terrain_at's cell, 0x11 read as 3. */
int port_routes_grid_cell(const uint8_t* ids, float x, float z);

/* 1 when the segment a-b touches a wall cell (0x63; sampled every 4 units), with the first such point in *wx, *wz; else 0. */
int port_routes_segment_walls(float ax, float az, float bx, float bz, PortRouteCellFn cell, void* user, float* wx, float* wz);

/* The weighted choice of a unit's route from `seed` (the HSD random state at mission start), the mission and the unit: the same inputs
 * give the same route. */
int port_routes_pick(const PortRouteUnit* u, uint32_t seed);

/* Where a team resumes its route at (x, z): the nearest of points from..n-1 (positions in pos[][2]; valid[i] 0 = skipped) that it can
 * walk to in a straight line without touching a wall cell; `from` when none can. */
int port_routes_resume(const float (*pos)[2], const uint8_t* valid, int n, int from, float x, float z, PortRouteCellFn cell, void* user);

enum { PORT_ROUTE_IDLE, PORT_ROUTE_WAIT, PORT_ROUTE_RUN, PORT_ROUTE_STAY, PORT_ROUTE_DONE };
enum { PORT_ROUTE_PASS, PORT_ROUTE_HOLD, PORT_ROUTE_TARGET };
enum {
    PORT_ROUTE_EV_NONE,
    PORT_ROUTE_EV_START,
    PORT_ROUTE_EV_REACHED,
    PORT_ROUTE_EV_STUCK,
    PORT_ROUTE_EV_STOPPED,
    PORT_ROUTE_EV_RESUME,
    PORT_ROUTE_EV_HANDBACK,
    PORT_ROUTE_EV_STAY,
    PORT_ROUTE_EV_LOOP,
    PORT_ROUTE_EV_NOBASE,
};

/* One unit's progress along its route. */
typedef struct PortRouteRun {
    int state;     /* PORT_ROUTE_* */
    int route;     /* the chosen route */
    int next;      /* the point it walks to */
    float best;    /* the nearest it came to that point */
    int idle;      /* frames it could move without getting nearer */
    int engaged;   /* it was in an engagement since the last step */
    int restart;   /* it came back from its headquarters after being beaten: resume over the whole route */
    int beaten;
    int ended;     /* the mission script gave it new orders: the route is over for the mission (a finished route starts over after a
                      defeat; an ended one does not) */
    int arrived;   /* the base it was last seen entering (-1) */
    int passing;   /* 1 + the base of its own side it is walking through (a "base:<n>" point passed, port_routes_passes); 0 = none */
    int laps;
    uint8_t ai[3]; /* ai_kind, ai_state, ai_target when the route started (the script changing them ends it) */
} PortRouteRun;

/* What the step sees of the unit this frame. */
typedef struct PortRouteView {
    float x, z, radius, step; /* position, radius, the length of one step (speed) */
    int moving;   /* flag bit 1: it has a target */
    int can_move; /* the game moves units this frame (script at its main loop, the unit's timer 0) */
    int arriving; /* flag bit 3: it entered base `base` and the game is taking it in */
    int base;
} PortRouteView;

typedef struct PortRouteOut {
    int action;  /* PORT_ROUTE_PASS: the game's AI decides; HOLD: skip the AI, change nothing; TARGET: skip the AI, walk to (tx, tz) */
    float tx, tz;
    int walk;    /* set the unit walking (it stood: the game stopped it) */
    int stop_there; /* TARGET is the last point of a "stay" route: the game's own arrival test may stop the unit there (else the route
                       layer decides when a point is reached and the game's test is kept from firing) */
    int event;   /* PORT_ROUTE_EV_* for the log (the last one of the step) */
    int point;   /* the point the event is about */
    int n_ev;    /* every event of the step in order (a point reached and the hand-back can come in one step) */
    int ev[4], ev_point[4];
} PortRouteOut;

/* A "mission" route's team sitting in a base (`in_base`, not beaten) leaves it on its own: at the mission's start, after coming back from
 * its headquarters, and when it was taken into a base on the way. 1 = send it out now. */
int port_routes_wants_depart(const PortRouteRun* run, const PortRoute* r, int in_base, int beaten);

/* The team touches base `base` (own: its own side's): 1 when it walks through instead of being taken in, because that base is its current
 * "base:<n>" point and not the route's end (the last point of a "loop" route passes too). */
int port_routes_passes(const PortRouteRun* run, const PortRoute* r, int base, int own);

/* One frame of a unit on the map (pos/valid: the route's point positions this frame). */
void port_routes_step(PortRouteRun* run, const PortRoute* r, const float (*pos)[2], const uint8_t* valid, const PortRouteView* v,
                      PortRouteCellFn cell, void* user, PortRouteOut* out);

/* ---- hooks of the generated map.c ------------------------------------------------------------------------------------------- */

void port_routes_mission_start(void);  /* map_enter, fresh start: choose the routes of the mission's units */
void port_routes_frame(void);          /* every map frame (before map_input): notes the enemy unit of an engagement */
void port_routes_watch(int unit);      /* the top of map_enemy_ai's loop: beaten, back, the script's new orders */
int port_routes_steer(int unit);       /* map_enemy_ai, a unit on the map: 1 = the route moved it (the AI's targeting is skipped) */
int port_routes_leave(int side, int unit, int tkind, int tidx); /* map_unit_leave_base for the AI: toward the route's point */
int port_routes_pass_base(int slot, int base); /* enter_node, unit slot (side * 8 + unit) touches `base`: 1 = it walks through */

/* ---- the debug view (dev.route_view) ----------------------------------------------------------------------------------------- */

typedef struct PortRouteViewLine {
    float ax, ay, bx, by; /* window pixels */
    uint32_t rgba;        /* 0xRRGGBBAA */
    float width;
} PortRouteViewLine;

/* The lines of the debug view this frame (every route of the mission's units, the chosen one bright, its next point marked), projected
 * through the map camera into a window of win_w x win_h with the display's aspect mode. Returns the count (at most `max`). */
int port_routes_view_lines(PortRouteViewLine* out, int max, float win_w, float win_h, int aspect);
int port_routes_view_on(void);

/* "unit:route:next:state,..." for the enemy units of this mission that have routes (route = its number in the mod, state PORT_ROUTE_*),
 * for the autoplay state line; returns the count (0: no route this mission, nothing written). */
int port_routes_state_text(char* out, size_t size);

#ifdef __cplusplus
}
#endif

#endif
