# Enemy routes (2026-11-01, lane ENEMYROUTES)

State: on the PC a data mod can give an enemy team of a mission **routes**: lists of points the team walks through, in straight lines,
instead of one straight line at what its AI picked. A team may have several routes; one is chosen at random when the mission starts.
Without a route mod nothing changes (checked byte for byte, below).

Why: the game finds no paths. An enemy team walks straight at its AI's target (handbook 3.5, "Moving teams"), and an enemy the movement
step stops against a wall is never sent on again (`map_enemy_ai` only retargets a team that is walking), so a walled compound with one
gate traps its own garrison at the inner corner for the whole mission. The handbook's `MAPnnnW.DAT` (103 points, loaded and never read)
was checked for a cut route feature: it is one closed outline that fits no stage (handbook section 9, question 5), not a route.

Code: `port/src/port_enemy_routes.c` / `.h` (the format, the plan, the step, the hooks, the debug view), `port/src/port_selftest_routes.c`,
the rules at the end of `MAP_RULES` in `port/tools/gen_pc_sources.py`, the plan call in `port/src/port_mods.c` (`plan_routes`), the
nested arrays in `port/src/port_toml.c`. No decomp edit.

## The format

A file in the mod's `data/` folder (any name ending in `.toml`, as every data entry):

    [enemy_route.y23.1]
    route.0.points = [[912, -700], [912, -560], [-600, -500], [-900, 200], "base:1"]
    route.0.weight = 1
    route.1.points = [[912, -700], [912, -560], [944, -150], [600, 600], "base:1"]
    route.1.weight = 1
    route.1.after = "ai"

* **Section** `[enemy_route.<mission>.<unit>]`:
  * `<mission>`: the story's letter and the mission's number as the script files are named, `y01`..`y38`, `s01`..`s37`, `j01`..`j26`
    (1-based: `y23` is Yugi's 23rd mission, the first new one after the 22 retail missions; `--start-mission` uses the same names), or a
    new mission's `key` ([new-missions.md](new-missions.md), "Mission keys"; 1 to 47 letters, digits, `_` and `-`, compared without case).
    The `yNN`/`sNN`/`jNN` form always means the story's mission, so a key of that form cannot be named. A default key (the mod's folder and
    script path, which holds `/` and `.`) cannot be written in a section name: give the mission a `key` to name it by key.
  * `<unit>`: the enemy unit, 0 to 7: `enemy.<unit>` of the mission table (`[mission.<story>.<n>] enemy.1.marshal = ...`), the unit the
    script's placement record 8 + unit puts on the map.
  * The section name may carry more of the path (`[enemy_route.y23.1.route.0]` + `points = ...`), as in every table.
* **Members** (one route is `route.<r>.*`, r = 0 to 7):

