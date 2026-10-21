#!/usr/bin/env python3
"""Routes for the map scene's teams on the terrain grid (port/docs/playability.md, "Story runs").

The game moves a unit in a straight line at its target and stops it at ground it cannot enter (terrain id 0x63, fn_8001B768; the unit
slides along one axis first), and a team only leaves a base when the point at the base's edge toward its target is free ground
(fn_80019638). It finds no paths: a player sends teams corridor by corridor. On open maps a straight order works; on a map of corridors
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
