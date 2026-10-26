#!/usr/bin/env python3
"""Routes for the map scene's teams on the terrain grid (port/docs/playability.md, "Story runs").

The game moves a unit in a straight line at its target and stops it at ground it cannot enter (terrain id 0x63, map_terrain_at; the unit
slides along one axis first), and a team only leaves a base when the point at the base's edge toward its target is free ground
(map_unit_leave_base). It finds no paths: a player sends teams corridor by corridor. On open maps a straight order works; on a map of corridors
(Y21's bus terminal) story_run.py orders each team to the farthest point of a grid path it can walk to in a straight line.

The grid comes from `--autoplay`'s TERRAIN request: 90 x 90 cells of 32 units, cell (0, 0) at x = z = -1440, ids as the game reads them.
"""
import heapq
import math

CELL = 32.0
ORIGIN = -1440.0
N = 90
BLOCKED = 0x63


class Terrain:
    def __init__(self, hexgrid):
        self.ids = bytes.fromhex(hexgrid)
        assert len(self.ids) == N * N
        self.free = [self.ids[i] != BLOCKED for i in range(N * N)]
        # distance (in cells, up to 3) from the nearest blocked cell: routes keep to the middle of corridors
        self.clear = [0] * (N * N)
        for gz in range(N):
            for gx in range(N):
                if not self.free[gz * N + gx]:
                    continue
                d = 3
                for r in (1, 2):
                    if any(not self.ok(gx + dx, gz + dz) for dx in range(-r, r + 1) for dz in range(-r, r + 1)):
                        d = r
                        break
                self.clear[gz * N + gx] = d

    def ok(self, gx, gz):
        return 0 <= gx < N and 0 <= gz < N and self.free[gz * N + gx]

    @staticmethod
    def cell(p):
        return (min(N - 1, max(0, int((p[0] - ORIGIN) // CELL))), min(N - 1, max(0, int((p[1] - ORIGIN) // CELL))))

    @staticmethod
    def centre(c):
        return (ORIGIN + CELL * c[0] + CELL / 2, ORIGIN + CELL * c[1] + CELL / 2)

    def free_at(self, p):
        return self.ok(*self.cell(p))

    def line_clear(self, a, b, margin=36.0, skip_a=48.0, skip_b=64.0):
        """A straight walk from a to b stays on free ground, with `margin` units on both sides (a unit has a radius). The first skip_a and
        the last skip_b units are not checked: a base stands on its own ground, which may read as blocked."""
        dx, dz = b[0] - a[0], b[1] - a[1]
        length = math.hypot(dx, dz)
        if length < 1:
            return True
        nx, nz = -dz / length * margin, dx / length * margin
        steps = int(length / 8) + 1
        for k in range(steps + 1):
            t = k / steps
            if t * length < skip_a or (1 - t) * length < skip_b:
                continue
            x, z = a[0] + dx * t, a[1] + dz * t
            for ox, oz in ((0, 0), (nx, nz), (-nx, -nz)):
                if not self.free_at((x + ox, z + oz)):
                    return False
        return True

    def nearest_free(self, c):
        if self.ok(*c):
            return c
        for r in range(1, 8):
            best = None
            for dx in range(-r, r + 1):
                for dz in range(-r, r + 1):
                    if self.ok(c[0] + dx, c[1] + dz) and (best is None or abs(dx) + abs(dz) < best[0]):
                        best = (abs(dx) + abs(dz), (c[0] + dx, c[1] + dz))
            if best:
                return best[1]
        return c

    def path(self, a, b):
        """A* over free cells (8 neighbours, no corner cutting), with a cost for hugging walls; a list of points from a to b, or None."""
        s, g = self.nearest_free(self.cell(a)), self.nearest_free(self.cell(b))
        openq = [(0.0, s)]
        came = {s: None}
        cost = {s: 0.0}
        while openq:
            _, c = heapq.heappop(openq)
            if c == g:
                break
            for dx in (-1, 0, 1):
                for dz in (-1, 0, 1):
                    if dx == 0 and dz == 0:
                        continue
                    n = (c[0] + dx, c[1] + dz)
                    if not self.ok(*n) or (dx and dz and not (self.ok(c[0] + dx, c[1]) and self.ok(c[0], c[1] + dz))):
                        continue
                    step = 1.4142 if dx and dz else 1.0
                    step += (3 - self.clear[n[1] * N + n[0]]) * 3.0
                    nc = cost[c] + step
                    if nc < cost.get(n, 1e18):
                        cost[n] = nc
                        came[n] = c
                        heapq.heappush(openq, (nc + math.hypot(g[0] - n[0], g[1] - n[1]), n))
        if g not in came:
            return None
        cells = []
        c = g
        while c is not None:
            cells.append(c)
            c = came[c]
        cells.reverse()
        return [self.centre(c) for c in cells[1:-1]] + [tuple(b)]

    def waypoint(self, a, b, min_step=48.0):
        """Where a unit at a should be sent to get to b: b itself when the straight walk is clear, else the farthest point of the grid
        path that it can walk to in a straight line (at least min_step away), or None when there is no path."""
        if self.line_clear(a, b):
            return tuple(b)
        pts = self.path(a, b)
        if not pts:
            return None
        best = None
        for p in pts:
            if math.hypot(p[0] - a[0], p[1] - a[1]) < min_step:
                continue
            if self.line_clear(a, p):
                best = p
            elif best is not None:
                break
        return best if best is not None else pts[min(len(pts) - 1, 2)]

    def aside(self, a, rng, lo=80.0, hi=200.0, tries=60):
        """A free point lo..hi units from a that a unit there can walk to in a straight line (a random one: rng), or None."""
        for _ in range(tries):
            ang = rng.uniform(0, 2 * math.pi)
            r = rng.uniform(lo, hi)
            q = (a[0] + math.cos(ang) * r, a[1] + math.sin(ang) * r)
            if self.free_at(q) and self.line_clear(a, q, skip_a=0, skip_b=0):
                return q
        return None


# ---- the game's own walk, simulated (2026-10-22) ---------------------------------------------------------------------------------
#
# map_units_move moves a unit of the player's side like this, once per frame, while it has a target (flag 2):
#   * the velocity points at the target (speed per frame from the speed class) and is recomputed after every frame the unit moved;
#   * if the unit's own spot is clear (move_blocked: terrain 0x63 under its centre, the map's border, or closer than 1.2 x (r1 + r2) to
#     another live unit of its side out on the map), it takes the step; when the step is blocked it tries the step turned by 90 degrees
#     (x += vz, z -= vx); when that is blocked too it does not move, and since nothing moved the velocity is not recomputed: the unit
#     stays there for good (until a new order);
#   * a unit whose own spot is not clear (it overlaps a unit already) moves without that test;
#   * after the step, terrain 0x63 under the centre is undone on z, else on x, else both and the unit stops (flag 2 cleared).
# Only the centre point meets the terrain. A unit flush against a wall (x on a cell border) whose target lies diagonally into the wall
# therefore never moves: both the step and the turned step enter the wall. S20 (Seto's mission 20, Y21's bus terminal) stopped that
# way: one unit against a corridor's wall, the second unit behind it blocked by the first (playability.md, "Story runs, part 2").

SPEEDS = (0.75, 0.6, 0.5, 0.4, 0.25)


def _walk(terrain, a, b, speed, radius, others, max_steps=None):
    """Simulates the walk from a toward b. Returns (end point, arrived)."""
    x, z = float(a[0]), float(a[1])
    lim = 1408.0 - radius

    def blocked(px, pz):
        if not terrain.free_at((px, pz)):
            return True
        if px > lim or px < -lim or pz > lim or pz < -lim:
            return True
        for ox, oz, orad in others:
            if math.hypot(px - ox, pz - oz) < 1.2 * radius + 1.2 * orad:
                return True
        return False

    dist0 = math.hypot(b[0] - x, b[1] - z)
    steps = max_steps or int(dist0 / max(speed, 0.1) * 1.6) + 60
    for _ in range(steps):
        dx, dz = b[0] - x, b[1] - z
        d = math.hypot(dx, dz)
        if d < max(radius, 6.0):
            return (x, z), True
        vx, vz = dx / d * speed, dz / d * speed
        if not blocked(x, z):
            nx, nz = x + vx, z + vz
            if blocked(nx, nz):
                nx, nz = x + vz, z - vx
                if blocked(nx, nz):
                    return (x, z), False
        else:
            nx, nz = x + vx, z + vz
        if not terrain.free_at((nx, nz)):
            if terrain.free_at((nx, nz - vz)):
                nz -= vz
            elif terrain.free_at((nx - vx, nz)):
                nx -= vx
            else:
                return (x, z), False
        if abs(nx - x) < 1e-6 and abs(nz - z) < 1e-6:
            return (x, z), False
        x, z = nx, nz
    return (x, z), False


def _field(terrain, b):
    """Path length (in cells, 8 neighbours, no corner cutting) from every free cell to b's cell."""
    key = Terrain.cell(b)
    cache = terrain.__dict__.setdefault('_fields', {})
    if key in cache:
        return cache[key]
    g = terrain.nearest_free(key)
    dist = {g: 0.0}
    q = [(0.0, g)]
    while q:
        d, c = heapq.heappop(q)
        if d > dist.get(c, 1e18):
            continue
        for ddx in (-1, 0, 1):
            for ddz in (-1, 0, 1):
                if ddx == 0 and ddz == 0:
                    continue
                n = (c[0] + ddx, c[1] + ddz)
                if not terrain.ok(*n) or (ddx and ddz and not (terrain.ok(c[0] + ddx, c[1]) and terrain.ok(c[0], c[1] + ddz))):
                    continue
                nd = d + (1.4142 if ddx and ddz else 1.0)
                if nd < dist.get(n, 1e18):
                    dist[n] = nd
                    heapq.heappush(q, (nd, n))
    cache[key] = dist
    return dist


def field_at(terrain, b, p):
    """How far (cells along the ground) point p is from b; 1e9 when p's cell does not reach b."""
    return _field(terrain, b).get(Terrain.cell(p), 1e9)


def walk_waypoint(terrain, a, b, speed, radius, others):
    """Where to send a unit out on the map at a so that the game's own walk (simulated, _walk) gets it nearer b: b itself when the walk
    arrives, else the farthest point of the grid path that the walk reaches, else the point of a ring of candidates (16 directions,
    32-192 units) whose walk ends nearest b along the ground. None when no candidate gets nearer."""
    end, ok = _walk(terrain, a, b, speed, radius, others)
    if ok:
        return tuple(b)
    pts = terrain.path(a, b) or []
    for p in reversed(pts):
        if math.hypot(p[0] - a[0], p[1] - a[1]) < 24:
            break
        end, ok = _walk(terrain, a, p, speed, radius, others)
        if ok:
            return p
    here = field_at(terrain, b, a)
    best = None
    for k in range(16):
        ang = k * math.pi / 8
        for r in (32, 64, 96, 128, 192):
            q = (a[0] + math.cos(ang) * r, a[1] + math.sin(ang) * r)
            if not terrain.free_at(q):
                continue
            end, ok = _walk(terrain, a, q, speed, radius, others)
            if math.hypot(end[0] - a[0], end[1] - a[1]) < 8:
                continue
            f = field_at(terrain, b, end)
            if f < here - 0.5 and (best is None or f < best[0]):
                best = (f, q)
    return best[1] if best else None


def escape_point(terrain, a, b, speed, radius, others, rng):
    """For a unit that cannot get nearer b (another unit in its way): a point it can really walk to, 48-160 units away, among those
    that end nearest b along the ground (it may be farther than here: making room is the point)."""
    cands = []
    for k in range(16):
        ang = k * math.pi / 8 + rng.uniform(-0.1, 0.1)
        for r in (48, 96, 160):
            q = (a[0] + math.cos(ang) * r, a[1] + math.sin(ang) * r)
            if not terrain.free_at(q):
                continue
            end, ok = _walk(terrain, a, q, speed, radius, others)
            if math.hypot(end[0] - a[0], end[1] - a[1]) < 24:
                continue
            cands.append((field_at(terrain, b, end), q))
    if not cands:
        return None
    cands.sort()
    return cands[min(len(cands) - 1, rng.randrange(0, 3))][1]