| Key | Value | Default | Meaning |
|---|---|---|---|
| `route.<r>.points` | an array of 1 to 32 points; a point is `[x, z]` (two numbers, integers or floats) or `"base:<n>"` (n = 0 to 7) | required | map coordinates in world units (the map is 90 x 90 cells of 32 units from -1440 to 1440; the units' positions as the trace and the autoplay state show them); a base point is that base's position when the team walks to it |
| `route.<r>.weight` | integer 1 to 1000 | 1 | the route's share of the random choice |
| `route.<r>.after` | `"ai"`, `"stay"` or `"loop"` | `"ai"` | after the last point: the unit's own AI takes over; it stops at the last point and stays there; it walks the route again from point 0 |
| `route.<r>.start` | `"ai"` or `"mission"` | `"ai"` | when the route starts: when the unit's own AI first sends it out; at once when the mission's play starts (the team leaves its base on its own) |

* Arrays of `[x, z]` pairs are TOML arrays nested one level, which the mod reader accepts since this lane (still refused: deeper nesting).
* A route numbered r may be missing (routes 0, 2 and 5 are three routes); the routes are used in number order.
* **Coordinates.** x grows to the east (right on the minimap), z to the south (down on the minimap). A cell is `(column, row) =
  ((1440 + x) / 32, (1440 + z) / 32)`, rounded down. A base's position is twice the `base.<n>.x` / `.z` of a stage entry
  ([new-maps.md](new-maps.md): the table holds half the world position).

**Several mods.** A unit's routes come from one mod: the last one in the load order that gives that unit any route. The earlier mod gets a
warning in the Mods tab (`enemy_route.y23.1: the routes of "B" (later in the load order) are used for this unit, not this mod's`). An
entry set twice in one mod: the last one is used (the usual conflict line).

## Behaviour

The game's own movement, speed, collision, terrain undo and engagement rules stay; the route layer only says where the team walks. Hooks
in the generated `map.c` (no decomp edit):

| Hook | Where | What |
|---|---|---|
| `port_routes_mission_start` | `map_enter`, fresh start (`resume == 0`) | chooses each routed unit's route; logs it |
| `port_routes_frame` | every map frame, before `map_input` | notes the enemy unit of an engagement (map mode 9, `sel_enemy`) |
| `port_routes_watch` | top of `map_enemy_ai`'s unit loop | beaten, back from the headquarters, new orders from the script |
| `port_routes_steer` | `map_enemy_ai`, a unit out on the map | a unit on its route walks to its next point; the AI's targeting is skipped for it |
| `port_routes_leave` | the six `map_unit_leave_base` calls of `map_enemy_ai` | the team leaves its base on the side toward its next point |
| `port_routes_pass_base` | `enter_node` (a unit's circle touches a base) | 1 = the team walks through its own base that is its current point (rule 3) |

The rules, with the reasons:

1. **When a route starts** (`route.<r>.start`; the route chosen at the mission's start decides, so a unit with routes of both kinds starts
   by the rule of the one it took, and the log says which):
   * `"ai"` (default): the first time the unit's own AI sends it somewhere (it leaves its base, or it is placed on the map walking). The
     AI decides *when* (kind, state, the script's opcode 47), the route *how*. A unit the AI never moves never walks its route.
   * `"mission"` (owner's request 2026-11-01): the team does not wait for its AI. In a base, it leaves on its own on the first frame the
     enemy AI runs (the mission's first frame of play, after the briefing: `port_routes_watch` calls `map_unit_leave_base` toward its first
     point); when the side toward the point has no room (another team there, a wall cell), it tries again the next frame. Placed on the map
     at the start (the script's placement mode 1), it walks its route at once, also when it stands (a kind 0 unit with a nonzero state,
     which its AI keeps standing). The same holds later: a "mission" team that comes back from its headquarters (rule 6), or that was
     taken into a base on the way (an enemy base it captured, an own base that was not its point), leaves again on its own toward its next
     point; an "ai" team waits for its AI in those cases. Once the route is over (the hand-back, `stay`) its AI decides again.
2. **Walking:** the team walks to each point in turn in a straight line. Its target is a plain point (`target_group` 0xFF, as the player's
   move order to the pointer). A point counts as reached when the team's **middle** is within 16 units (half a cell; more at a speed
   cheat's step) of it. Reason: the walls stop a team's middle, not its circle (`move_blocked`), so a big team (radius up to 110) walks
   all the way through a gate before it turns; reaching by the circle would turn it inside the gate into the wall (first live run). The
   game's own arrival test (circles of the radius and `target_radius` touching) would stop the team early, so a route point's
   `target_radius` is set to minus the team's radius, which that test (the only reader of the field) never fires on.
3. **Base points:** a team that touches any base is taken in by the game (garrison, capture or an engagement: `enter_node`,
   `map_unit_arrive`), with one exception:
   * **its own side's base that is its current point** (owner's ruling 2026-11-01: pass through): touching it counts as reaching the point
     and the team walks on to its next point instead of being garrisoned (`port_routes_pass_base`, a hook in `enter_node`; it keeps
     walking through that base until its circle is clear of it, then the game's rule applies again). The base's owner is read when the
     team touches it.
   * **the route's last point** stays as before: an own base there garrisons the team (for `"loop"` the loop goes on through it).
   * **an enemy or neutral base** is the game's rule: a `"base:<n>"` point on it is reached by entering it (capture or an engagement),
     and the team then sits there until its AI sends it out (or, for a `"mission"` route, leaves on its own toward the next point).
   * **any other base** the route's lines pass close to is entered too (the game's rule, own bases included): keep a route's lines a
     base's radius plus the team's radius away from bases it should not enter.
   A base point whose base the stage does not have is skipped (log line).
4. **After the last point:** `"ai"` (default) hands the team back to its own AI at once (the same frame, so it walks at its AI's target
   from where the route ended; a team that stood is set walking, because the AI only retargets a walking team). `"stay"`: the team walks to
   the last point and the game's own arrival test stops it there (`target_radius` 1.0, the player's move-order value); it then stands, as an
   enemy stopped by the game always does. `"loop"`: on to point 0 again, for patrols.
5. **An engagement it survives:** it goes on from the nearest remaining point it can walk to in a straight line without crossing a wall
   cell (never back to a point already passed; the current point when none is in the open). Reason: the push after an engagement moves it,
   and a battle at a point it was about to pass should not send it back. The team that stood after the battle (a draw stops both) is set
   walking again.
6. **Beaten:** it comes back in its headquarters later (`map_units_upkeep`) and walks its route again from the start (the nearest point of
   the whole route it can walk to), also when it had finished the route. Reason: the way out of a walled headquarters is the same as the
   first time; without this the team that comes back walks straight into the corner again (seen in the first live run).
7. **The script changes its orders** (opcode 47 sets `ai_kind`, `ai_state` or `ai_target` to other values while the route runs or stays):
   the route ends for the rest of the mission and the AI takes over. Reason: the script's order is a story beat (Y15's Bakura turning to
   JAKHUD at 08:30). The values are compared with those of the route's start, so a script that repeats the same order every loop changes
   nothing. Before the route starts, opcode 47 only decides when it starts (rule 1).
8. **The target base changes owner:** nothing happens to the route. Reason: the points are geography; at the hand-back the AI picks its
   target with its own rules, which handle owners (kind 2 moves on to the nearest player base).
9. **Stuck:** a team that gets no nearer to its point for 5 seconds (150 frames, counted only while the game moves units: the script at its
   main loop, the team's own wait timer at 0) skips to the next point. A team the game **stopped** (its step ended on a wall cell and could
   not be undone, or the map's border) skips at once, or counts the point as reached when its circle already touches it (a team just out
   of a base). After the last point the after rule applies. Reason: a route whose line clips a wall corner, or a team held by another
   team in a gate, must not freeze the team; 5 s matches the game's own wait after an engagement.
10. **Only enemy units** (group 1). Player units are never routed.

**Mid-mission saves:** the map scene has no save (the game saves only at the hub's world map menu, handbook 3.2 and 3.10), so a route
never has to survive a save; a mission always starts fresh in `map_enter` and chooses again. **Apply now** in the Mods tab during a
mission ends the running mission's routes (their records are replaced); the new set's routes take effect at the next mission start.

## The random choice

At the mission's fresh start the layer reads the game's random state (`*HSD_RandSeedPtr`, the HSD generator's state that battles and the
AI consume) **without advancing it**, and picks each unit's route by weight from a hash of that state, the story, the mission and the unit
(`port_routes_pick`: a 32-bit mix, the remainder by the weight sum). So:

* the game's random sequence is untouched (no call to `HSD_Rand`);
* the same history up to the mission start gives the same routes: replays (autoplay tapes, the same inputs) take the same routes;
* different histories (a different seed, another battle before) spread over the routes by their weights; two units of one mission do not
  share a pick;
* the log says what was taken: `[routes] y23 enemy 1: takes route 1 (2 of 2; weights 1, 1; random state 0x032DE395 at the mission's start)
  from "Riverlands"`, and every step after it (start, each point, skips, the resume after an engagement, the hand-back).

The autoplay state line carries `routes=<unit>:<route>:<next point>:<state>,...` while the mission has routes (state 1 waiting, 2 walking,
3 staying, 4 done); without routes the field is absent, so retail state lines are unchanged.

## Checks (the Mods tab)

When the mod is scanned (per entry, `data/<file> line <n>: ...`, the entry refused):

* a section without mission or unit, a mission name that is neither `yNN`/`sNN`/`jNN` nor a possible key, a unit outside 0-7, a route
  outside 0-7, a member other than `points`, `weight`, `after`, `start`;
* `points`: not an array, empty, more than 32 points, a point that is neither `[x, z]` nor `"base:0"`..`"base:7"`, a coordinate outside
  -1408..1408 (the map's border: no team's middle passes 1408);
* `weight` not an integer 1..1000; `after` not one of its three words; `start` not `"ai"` or `"mission"`.

When the set of mods is resolved (messages on the mod in the Mods tab, also at start-up; a refused unit or route is left out, the rest
is used):

| Check | Level | Message (example) |
|---|---|---|
| unknown mission (past the story's retail and new missions, or a key no installed mod has) | refused (the unit's routes) | `enemy_route.y30.0: unknown mission: Yugi's story has 23 missions (22 retail, 1 new from the installed mods), so there is no y30; its routes are not used` |
| unknown unit (the mission's `enemy.<unit>.marshal` is 57 or more after every mod's edits: an empty slot) | refused (the unit's routes) | `enemy_route.y23.5: unknown unit: mission y23 has no enemy unit 5 (its enemy.5.marshal is 255, an empty slot); its routes are not used` |
| a point on a wall cell (0x63) of the mission's stage, as the set plays it (a mod's `files/mapNNN_map_NNN.dat` or the disc's) | refused (that route) | `enemy_route.y23.0.route.0: point 0 (640, -640) is on a wall cell (column 65, row 25 of stage 27's terrain); the route is not used` |
| a segment between two coordinate points that crosses a wall cell (sampled every 4 units) | warning | `enemy_route.y23.0.route.1: the way from point 0 (700, -700) to point 1 (700, -500) crosses a wall cell at (700, -640); the team stops there and goes on to the next point (after 5 s at most)` |
| a route with a weight or after rule but no points | refused (that route) | `enemy_route.y05.5.route.1 has a weight or an after rule but no points; it is not used` |
| another mod later in the load order gives the unit routes | warning | (above, "Several mods") |

Not checked before the mission runs: segments next to a base point (base positions of new stages are only known once installed), the
team's own start (the first segment from its base), and whether a base point's base exists on the stage (a missing one is skipped with a
log line). The mission's stage is the set's `[mission.*] stage` or the disc's.

**Limits:** 8 routes a unit, 32 points a route, weights 1-1000, units 0-7; any number of units and missions.

## The debug view

`Settings > Developer > Enemy routes > Show enemy routes` (`dev.route_view`, `--set dev.route_view=true`), or `PORT_ROUTE_VIEW=1`: over
the map, every route of the mission's routed units in grey, the chosen route in yellow (thicker), its next point marked red and a red
line from the team to it. The lines are projected through the map camera (`map_world_to_screen`) onto the ground's height and drawn under
the menu; the port's screenshots include them. The Developer tab also says how many units of the installed mods have routes.

## Tests (2026-11-01, build `<scratch>/review3`, windowed at 2500,300, muted, scratch card and settings)

| Check | Result |
|---|---|
| `--selftest` | **2,127 PASS, 0 FAIL** (`port_selftest_routes.c` 61 checks: TOML points, entries and 15 refusals, `start` read, mission names; the plan on a synthetic mission and terrain: the later mod's routes, a wall point, an unknown unit, a crossing warning, a route without points, unknown missions and keys, a key found without case, no other message; the weighted choice (weights 1 and 3: 3 in 4 of 4,000 states, the same state the same route), the resume rule; the step on a simulated team: waits for its AI, points in turn through a gate and the hand-back, the stuck skip, the stop by a wall, the resume after an engagement, "stay", "loop", a base point reached by entering, once; `start = "mission"`: a standing team walks at once, an "ai" one waits, the departure rule (in a base, not beaten, waiting or on its way; not after `stay` or the hand-back); walking through an own base: the current point passes, an enemy or neutral base and another own base do not, the last point garrisons except for "loop", not before the start; no routes: `enter_node` as before) |
| retail mission unchanged | `--start-mission y04` without mods, the same inputs (seed 7) on the merged build `<scratch>/fbk` and this build: **9,010 autoplay state lines identical** (8,700 map frames, 3,039 different enemy unit states, a battle); again after the `start` and own-base changes: identical |
| Riverlands (stage 27, y23), E1 with two routes out of the walled keep's south gate (scratch copy of the NEWMAPTEST mod plus `data/routes.toml`, the example above) | seed 11: route 0 (west road): leaves the keep toward the gate, points 0-3, enters the Riverside Camp (base 1) and fights its garrison twice (battles 1 and 2), beaten. Seed 12: route 1 (river bridge): a team sent from the camp to (600, 600) meets it there (an open-field battle), E1 goes on to the camp (`after its engagement, at (380, 637): on to point 4 (base 1)`), attacks it, is beaten, comes back in the keep and walks route 1 again (four laps in the run, each through the gate) |
| refusals | a scratch mod with a wall point, a crossing segment, unit 5, mission y30 and a point at x 1500: the five messages of the tables above in the log (the Mods tab's lines) |
| `"stay"` and `"loop"` (seed 11) | E1 with `stay` after the gate and (912, -300): it stands at (912, -315) for the rest of the 12,000-frame run (state 3); with a six-point `loop` in front of the gate: 28 points reached, lap after lap. E0 with an "ai" route in the same run never started it: its AI keeps it in the keep (rule 1) |
| `start = "mission"` and an own base on the way (seed 11) | E0, the keep's garrison, with `route.0.points = [[912, -700], [912, -560], [944, -150], "base:3", [200, 900], "base:1"]` and `start = "mission"`: `leaves base at (900, -900) on route 0 on its own (start "mission")` on the mission's first frames of play, out of the gate, over the bridge, `walks through its own base 3` (the Sand Fort, the enemy's) without being garrisoned, on to (200, 900) and into the Riverside Camp (a battle); then its AI (kind 0, target the keep) walks it straight back, as the game does |

Screenshots (in-app, debug view on) in `<scratch>/review/files/enemyroutes/`: `s1_02_e1_route0_to_point2.png` (E1 out of the gate, the
yellow route west, the red line to its point), `s1_03`/`s1_04` (on the west road), `s1_05_battle1.png` (the battle at the camp);
`b2_01`..`b2_04` (route 1 over the bridge), `b2_05_battle1.png` (the battle on the way), `b2_08_e1_route1_to_point0.png` (back from the
keep, on its route again); `ms_01_e0_route0_to_point0.png` (E0 out of the keep on its own), `ms_05_e0_route0_to_point4.png` (E0 at the
Sand Fort, walking on to its next point), `ms_07_battle1.png` (E0 at the camp).

Not tested live: the script changing a routed unit's orders mid-route (self test has no game state for it either), a key-named mission, routes on a
retail mission, two mods with routes for one unit (self test only), Apply now during a mission, the Developer tab's checkbox (the runs
used `PORT_ROUTE_VIEW=1`).

## What the toolkit would need (the route editor lane)

* a **route editor** on the stage map: per mission (the retail ones and the set's new ones, by name and key) and enemy unit (from the
  mission table's `enemy.0..7`, empty slots greyed), up to 8 routes of up to 32 points each; points clicked on the map, dragged, inserted,
  deleted; a point snapped to a base (`"base:<n>"`);
* each route's weight (1-1000, shown as a share), after rule and start rule (`"ai"` / `"mission"`); which route is which colour;
* the own-base rule shown on the map: a `"base:<n>"` point on a base the enemy owns at the start is walked through (unless it is the
  last point of a route that does not loop), one on a player or neutral base is entered (capture or battle);
* the checks of the table above, live: wall points refused, crossing segments warned (the same 4-unit sampling, on the mission's stage
  terrain as the set plays it), points within 1408; better than the game: the first segment from the unit's base, segments next to base
  points, a line passing within a base's radius plus the team's radius of a base it does not name (the team would enter it);
* writing `data/routes.toml` (or one file per mission) in the format above, numbers as integers where they are whole;
* reading it back (nested arrays of `[x, z]` and strings).

## Open questions

1. (Answered by the owner 2026-11-01: `start = "mission"`, added; an own base that is the current point is walked through; the stuck time
   and the reach stay fixed.)
2. After the hand-back a team's AI walks it straight again (E0 above walks back at its walled keep and will stop at the wall like before):
   a modder who wants a team home again gives the route a last point inside (`"stay"`) or a `"loop"`. A route for the walk home after a
   capture would need a second kind of route; not planned.
3. Enemy teams of the retail missions on maps 016/017 (the bus terminal) could use routes too; no retail route mod was written.
